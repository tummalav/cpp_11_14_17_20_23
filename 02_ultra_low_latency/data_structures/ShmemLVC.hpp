//
// ShmemLVC: shared-memory last-value cache.
//
// The creator process publishes the latest fixed-size binary record for each key
// into a POSIX shared-memory segment. Any number of other processes attach
// read-only and read the latest value without locks or kernel calls.
//
// Contract:
//   - One writer process (the creator), which must be the only writer for every key.
//   - Readers attach read-only; they cannot modify the segment.
//   - Readers always get a consistent snapshot (seqlock); they retry if they overlap a write.
//   - Records must be trivially copyable and contain no pointers.
//   - The creator owns the segment and unlinks it on destruction. Start the creator first.
//
// Layout (identical in every process, validated on attach):
//   [ Header (1 line) ][ SeqSlot x keyCount (1 line each) ][ keyCount x stride data ]
//   stride = elementSize rounded up to a cache line, so keys never share a line.
//
#pragma once

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace muse2::util {

class ShmemLVC {
public:
    static constexpr std::size_t kCacheLine = 64;

    /**
     * @brief Creates the segment and becomes its writer. Any stale segment with the same name is removed first.
     * @param name        POSIX shm name, must start with '/'.
     * @param elementSize Bytes per record (> 0).
     * @param keyCount    Number of keys (> 0). Keys are indices in [0, keyCount).
     */
    [[nodiscard]] static std::unique_ptr<ShmemLVC> create(const std::string& name,
                                                          std::size_t elementSize,
                                                          std::size_t keyCount);

    /**
     * @brief Attaches read-only to a cache created by another process.
     * @param expectedElementSize Must match the writer's element size.
     * @throws std::runtime_error if the segment is missing, malformed, or has a different element size.
     */
    [[nodiscard]] static std::unique_ptr<ShmemLVC> attach(const std::string& name,
                                                          std::size_t expectedElementSize);

    ~ShmemLVC();

    ShmemLVC(const ShmemLVC&) = delete;
    ShmemLVC(ShmemLVC&&) = delete;
    ShmemLVC& operator=(const ShmemLVC&) = delete;
    ShmemLVC& operator=(ShmemLVC&&) = delete;

    /**
     * @brief Publishes a new value for key. Only the writer (creator) may call this.
     * @return false if this handle is read-only or key is out of range.
     */
    bool write(std::size_t key, const void* src) noexcept;

    /**
     * @brief Copies the latest value for key into dst. Lock-free; retries on overlap with a write.
     * @return false if the key has never been written or is out of range; true if dst holds a consistent value.
     */
    [[nodiscard]] bool read(std::size_t key, void* dst) const noexcept;

    [[nodiscard]] bool hasValue(std::size_t key) const noexcept;

    [[nodiscard]] bool isWritable() const noexcept { return m_writable; }
    [[nodiscard]] std::size_t keyCount() const noexcept { return m_keyCount; }
    [[nodiscard]] std::size_t elementSize() const noexcept { return m_elementSize; }
    [[nodiscard]] const std::string& name() const noexcept { return m_name; }

private:
    static constexpr std::uint64_t kMagic = 0x53484D4C'56430001ULL;  // "SHMLVC" + format id
    static constexpr std::uint64_t kVersion = 1;

    struct alignas(kCacheLine) Header {
        std::atomic<std::uint64_t> magic;  // written last by the creator; checked by attachers
        std::uint64_t version;
        std::uint64_t elementSize;
        std::uint64_t keyCount;
    };

    struct alignas(kCacheLine) SeqSlot {
        std::atomic<std::uint64_t> seq;  // 0 = never written; odd = write in progress; even = stable
    };

    static_assert(sizeof(Header) == kCacheLine, "header must occupy exactly one cache line");
    static_assert(sizeof(SeqSlot) == kCacheLine, "seq slot must occupy exactly one cache line");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
                  "64-bit atomics must be lock-free to be usable across processes");

    ShmemLVC(std::string name, int fd, void* base, std::size_t mapSize, bool owner, bool writable) noexcept;

    static std::size_t alignUp(std::size_t value) noexcept {
        return (value + kCacheLine - 1) & ~(kCacheLine - 1);
    }
    static std::size_t strideFor(std::size_t elementSize) noexcept { return alignUp(elementSize); }
    static std::size_t totalSize(std::size_t elementSize, std::size_t keyCount) noexcept {
        return sizeof(Header) + keyCount * sizeof(SeqSlot) + keyCount * strideFor(elementSize);
    }

    void bindLayout(std::size_t elementSize, std::size_t keyCount) noexcept;
    [[nodiscard]] std::byte* dataPtr(std::size_t key) const noexcept {
        return m_data + key * m_stride;
    }

    static std::string sysError(const char* what);
    static void validateName(const std::string& name);

    std::string m_name;
    int m_fd = -1;
    void* m_base = nullptr;
    std::size_t m_mapSize = 0;
    bool m_owner = false;
    bool m_writable = false;

    Header* m_header = nullptr;
    SeqSlot* m_seq = nullptr;
    std::byte* m_data = nullptr;
    std::size_t m_elementSize = 0;
    std::size_t m_stride = 0;
    std::size_t m_keyCount = 0;
};

// ---------------------------------------------------------------------------
// Implementation
// ---------------------------------------------------------------------------

inline ShmemLVC::ShmemLVC(std::string name, int fd, void* base, std::size_t mapSize, bool owner, bool writable) noexcept
    : m_name(std::move(name)),
      m_fd(fd),
      m_base(base),
      m_mapSize(mapSize),
      m_owner(owner),
      m_writable(writable),
      m_header(static_cast<Header*>(base)) {}

inline ShmemLVC::~ShmemLVC() {
    if (m_base != nullptr && m_base != MAP_FAILED) {
        munmap(m_base, m_mapSize);
    }
    if (m_fd != -1) {
        close(m_fd);
    }
    if (m_owner) {
        shm_unlink(m_name.c_str());
    }
}

inline void ShmemLVC::bindLayout(std::size_t elementSize, std::size_t keyCount) noexcept {
    auto* bytes = static_cast<std::byte*>(m_base);
    m_seq = reinterpret_cast<SeqSlot*>(bytes + sizeof(Header));
    m_data = bytes + sizeof(Header) + keyCount * sizeof(SeqSlot);
    m_elementSize = elementSize;
    m_stride = strideFor(elementSize);
    m_keyCount = keyCount;
}

inline std::string ShmemLVC::sysError(const char* what) {
    return std::string(what) + ": " + std::strerror(errno);
}

inline void ShmemLVC::validateName(const std::string& name) {
    if (name.size() < 2 || name[0] != '/') {
        throw std::invalid_argument("shared memory name must start with '/': " + name);
    }
}

inline std::unique_ptr<ShmemLVC> ShmemLVC::create(const std::string& name,
                                                  std::size_t elementSize,
                                                  std::size_t keyCount) {
    validateName(name);
    if (elementSize == 0 || keyCount == 0) {
        throw std::invalid_argument("elementSize and keyCount must be > 0");
    }
    const std::size_t mapSize = totalSize(elementSize, keyCount);

    shm_unlink(name.c_str());  // remove stale segment; error ignored
    const int fd = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd == -1) {
        throw std::runtime_error(sysError("shm_open(create)"));
    }
    if (ftruncate(fd, static_cast<off_t>(mapSize)) == -1) {
        const std::string err = sysError("ftruncate");
        close(fd);
        shm_unlink(name.c_str());
        throw std::runtime_error(err);
    }
    void* base = mmap(nullptr, mapSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) {
        const std::string err = sysError("mmap(create)");
        close(fd);
        shm_unlink(name.c_str());
        throw std::runtime_error(err);
    }

    // The cache takes ownership of fd and base; its destructor cleans up from here on.
    std::unique_ptr<ShmemLVC> cache(new ShmemLVC(name, fd, base, mapSize, true, true));
    cache->bindLayout(elementSize, keyCount);

    new (base) Header();
    cache->m_header->version = kVersion;
    cache->m_header->elementSize = elementSize;
    cache->m_header->keyCount = keyCount;
    for (std::size_t k = 0; k < keyCount; ++k) {
        new (cache->m_seq + k) SeqSlot();
        cache->m_seq[k].seq.store(0, std::memory_order_relaxed);
    }
    cache->m_header->magic.store(kMagic, std::memory_order_release);  // publish last
    return cache;
}

inline std::unique_ptr<ShmemLVC> ShmemLVC::attach(const std::string& name, std::size_t expectedElementSize) {
    validateName(name);

    const int fd = shm_open(name.c_str(), O_RDONLY, 0);
    if (fd == -1) {
        throw std::runtime_error(sysError("shm_open(attach)"));
    }
    struct stat st {};
    if (fstat(fd, &st) == -1) {
        const std::string err = sysError("fstat");
        close(fd);
        throw std::runtime_error(err);
    }
    const auto mapSize = static_cast<std::size_t>(st.st_size);
    if (mapSize < sizeof(Header)) {
        close(fd);
        throw std::runtime_error("shared memory segment too small: " + name);
    }
    void* base = mmap(nullptr, mapSize, PROT_READ, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) {
        const std::string err = sysError("mmap(attach)");
        close(fd);
        throw std::runtime_error(err);
    }

    // The handle takes ownership of fd and base; a throw below unmaps and closes via its destructor.
    std::unique_ptr<ShmemLVC> cache(new ShmemLVC(name, fd, base, mapSize, false, false));
    const Header* hdr = cache->m_header;

    if (hdr->magic.load(std::memory_order_acquire) != kMagic) {
        throw std::runtime_error("not a ShmemLVC segment (or still initialising): " + name);
    }
    if (hdr->version != kVersion) {
        throw std::runtime_error("ShmemLVC version mismatch: " + name);
    }
    if (hdr->elementSize != expectedElementSize) {
        throw std::runtime_error("ShmemLVC element size mismatch: " + name);
    }
    const auto keyCount = static_cast<std::size_t>(hdr->keyCount);
    if (keyCount == 0 || keyCount > mapSize / sizeof(SeqSlot) ||
        mapSize < totalSize(expectedElementSize, keyCount)) {
        throw std::runtime_error("ShmemLVC segment is corrupt: " + name);
    }

    cache->bindLayout(expectedElementSize, keyCount);
    return cache;
}

inline bool ShmemLVC::write(std::size_t key, const void* src) noexcept {
    if (!m_writable || key >= m_keyCount || src == nullptr) {
        return false;
    }
    SeqSlot& slot = m_seq[key];

    // Only the single writer changes seq, so a relaxed read of the current value is safe.
    const std::uint64_t s = slot.seq.load(std::memory_order_relaxed);
    slot.seq.store(s + 1, std::memory_order_relaxed);       // odd: write in progress
    std::atomic_thread_fence(std::memory_order_release);
    std::memcpy(dataPtr(key), src, m_elementSize);
    slot.seq.store(s + 2, std::memory_order_release);       // even: write complete
    return true;
}

inline bool ShmemLVC::read(std::size_t key, void* dst) const noexcept {
    if (key >= m_keyCount || dst == nullptr) {
        return false;
    }
    const SeqSlot& slot = m_seq[key];

    while (true) {
        const std::uint64_t before = slot.seq.load(std::memory_order_acquire);
        if (before == 0) {
            return false;  // never written
        }
        if (before & 1U) {
            continue;  // write in progress; retry
        }
        std::memcpy(dst, dataPtr(key), m_elementSize);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (slot.seq.load(std::memory_order_relaxed) == before) {
            return true;  // no write overlapped the copy
        }
    }
}

inline bool ShmemLVC::hasValue(std::size_t key) const noexcept {
    return key < m_keyCount && m_seq[key].seq.load(std::memory_order_acquire) != 0;
}

}  // namespace muse2::util

