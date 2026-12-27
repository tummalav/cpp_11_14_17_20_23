# ULL Data Structures

Header-only, low-latency data structures used as building blocks for the
trading system in `02_ultra_low_latency/` and `03_trading_apps/`. Each
component is a single self-contained `.hpp`, normally with a matching `_test.cpp` (`BinRingBuffer` currently has none).

| Component | Description |
|---|---|
| `BinDisruptor.hpp` | Bounded multi-writer ring buffer (Disruptor-style). Writers CAS-claim slots and publish in order, via non-blocking `tryWrite` or blocking `write`. Each reader has its own handle and cursor, and writers wait for the slowest reader. |
| `BinLVC.hpp` | Lock-free, fixed-size last-value cache with one writer and many readers. Each slot is seqlock-protected. |
| `BinRingBuffer.hpp` | Bounded, non-blocking multi-writer, multi-reader ring buffer of fixed-size binary objects. Writers claim slots with `fetch_add` and publish in order via a head CAS; readers use cookies and get `TOO_SLOW` when overwritten. |
| `ShmemRingBuffer.hpp` | `BinRingBuffer` placed in a Boost.Interprocess shared-memory segment for cross-process IPC. A header (magic + client header) is validated on attach. Inherits `BinRingBuffer`'s multi-writer, multi-reader semantics. |
| `ShmemLVC.hpp` | Shared-memory last-value cache: one writer process, read-only attachers, seqlock per key. |
| `ConcurrentAddOnlyArray.hpp` | Fixed-capacity, thread-safe append-only array. `pushBack` serializes writers with a mutex; readers load the size with acquire and only touch published elements. Not lock-free. |
| `FixedPrecisionFloat.hpp` | Fixed-point decimal number (`mantissa / 10^EXP`) with a sentinel "undefined" value and tagged constructors. |
| `IntrusiveList.hpp` | Intrusive doubly-linked list. Node type must inherit `IntrusiveList<T>::Hooks`; O(1) link/unlink, O(n) `size()`. |
| `IntrusiveSList.hpp` | Intrusive singly-linked list. Node type must inherit `IntrusiveSList<T>::Hooks`; iterators hold a `T**` link-slot so unlink/insert are O(1) forward-only; `lowerBound()` supports keeping the list ordered. |
| `FixedSizeString.hpp` | Fixed-capacity string for small constant-width fields (e.g. a country/exchange code); checked construction from `std::string_view`, compile-time-rejected construction from a mismatched-length string literal. |
| `FixedCapacityLockingQueue.hpp` | Bounded, blocking MPMC queue (mutex + condition variables) with a `shutdown()` that wakes every blocked `push()`/`pop()`; `pop()`/`lookupFront()` support an optional timeout, plus a non-blocking `nonBlockingPopIf()`. |
| `KeyIndexMap.hpp` | Append-only map from key to a dense, stable integer index, backed by a single raw memory block shareable across processes; each attached handle keeps its own `unordered_map` lookup cache that lazily absorbs keys appended by any other handle. |
| `Histogram.hpp` | Fixed-bucket histogram over `std::chrono` durations with lock-free recording, running min/max/avg, outlier counting, and `getBasicStats()` / `report()` with optional reset. Reconstructed from a partial transcription; `ASSUMPTION:` markers flag unverified parts. |
| `SpinMutex.hpp` | Minimal test-and-test-and-set spinlock satisfying the `Lockable` requirements (drop-in for `std::mutex` with `std::scoped_lock`/`std::lock_guard`); used internally by `KeyIndexMap.hpp`. |

## Dependencies

`BinRingBuffer.hpp` and `ShmemRingBuffer.hpp` include `ShmemTypes.hpp` (placement
tags `Local`, `SharedNew`, `SharedResume`, `SharedAttach`), which is not in this
directory yet. `ShmemRingBuffer.hpp` also needs Boost.Interprocess, and
`BinLVC.hpp` defines its own placement tags until `ShmemTypes.hpp` exists.

## Authorship

Several components were rebuilt from partial or garbled source material (screen
captures and OCR). Each header says so in its top comment. Parts that were not
in the source are marked `ASSUMPTION:` or `NOT IN SOURCE` and must be checked
against the original implementation before use. Conventions follow
`02_ultra_low_latency/lockfree/lockfree_shm_ring_buffers_ipc.cpp`.

## Build

Each test is a standalone translation unit:

Primary target is GCC on RHEL 9 and RHEL 10. RHEL 9 needs `gcc-toolset-13` (or
newer) for full C++20; RHEL 10 ships a suitable system GCC.

```bash
# RHEL 9 (run once per shell)
source /opt/rh/gcc-toolset-13/enable

g++ -std=c++20 -Wall -Wextra -Wpedantic -O2 -pthread \
    BinRingBuffer_test.cpp -o /tmp/binringbuffer_test
/tmp/binringbuffer_test
```

```bash
g++ -std=c++20 -Wall -Wextra -Wpedantic -O2 -pthread \
    FixedPrecisionFloat_test.cpp -o /tmp/fpf_test
/tmp/fpf_test
```

```bash
g++ -std=c++20 -Wall -Wextra -Wpedantic -O2 -pthread \
    FixedSizeString_test.cpp -o /tmp/fss_test
/tmp/fss_test
```

These flags are the intended test configuration. Results have not yet been
re-verified on the RHEL/gcc target. The shared-memory and
seqlock-based tests (`ShmemRingBuffer_test.cpp`, `ShmemLVC_test.cpp`,
`BinLVC_test.cpp`) use a fork-based two-process run and/or repeated runs to
catch intermittent concurrency failures, since ThreadSanitizer/AddressSanitizer
were unavailable (broken runtime) on the machine these were authored on.

