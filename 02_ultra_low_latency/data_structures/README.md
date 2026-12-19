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

## ASSUMPTION / reconstruction notice

`BinDisruptor.hpp`, `BinLVC.hpp`, `BinRingBuffer.hpp`, `ShmemRingBuffer.hpp`,
`ShmemLVC.hpp`, `FixedPrecisionFloat.hpp`, and `IntrusiveList.hpp` were
reconstructed from partial or corrupted sources (IDE screen captures, or —
for the shared-memory structures — no original at all; they were designed
from scratch following this repo's conventions and
`02_ultra_low_latency/lockfree/lockfree_shm_ring_buffers_ipc.cpp`).
Places where the original intent was unclear are marked `ASSUMPTION:` in the
header comments. Verify against any original implementation before relying
on these in production.

`ConcurrentAddOnlyArray.hpp` has no known original; it was designed fresh.

`IntrusiveList.hpp`'s source capture was clipped partway through
`pushFront()`/`pushBack()`; `pushBack()`, `popFront()`, and `popBack()` were
reconstructed to mirror the captured `pushFront()`/`unlink()` logic. A
`BitSet.hpp` referenced only by filename in the same IDE screenshot has not
been reconstructed — no content for it was captured.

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

All tests pass with no warnings under these flags. The shared-memory and
seqlock-based tests (`ShmemRingBuffer_test.cpp`, `ShmemLVC_test.cpp`,
`BinLVC_test.cpp`) use a fork-based two-process run and/or repeated runs to
catch intermittent concurrency failures, since ThreadSanitizer/AddressSanitizer
were unavailable (broken runtime) on the machine these were authored on.

