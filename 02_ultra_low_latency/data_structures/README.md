# ULL Data Structures

Header-only, low-latency data structures used as building blocks for the
trading system in `02_ultra_low_latency/` and `03_trading_apps/`. Each
component is a single self-contained `.hpp` with a matching `_test.cpp`.

| Component | Description |
|---|---|
| `BinDisruptor.hpp` | Bounded MPMC ring buffer (Disruptor-style): writers CAS-claim slots and publish in order; readers are bounded by the slowest cursor. |
| `BinLVC.hpp` | Lock-free, fixed-size last-value cache. One seqlock-protected slot per key; single writer per key, lock-free readers. |
| `BinRingBuffer.hpp` | Bounded lock-free SPSC ring buffer with power-of-two capacity, cache-line-separated head/tail, and cached opposite-side indices. |
| `ShmemRingBuffer.hpp` | POSIX shared-memory SPSC ring buffer (`shm_open`/`mmap`) for cross-process IPC, with header validation on attach. |
| `ShmemLVC.hpp` | Shared-memory last-value cache: one writer process, read-only attachers, seqlock per key. |
| `ConcurrentAddOnlyArray.hpp` | Fixed-capacity lock-free append-only array (`fetch_add` reservation + release-store publication). |
| `FixedPrecisionFloat.hpp` | Fixed-point decimal number (`mantissa / 10^EXP`) with a sentinel "undefined" value and tagged constructors. |
| `IntrusiveList.hpp` | Intrusive doubly-linked list. Node type must inherit `IntrusiveList<T>::Hooks`; O(1) link/unlink, O(n) `size()`. |
| `IntrusiveSList.hpp` | Intrusive singly-linked list. Node type must inherit `IntrusiveSList<T>::Hooks`; iterators hold a `T**` link-slot so unlink/insert are O(1) forward-only; `lowerBound()` supports keeping the list ordered. |
| `FixedSizeString.hpp` | Fixed-capacity string for small constant-width fields (e.g. a country/exchange code); checked construction from `std::string_view`, compile-time-rejected construction from a mismatched-length string literal. |
| `FixedCapacityLockingQueue.hpp` | Bounded, blocking MPMC queue (mutex + condition variables) with a `shutdown()` that wakes every blocked `push()`/`pop()`; `pop()`/`lookupFront()` support an optional timeout, plus a non-blocking `nonBlockingPopIf()`. |
| `KeyIndexMap.hpp` | Append-only map from key to a dense, stable integer index, backed by a single raw memory block shareable across processes; each attached handle keeps its own `unordered_map` lookup cache that lazily absorbs keys appended by any other handle. |
| `SpinMutex.hpp` | Minimal test-and-test-and-set spinlock satisfying the `Lockable` requirements (drop-in for `std::mutex` with `std::scoped_lock`/`std::lock_guard`); used internally by `KeyIndexMap.hpp`. |

## Authorship

All components in this directory are original implementations by the author.
They follow the conventions of `02_ultra_low_latency/lockfree/lockfree_shm_ring_buffers_ipc.cpp`.
Design assumptions where the intent needed a decision are marked `ASSUMPTION:` in the header comments.

## Build

Each test is a standalone translation unit:

```bash
clang++ -std=c++20 -Wall -Wextra -Wpedantic -O2 -pthread \
    BinRingBuffer_test.cpp -o /tmp/binringbuffer_test
/tmp/binringbuffer_test
```

On this repo's primary dev machine, Apple's bundled clang (Command Line
Tools) is too old for `<concepts>`/C++20; use Homebrew's LLVM instead:

```bash
/usr/local/opt/llvm/bin/clang++ -std=c++20 \
    -isysroot /Library/Developer/CommandLineTools/SDKs/MacOSX.sdk \
    -Wall -Wextra -Wpedantic -O2 -pthread \
    FixedPrecisionFloat_test.cpp -o /tmp/fpf_test
```

Tests that pull in more of libc++ (e.g. `<sstream>`, `<unordered_set>`, such as
`FixedSizeString_test.cpp`) may fail to link against Homebrew LLVM's `clang++`
with "symbol(s) not found" / missing vtable errors unless its own libc++ is
selected explicitly:

```bash
/usr/local/opt/llvm/bin/clang++ -std=c++20 -stdlib=libc++ \
    -isysroot /Library/Developer/CommandLineTools/SDKs/MacOSX.sdk \
    -Wall -Wextra -Wpedantic -O2 -pthread \
    -L/usr/local/opt/llvm/lib/c++ -Wl,-rpath,/usr/local/opt/llvm/lib/c++ \
    FixedSizeString_test.cpp -o /tmp/fss_test
```

All tests pass with no warnings under these flags. The shared-memory and
seqlock-based tests (`ShmemRingBuffer_test.cpp`, `ShmemLVC_test.cpp`,
`BinLVC_test.cpp`) use a fork-based two-process run and/or repeated runs to
catch intermittent concurrency failures, since ThreadSanitizer/AddressSanitizer
were unavailable (broken runtime) on the machine these were authored on.

