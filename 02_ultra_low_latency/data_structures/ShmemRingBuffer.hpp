//
// ShmemRingBuffer: BinRingBuffer placed in a Boost.Interprocess shared memory
// segment. A header (magic + client header) precedes the ring storage.
//
// Reconstructed from source pasted into ShmemRingBuffer.cpp (originally scrambled
// by an OCR/screenshot paste). Logic, member names, and order are preserved as
// given; only formatting and obvious OCR typos (e.g. "vint32_t" -> std::int32_t,
// "ShmenRingBuffer" -> ShmemRingBuffer, smart quotes) were corrected.
//
// Dependencies not included in the paste: "Misc.hpp" (util::fastRoundUpToMultipleof)
// and "ShmemTypes.hpp" (via BinRingBuffer.hpp).
//
#pragma once

#include "BinRingBuffer.hpp"

#include "Misc.hpp"

#include <boost/interprocess/mapped_region.hpp>
#include <boost/interprocess/shared_memory_object.hpp>

#include <cstdint>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>

namespace muse2::util {

class ShmemRingBuffer : public BinRingBuffer {
public:
    using Magic = std::int64_t;

    ShmemRingBuffer() = default;

    ShmemRingBuffer(Local, std::int32_t objSize, std::int32_t capacity);

    ShmemRingBuffer(SharedNew, const std::string_view& shmemName, Magic magic, std::int32_t objSize,
                    std::int32_t capacity, std::int32_t clientHeaderSize,
                    const std::function<void(void*)>& headerInitFunc, bool failIfExists);

    ShmemRingBuffer(SharedResume, const std::string_view& shmemName, Magic magic, std::int32_t objSize,
                    std::int32_t capacity, const std::function<std::uint32_t(void*)>& headerInspectFunc);

    ShmemRingBuffer(SharedAttach, const std::string_view& shmemName, Magic magic,
                    const std::function<std::uint32_t(void*)>& headerInspectFunc);

    ShmemRingBuffer(const ShmemRingBuffer&) = delete;
    ShmemRingBuffer(ShmemRingBuffer&&) noexcept;
    ~ShmemRingBuffer() noexcept;

    ShmemRingBuffer& operator=(const ShmemRingBuffer&) = delete;
    ShmemRingBuffer& operator=(ShmemRingBuffer&&) noexcept;

    [[nodiscard]] const void* getClientHeader() const noexcept { return m_headerPtr->clientHeader; }

    [[nodiscard]] const std::string& getShmemName() const noexcept { return m_shmemName; }

private:
    struct Header {
        Magic magic;
        alignas(Magic) char clientHeader[];
        // alignas(BinRingBuffer::REQUIRED_STORAGE_ALIGNMENT) char buf[];  // ring storage follows header
    };

    Header* m_headerPtr = nullptr;
    std::int32_t m_clientHeaderSize = 0;
    boost::interprocess::mapped_region m_shmRegion;
    std::string m_shmemName;
    bool m_removeShmemOnDestruction = false;

    static std::int32_t calcRingBufferOffset(std::int32_t clientHeaderSize) {
        return static_cast<std::int32_t>(util::fastRoundUpToMultipleof(
            sizeof(Header) + static_cast<std::size_t>(clientHeaderSize), BinRingBuffer::REQUIRED_STORAGE_ALIGNMENT));
    }

    static std::int32_t calcRequiredMemSize(std::int32_t clientHeaderSize, std::int32_t objSize,
                                            std::int32_t capacity) {
        return calcRingBufferOffset(clientHeaderSize) + BinRingBuffer::calcRingBufSize(objSize, capacity);
    }

    void cleanup() noexcept;
};

}  // namespace muse2::util

