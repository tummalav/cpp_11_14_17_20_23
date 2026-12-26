//
// BinRingBuffer.cpp: implementation of muse2::util::BinRingBuffer.
// See BinRingBuffer.hpp for the contract.
//
// Reconstructed from source pasted into this file (originally scrambled by an
// OCR/screenshot paste). Logic, member names, and order are preserved as given;
// only formatting and obvious OCR typos were corrected.
//
#include "BinRingBuffer.hpp"

#include <stdexcept>

namespace muse2::util {

BinRingBuffer::BinRingBuffer() noexcept : m_objSize(0), m_capacity(0), m_isMyBuffer(false) {}

BinRingBuffer::BinRingBuffer(Local, std::int32_t objSize, std::int32_t capacity) noexcept
    : m_ringPtr(reinterpret_cast<Ring*>(::operator new(calcRingBufSize(objSize, capacity)))),  // NOLINT
      m_objSize(objSize),
      m_capacity(capacity),
      m_isMyBuffer(true) {
    initRingBuf(m_objSize, m_capacity);
}

BinRingBuffer::BinRingBuffer(SharedNew, void* buf, std::int32_t objSize, std::int32_t capacity) noexcept
    : m_ringPtr(reinterpret_cast<Ring*>(buf)),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
      m_objSize(objSize),
      m_capacity(capacity),
      m_isMyBuffer(false) {
    initRingBuf(objSize, capacity);
}

BinRingBuffer::BinRingBuffer(SharedResume, void* buf, std::int32_t objSize, std::int32_t capacity)
    : m_ringPtr(reinterpret_cast<Ring*>(buf)),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
      m_objSize(m_ringPtr->objSize),
      m_capacity(m_ringPtr->capacity),
      m_isMyBuffer(false) {
    if (m_objSize < objSize || m_capacity < capacity) {
        throw std::runtime_error("Incompatible Ring Buffer.");
    }
}

BinRingBuffer::BinRingBuffer(SharedAttach, void* buf) noexcept
    : m_ringPtr(reinterpret_cast<Ring*>(buf)),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
      m_objSize(m_ringPtr->objSize),
      m_capacity(m_ringPtr->capacity),
      m_isMyBuffer(false) {}

BinRingBuffer::BinRingBuffer(BinRingBuffer&& o) noexcept
    : m_ringPtr(o.m_ringPtr),
      m_objSize(o.m_objSize),
      m_capacity(o.m_capacity),
      m_isMyBuffer(o.m_isMyBuffer) {
    o.m_ringPtr = nullptr;
    o.m_capacity = 0;
}

void BinRingBuffer::initRingBuf(std::int32_t objSize, std::int32_t capacity) noexcept {
    m_ringPtr->objSize = objSize;
    m_ringPtr->capacity = capacity;
    m_ringPtr->head = capacity - 1;
    m_ringPtr->tail = 0;
}

void BinRingBuffer::cleanup() noexcept {
    if (m_isMyBuffer) {
        ::operator delete(m_ringPtr);  // NOLINT
    }
    m_ringPtr = nullptr;
}

BinRingBuffer& BinRingBuffer::operator=(BinRingBuffer&& o) noexcept {
    cleanup();
    m_ringPtr = o.m_ringPtr;
    m_objSize = o.m_objSize;
    m_capacity = o.m_capacity;
    m_isMyBuffer = o.m_isMyBuffer;
    o.m_ringPtr = nullptr;
    return *this;
}

}  // namespace muse2::util

