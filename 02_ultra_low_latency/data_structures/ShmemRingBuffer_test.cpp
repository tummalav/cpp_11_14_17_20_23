// Tests for ShmemRingBuffer.hpp: single-process semantics and a two-process (fork) SPSC run.
// Build: clang++ -std=c++2a -Wall -Wextra -Wpedantic -O2 -pthread ShmemRingBuffer_test.cpp -o shmem_ringbuffer_test

#include "ShmemRingBuffer.hpp"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <type_traits>
#include <unistd.h>

using muse2::util::ShmemRingBuffer;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// Plain data only: no pointers, so it is valid in any process that maps the segment.
struct Record {
    std::uint64_t seq;
    std::uint64_t check;  // always ~seq
    std::uint64_t pad;
};
static_assert(std::is_trivially_copyable<Record>::value, "Record must be trivially copyable");

std::string uniqueName(const char* tag) {
    return "/shmem_rb_" + std::string(tag) + "_" + std::to_string(static_cast<long>(getpid()));
}

void testCreateAttachSingleProcess() {
    const std::string name = uniqueName("single");
    auto owner = ShmemRingBuffer::create(name, sizeof(Record), 5);  // rounds up to 8
    check(owner->capacity() == 8, "capacity rounded to power of two");
    check(owner->elementSize() == sizeof(Record), "element size");
    check(owner->empty(), "new ring empty");

    Record out{};
    check(!owner->tryPop(&out), "pop from empty fails");

    // Attach a second mapping of the same segment (as another process would).
    auto peer = ShmemRingBuffer::attach(name, sizeof(Record));
    check(peer->capacity() == 8, "peer sees same capacity");

    for (std::uint64_t i = 0; i < 8; ++i) {
        Record r{i, ~i, 0};
        check(owner->tryPush(&r), "push below capacity");
    }
    Record extra{99, ~std::uint64_t{99}, 0};
    check(!owner->tryPush(&extra), "push when full fails");
    check(peer->size() == 8, "peer sees size");

    // Consume through the peer mapping: FIFO order.
    for (std::uint64_t i = 0; i < 8; ++i) {
        check(peer->tryPop(&out) && out.seq == i && out.check == ~i, "FIFO order across mappings");
    }
    check(peer->empty(), "peer empty after draining");

    // Wrap-arounds.
    std::uint64_t next = 0;
    std::uint64_t expected = 0;
    for (int round = 0; round < 1000; ++round) {
        for (int i = 0; i < 3; ++i) {
            Record r{next, ~next, 0};
            check(owner->tryPush(&r), "push during wrap test");
            ++next;
        }
        for (int i = 0; i < 3; ++i) {
            check(peer->tryPop(&out) && out.seq == expected && out.check == ~expected, "order across wraps");
            ++expected;
        }
    }
    check(owner->empty(), "empty after wrap test");
}

void testAttachValidation() {
    const std::string name = uniqueName("validate");
    auto owner = ShmemRingBuffer::create(name, sizeof(Record), 4);

    bool threw = false;
    try {
        auto bad = ShmemRingBuffer::attach(name, sizeof(Record) + 8);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "attach with wrong element size throws");

    threw = false;
    try {
        auto missing = ShmemRingBuffer::attach(uniqueName("does_not_exist"), sizeof(Record));
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "attach to missing segment throws");

    threw = false;
    try {
        auto noSlash = ShmemRingBuffer::create("no_leading_slash", sizeof(Record), 4);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "name without leading '/' rejected");

    threw = false;
    try {
        auto zero = ShmemRingBuffer::create(uniqueName("zero"), 0, 4);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "zero element size rejected");
}

void testOwnerUnlinksOnDestruction() {
    const std::string name = uniqueName("unlink");
    {
        auto owner = ShmemRingBuffer::create(name, sizeof(Record), 4);
    }  // owner destroyed here: segment unlinked
    bool threw = false;
    try {
        auto gone = ShmemRingBuffer::attach(name, sizeof(Record));
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "segment removed when owner is destroyed");
}

// Two real processes: the parent produces, a forked child attaches and consumes.
void testTwoProcesses() {
    constexpr std::uint64_t kCount = 2'000'000;
    const std::string name = uniqueName("fork");

    auto producer = ShmemRingBuffer::create(name, sizeof(Record), 1024);

    const pid_t pid = fork();
    if (pid < 0) {
        check(false, "fork");
        return;
    }

    if (pid == 0) {
        // Child: consumer. Uses _exit so it does not run the parent's destructors.
        int code = 0;
        try {
            auto consumer = ShmemRingBuffer::attach(name, sizeof(Record));
            Record out{};
            for (std::uint64_t i = 0; i < kCount; ++i) {
                while (!consumer->tryPop(&out)) {
                    std::this_thread::yield();
                }
                if (out.seq != i || out.check != ~i) {
                    code = 2;  // out of order or corrupted
                    break;
                }
            }
        } catch (...) {
            code = 3;
        }
        _exit(code);
    }

    // Parent: producer.
    for (std::uint64_t i = 0; i < kCount; ++i) {
        Record r{i, ~i, 0};
        while (!producer->tryPush(&r)) {
            std::this_thread::yield();
        }
    }

    int status = 0;
    waitpid(pid, &status, 0);
    const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    check(ok, "child received all records in order and uncorrupted across processes");
    check(producer->empty(), "ring empty after cross-process transfer");
}

}  // namespace

int main() {
    testCreateAttachSingleProcess();
    testAttachValidation();
    testOwnerUnlinksOnDestruction();
    testTwoProcesses();

    if (failures == 0) {
        std::puts("PASS all ShmemRingBuffer tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

