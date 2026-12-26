//
// Created by Krapa Haritha on 20/12/26.
//
#include "BinDisruptor.hpp"

#include <stdlib.h>  // posix_memalign

namespace muse2::util {

void BinDisruptor::setCapacity(ElementSize elementSize, Index capacity) {
    assert(!isRunning());
    assert(elementSize > 0 && capacity > 0);

    // NOT IN SOURCE: cache-line aligned storage for the ring elements.
    const auto bytes = static_cast<std::size_t>(elementSize) * static_cast<std::size_t>(capacity);
    void* mem = nullptr;
    if (posix_memalign(&mem, 64, bytes) != 0) {
        throw std::bad_alloc();
    }

    m_buffer.reset(static_cast<std::byte*>(mem));
    m_elementSize = elementSize;
    m_capacity = capacity;
}

void BinDisruptor::start() {
    assert(!m_started);
    assert(m_capacity > 0);  // NOT IN SOURCE

    m_started = true;
    m_running.store(true, std::memory_order_release);
}

// NOT IN SOURCE: slowest reader's position; the writer head if there are no readers.
BinDisruptor::Index BinDisruptor::calcMinReadIndex() const noexcept {
    if (m_readerCursors.empty()) {
        return m_writerHead.load(std::memory_order_acquire);
    }

    Index minIndex = m_readerCursors.front()->index.load(std::memory_order_acquire);
    for (const auto& cursor : m_readerCursors) {
        minIndex = std::min(minIndex, cursor->index.load(std::memory_order_acquire));
    }
    return minIndex;
}

}  // namespace muse2::util

