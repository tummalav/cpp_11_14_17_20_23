//
// ShmemRingBuffer: bounded lock-free SPSC ring buffer in POSIX shared memory.
//
// Lets two processes exchange fixed-size binary records with no kernel calls on
// the hot path. The creator maps and initialises a named segment (shm_open +
// mmap); other processes attach to the same name.
//
// Contract:
//   - Exactly one producer (tryPush) and one consumer (tryPop) across all processes.
//   - Each side must be driven by a single thread.
//   - Records are copied byte-wise, so they must be trivially copyable and must
//     not contain pointers (process-local addresses are not valid in another process).
//   - The creator owns the segment and unlinks it on destruction. Start the creator first.
//
// Layout (identical in every process, validated on attach):
//   [ Control: header line | head line | tail line ][ capacity * elementSize data bytes ]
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

class ShmemRingBuffer {
public:
    using ElementSize = std::size_t;

    static constexpr std::size_t kCacheLine = 64;

    /**
     * @brief Creates a new ring. Any stale segment with the same name is removed first.
     * @param name        POSIX shm name, must start with '/'.
     * @param elementSize Bytes per record (> 0).
     * @param minCapacity Minimum record count; rounded up to a power of two (> 0).
     */
    [[nodiscard]] static std::unique_ptr<ShmemRingBuffer> create(const std::string& name,
                                                                 ElementSize elementSize,
                                                                 std::size_t minCapacity);

    /**
     * @brief Attaches to an existing ring created by another process.
     * @param expectedElementSize Must match the creator's element size.
     * @throws std::runtime_error if the segment is missing, malformed, or has a different element size.
     */
    [[nodiscard]] static std::unique_ptr<ShmemRingBuffer> attach(const std::string& name,
                                                                 ElementSize expectedElementSize);

    ~ShmemRingBuffer();

    ShmemRingBuffer(const ShmemRingBuffer&) = delete;
    ShmemRingBuffer(ShmemRingBuffer&&) = delete;
    ShmemRingBuffer& operator=(const ShmemRingBuffer&) = delete;
    ShmemRingBuffer& operator=(ShmemRingBuffer&&) = delete;

    /** Producer: copies one record into the ring. Does not block. @return false if full. */
    [[nodiscard]] bool tryPush(const void* src) noexcept;

    /** Consumer: copies the oldest record out and removes it. Does not block. @return false if empty. */
    [[nodiscard]] bool tryPop(void* dst) noexcept;

    /** @return Number of records currently stored (approximate under concurrent use). */
    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }

    [[nodiscard]] std::size_t capacity() const noexcept { return m_capacity; }
    [[nodiscard]] ElementSize elementSize() const noexcept { return m_elementSize; }
    [[nodiscard]] const std::string& name() const noexcept { return m_name; }

private:
    static constexpr std::uint64_t kMagic = 0x53484D52'42554631ULL;  // "SHMRBUF1"
    static constexpr std::uint64_t kVersion = 1;

    struct alignas(kCacheLine) Header {
        std::atomic<std::uint64_t> magic;  // written last by the creator; checked by attachers
        std::uint64_t version;
        std::uint64_t elementSize;
        std::uint64_t capacity;
    };

    struct Control {
        Header header;                                          // one cache line
        alignas(kCacheLine) std::atomic<std::uint64_t> head;    // producer position
        alignas(kCacheLine) std::atomic<std::uint64_t> tail;    // consumer position
    };

    static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
                  "64-bit atomics must be lock-free to be usable across processes");
    static_assert(sizeof(Control) % kCacheLine == 0, "data region must start on a cache line");

    ShmemRingBuffer(std::string name, int fd, void* base, std::size_t mapSize, bool owner) noexcept;

    static std::string sysError(const char* what);
    static void validateName(const std::string& name);

    std::string m_name;
    int m_fd = -1;
    void* m_base = nullptr;
    std::size_t m_mapSize = 0;
    bool m_owner = false;

    Control* m_ctl = nullptr;
    std::byte* m_data = nullptr;
    ElementSize m_elementSize = 0;
    std::size_t m_capacity = 0;
    std::size_t m_mask = 0;

    // Process-local caches of the other side's position (reduce cross-core traffic).
    std::size_t m_cachedTail = 0;  // producer side
    std::size_t m_cachedHead = 0;  // consumer side
};

// ---------------------------------------------------------------------------
// Implementation
// ---------------------------------------------------------------------------

inline ShmemRingBuffer::ShmemRingBuffer(std::string name, int fd, void* base, std::size_t mapSize, bool owner) noexcept
    : m_name(std::move(name)),
      m_fd(fd),
      m_base(base),
      m_mapSize(mapSize),
      m_owner(owner),
      m_ctl(static_cast<Control*>(base)),
      m_data(static_cast<std::byte*>(base) + sizeof(Control)) {}

inline ShmemRingBuffer::~ShmemRingBuffer() {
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

inline std::string ShmemRingBuffer::sysError(const char* what) {
    return std::string(what) + ": " + std::strerror(errno);
}

inline void ShmemRingBuffer::validateName(const std::string& name) {
    if (name.size() < 2 || name[0] != '/') {
        throw std::invalid_argument("shared memory name must start with '/': " + name);
    }
}

inline std::unique_ptr<ShmemRingBuffer> ShmemRingBuffer::create(const std::string& name,
                                                                ElementSize elementSize,
                                                                std::size_t minCapacity) {
    validateName(name);
    if (elementSize == 0 || minCapacity == 0) {
        throw std::invalid_argument("elementSize and minCapacity must be > 0");
    }

    std::size_t capacity = 1;
    while (capacity < minCapacity) {
        capacity <<= 1U;
    }
    const std::size_t mapSize = sizeof(Control) + capacity * elementSize;

    shm_unlink(name.c_str());  // remove any stale segment; error ignored (may not exist)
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

    // The ring takes ownership of fd and base from here on; its destructor cleans up.
    std::unique_ptr<ShmemRingBuffer> ring(new ShmemRingBuffer(name, fd, base, mapSize, true));

    Control* ctl = new (base) Control();
    ctl->header.version = kVersion;
    ctl->header.elementSize = elementSize;
    ctl->header.capacity = capacity;
    ctl->head.store(0, std::memory_order_relaxed);
    ctl->tail.store(0, std::memory_order_relaxed);
    ctl->header.magic.store(kMagic, std::memory_order_release);  // publish last

    ring->m_elementSize = elementSize;
    ring->m_capacity = capacity;
    ring->m_mask = capacity - 1;
    return ring;
}

inline std::unique_ptr<ShmemRingBuffer> ShmemRingBuffer::attach(const std::string& name,
                                                                ElementSize expectedElementSize) {
    validateName(name);

    const int fd = shm_open(name.c_str(), O_RDWR, 0);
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
    if (mapSize < sizeof(Control)) {
        close(fd);
        throw std::runtime_error("shared memory segment too small: " + name);
    }

    void* base = mmap(nullptr, mapSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) {
        const std::string err = sysError("mmap(attach)");
        close(fd);
        throw std::runtime_error(err);
    }

    // From here the ring owns fd and base; any throw below unmaps and closes via its destructor.
    std::unique_ptr<ShmemRingBuffer> ring(new ShmemRingBuffer(name, fd, base, mapSize, false));
    const Control* ctl = ring->m_ctl;

    if (ctl->header.magic.load(std::memory_order_acquire) != kMagic) {
        throw std::runtime_error("not a ShmemRingBuffer segment (or still initialising): " + name);
    }
    if (ctl->header.version != kVersion) {
        throw std::runtime_error("ShmemRingBuffer version mismatch: " + name);
    }
    if (ctl->header.elementSize != expectedElementSize) {
        throw std::runtime_error("ShmemRingBuffer element size mismatch: " + name);
    }
    const std::uint64_t capacity = ctl->header.capacity;
    if (capacity == 0 || (capacity & (capacity - 1)) != 0 ||
        mapSize < sizeof(Control) + capacity * ctl->header.elementSize) {
        throw std::runtime_error("ShmemRingBuffer segment is corrupt: " + name);
    }

    ring->m_elementSize = expectedElementSize;
    ring->m_capacity = static_cast<std::size_t>(capacity);
    ring->m_mask = ring->m_capacity - 1;
    return ring;
}

inline bool ShmemRingBuffer::tryPush(const void* src) noexcept {
    const std::size_t head = m_ctl->head.load(std::memory_order_relaxed);  // only producer writes head
    if (head - m_cachedTail == m_capacity) {
        m_cachedTail = m_ctl->tail.load(std::memory_order_acquire);
        if (head - m_cachedTail == m_capacity) {
            return false;  // full
        }
    }
    std::memcpy(m_data + (head & m_mask) * m_elementSize, src, m_elementSize);
    m_ctl->head.store(head + 1, std::memory_order_release);  // publish record
    return true;
}

inline bool ShmemRingBuffer::tryPop(void* dst) noexcept {
    const std::size_t tail = m_ctl->tail.load(std::memory_order_relaxed);  // only consumer writes tail
    if (tail == m_cachedHead) {
        m_cachedHead = m_ctl->head.load(std::memory_order_acquire);
        if (tail == m_cachedHead) {
            return false;  // empty
        }
    }
    std::memcpy(dst, m_data + (tail & m_mask) * m_elementSize, m_elementSize);
    m_ctl->tail.store(tail + 1, std::memory_order_release);  // free slot
    return true;
}

inline std::size_t ShmemRingBuffer::size() const noexcept {
    const std::size_t head = m_ctl->head.load(std::memory_order_acquire);
    const std::size_t tail = m_ctl->tail.load(std::memory_order_acquire);
    return head - tail;  // wrapping arithmetic; no masking needed
}

}  // namespace muse2::util


