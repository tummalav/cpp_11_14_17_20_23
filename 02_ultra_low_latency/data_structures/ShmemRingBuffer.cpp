//
// ShmemRingBuffer.cpp: implementation of muse2::util::ShmemRingBuffer.
// See ShmemRingBuffer.hpp for the contract.
//
// Reconstructed from source pasted into this file (originally scrambled by an
// OCR/screenshot paste). Logic, member names, and order are preserved as given;
// only formatting and obvious OCR typos were corrected. Known gaps in the paste
// were completed as noted inline.
//
#include "ShmemRingBuffer.hpp"

#include <cstring>
#include <sstream>
#include <stdexcept>

namespace muse2::util {

ShmemRingBuffer::ShmemRingBuffer(Local, std::int32_t objSize, std::int32_t capacity)
    : BinRingBuffer(Local(), objSize, capacity) {}

ShmemRingBuffer::ShmemRingBuffer(SharedNew, const std::string_view& shmemName, Magic magic, std::int32_t objSize,
                                 std::int32_t capacity, std::int32_t clientHeaderSize,
                                 const std::function<void(void*)>& headerInitFunc, bool failIfExists)
    : m_clientHeaderSize(clientHeaderSize), m_shmemName(shmemName) {
    try {
        boost::interprocess::shared_memory_object shm;
        if (failIfExists) {
            shm = boost::interprocess::shared_memory_object(boost::interprocess::create_only, m_shmemName.data(),
                                                            boost::interprocess::read_write);
        } else {
            shm = boost::interprocess::shared_memory_object(boost::interprocess::open_or_create, m_shmemName.data(),
                                                            boost::interprocess::read_write);
        }

        const auto shmemSize = calcRequiredMemSize(clientHeaderSize, objSize, capacity);
        shm.truncate(shmemSize);

        m_shmRegion = boost::interprocess::mapped_region(shm, boost::interprocess::read_write);

        // NOLINTNEXTLINE (cppcoreguidelines-pro-type-reinterpret-cast)
        m_headerPtr = reinterpret_cast<Header*>(m_shmRegion.get_address());
        std::memset(m_headerPtr, 0, static_cast<std::size_t>(shmemSize));  // paste used undefined 'shmemSize'; fixed

        headerInitFunc(static_cast<void*>(m_headerPtr->clientHeader));

        static_cast<BinRingBuffer&>(*this) = BinRingBuffer(
            SharedNew(),
            reinterpret_cast<char*>(m_headerPtr) + calcRingBufferOffset(clientHeaderSize),  // NOLINT
            objSize, capacity);

        __atomic_store_n(&m_headerPtr->magic, magic, __ATOMIC_RELEASE);
    } catch (const boost::interprocess::interprocess_exception& ex) {
        cleanup();
        std::stringstream ss;
        ss << "Could not create shmem '" << m_shmemName << "' [" << ex.what() << "].";
        throw std::runtime_error(ss.str());
    } catch (...) {
        cleanup();
        throw;
    }
}

ShmemRingBuffer::ShmemRingBuffer(SharedResume, const std::string_view& shmemName, Magic magic,
                                 std::int32_t objSize, std::int32_t capacity,
                                 const std::function<std::uint32_t(void*)>& headerInspectFunc)
    : m_shmemName(shmemName) {
    try {
        const boost::interprocess::shared_memory_object shm(boost::interprocess::open_only, m_shmemName.data(),
                                                            boost::interprocess::read_write);
        m_shmRegion = boost::interprocess::mapped_region(shm, boost::interprocess::read_write);

        // NOLINTNEXTLINE (cppcoreguidelines-pro-type-reinterpret-cast)
        m_headerPtr = reinterpret_cast<Header*>(m_shmRegion.get_address());

        if (__atomic_load_n(&m_headerPtr->magic, __ATOMIC_ACQUIRE) != magic) {
            std::stringstream ss;
            ss << "Incompatible or uninitialized shmem '" << m_shmemName << "'.";
            throw std::runtime_error(ss.str());
        }

        m_clientHeaderSize =
            static_cast<std::int32_t>(headerInspectFunc(static_cast<void*>(m_headerPtr->clientHeader)));

        static_cast<BinRingBuffer&>(*this) = BinRingBuffer(
            SharedResume(),
            reinterpret_cast<char*>(m_headerPtr) + calcRingBufferOffset(m_clientHeaderSize),  // NOLINT
            objSize, capacity);

        m_removeShmemOnDestruction = true;
    } catch (const boost::interprocess::interprocess_exception& ex) {
        cleanup();
        std::stringstream ss;
        ss << "Could not open shmem '" << m_shmemName << "' [" << ex.what() << "].";
        throw std::runtime_error(ss.str());
    } catch (...) {
        cleanup();
        throw;
    }
}

ShmemRingBuffer::ShmemRingBuffer(SharedAttach, const std::string_view& shmemName, Magic magic,
                                 const std::function<std::uint32_t(void*)>& headerInspectFunc)
    : m_shmemName(shmemName) {
    try {
        const boost::interprocess::shared_memory_object shm(boost::interprocess::open_only, m_shmemName.data(),
                                                            boost::interprocess::read_only);
        m_shmRegion = boost::interprocess::mapped_region(shm, boost::interprocess::read_only);

        // NOLINTNEXTLINE (cppcoreguidelines-pro-type-reinterpret-cast)
        m_headerPtr = reinterpret_cast<Header*>(m_shmRegion.get_address());

        if (__atomic_load_n(&m_headerPtr->magic, __ATOMIC_ACQUIRE) != magic) {
            std::stringstream ss;
            ss << "Incompatible or uninitialized shmem '" << m_shmemName << "'.";
            throw std::runtime_error(ss.str());
        }

        m_clientHeaderSize =
            static_cast<std::int32_t>(headerInspectFunc(static_cast<void*>(m_headerPtr->clientHeader)));

        static_cast<BinRingBuffer&>(*this) = BinRingBuffer(
            SharedAttach(),
            reinterpret_cast<char*>(m_headerPtr) + calcRingBufferOffset(m_clientHeaderSize));  // NOLINT
    } catch (const boost::interprocess::interprocess_exception& ex) {
        cleanup();
        std::stringstream ss;
        ss << "Could not open shmem '" << m_shmemName << "' [" << ex.what() << "].";
        throw std::runtime_error(ss.str());
    } catch (...) {
        cleanup();
        throw;
    }
}

ShmemRingBuffer::ShmemRingBuffer(ShmemRingBuffer&& o) noexcept
    : BinRingBuffer(std::move(o)),
      m_headerPtr(o.m_headerPtr),
      m_clientHeaderSize(o.m_clientHeaderSize),  // not in paste; added so the copied header size is kept
      m_shmRegion(std::move(o.m_shmRegion)),
      m_shmemName(std::move(o.m_shmemName)),
      m_removeShmemOnDestruction(o.m_removeShmemOnDestruction) {
    o.m_headerPtr = nullptr;
    o.m_removeShmemOnDestruction = false;  // NOLINT
}

ShmemRingBuffer::~ShmemRingBuffer() noexcept { cleanup(); }

ShmemRingBuffer& ShmemRingBuffer::operator=(ShmemRingBuffer&& o) noexcept {
    cleanup();
    m_headerPtr = o.m_headerPtr;
    m_clientHeaderSize = o.m_clientHeaderSize;  // not in paste; added to match the move constructor
    m_shmRegion = std::move(o.m_shmRegion);
    m_shmemName = std::move(o.m_shmemName);
    m_removeShmemOnDestruction = o.m_removeShmemOnDestruction;
    o.m_headerPtr = nullptr;
    o.m_removeShmemOnDestruction = false;
    BinRingBuffer::operator=(std::move(o));
    return *this;
}

void ShmemRingBuffer::cleanup() noexcept {
    if (m_removeShmemOnDestruction) {
        // boost::interprocess::shared_memory_object::remove(m_shmemName.c_str());  // disabled in paste
        m_removeShmemOnDestruction = false;
    }
}

}  // namespace muse2::util

