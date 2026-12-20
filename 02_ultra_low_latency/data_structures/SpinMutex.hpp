//
// SpinMutex: a simple, allocation-free spinlock satisfying the standard
// Lockable requirements (lock()/try_lock()/unlock()), so it is a drop-in
// replacement for std::mutex with std::scoped_lock/std::unique_lock/std::lock_guard.
//
// Appropriate for very short, usually-uncontended critical sections on a hot
// path, where the risk of a futex-based std::mutex making a syscall outweighs
// a brief busy-wait. Uses test-and-test-and-set (an acquire-ordered load
// before attempting the exchange) so a contended lock is spun on with plain
// reads rather than hammering the cache line with atomic read-modify-write
// operations.
//
// Not reentrant (locking twice from the same thread deadlocks it), not fair
// (no ordering guarantee among waiters), and wastes CPU while contended --
// do not use it for long critical sections or where many threads may
// contend simultaneously; prefer std::mutex there.
//
// Designed fresh for this repo (no original source was captured for this
// file); it exists as a lightweight dependency of KeyIndexMap.hpp.
//
#pragma once

#include <atomic>

namespace muse2::util {

class SpinMutex {
public:
    SpinMutex() noexcept = default;
    SpinMutex(const SpinMutex&) = delete;
    SpinMutex(SpinMutex&&) = delete;
    SpinMutex& operator=(const SpinMutex&) = delete;
    SpinMutex& operator=(SpinMutex&&) = delete;
    ~SpinMutex() = default;

    void lock() noexcept {
        while (true) {
            if (!m_locked.exchange(true, std::memory_order_acquire)) {
                return;
            }
            // Spin on a plain load (not an atomic RMW) while the lock looks held, to avoid
            // generating coherence traffic on every spin iteration under contention.
            while (m_locked.load(std::memory_order_relaxed)) {
                cpuRelax();
            }
        }
    }

    [[nodiscard]] bool try_lock() noexcept { return !m_locked.exchange(true, std::memory_order_acquire); }

    void unlock() noexcept { m_locked.store(false, std::memory_order_release); }

private:
    static void cpuRelax() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#elif defined(__aarch64__)
        asm volatile("yield" ::: "memory");
#else
        std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
    }

    std::atomic<bool> m_locked{false};
};

}  // namespace muse2::util

