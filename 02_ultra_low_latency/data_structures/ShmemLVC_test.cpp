// Tests for ShmemLVC.hpp: single-process semantics, validation, and a two-process (fork) run.
// Build: clang++ -std=c++2a -Wall -Wextra -Wpedantic -O2 -pthread ShmemLVC_test.cpp -o shmem_lvc_test

#include "ShmemLVC.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <type_traits>
#include <unistd.h>

using muse2::util::ShmemLVC;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

struct Quote {
    std::uint64_t seq;
    std::uint64_t check;  // always ~seq
};

// Every field equals seq, so a torn copy is detectable.
struct Wide {
    std::uint64_t seq;
    std::uint64_t fill[30];
};

static_assert(std::is_trivially_copyable<Quote>::value, "Quote must be trivially copyable");
static_assert(std::is_trivially_copyable<Wide>::value, "Wide must be trivially copyable");

std::string uniqueName(const char* tag) {
    return "/shmem_lvc_" + std::string(tag) + "_" + std::to_string(static_cast<long>(getpid()));
}

void testSingleProcess() {
    const std::string name = uniqueName("single");
    auto writer = ShmemLVC::create(name, sizeof(Quote), 3);
    check(writer->isWritable(), "creator is writable");
    check(writer->keyCount() == 3, "key count");
    check(writer->elementSize() == sizeof(Quote), "element size");

    auto reader = ShmemLVC::attach(name, sizeof(Quote));
    check(!reader->isWritable(), "attached handle is read-only");

    Quote out{};
    check(!reader->hasValue(0), "unwritten key has no value");
    check(!reader->read(0, &out), "read of unwritten key returns false");

    Quote q1{1, ~std::uint64_t{1}};
    check(writer->write(0, &q1), "write succeeds");
    check(reader->hasValue(0), "reader sees written key");
    check(reader->read(0, &out) && out.seq == 1 && out.check == ~std::uint64_t{1}, "reader reads first value");

    Quote q2{2, ~std::uint64_t{2}};
    writer->write(0, &q2);
    check(reader->read(0, &out) && out.seq == 2, "latest value wins");

    Quote q3{30, ~std::uint64_t{30}};
    writer->write(2, &q3);
    check(reader->read(2, &out) && out.seq == 30, "key 2 value");
    check(reader->read(0, &out) && out.seq == 2, "key 0 unaffected by key 2");
    check(!reader->read(1, &out), "key 1 still empty");

    // Out-of-range and read-only misuse are rejected without crashing.
    check(!writer->write(3, &q1), "write out of range rejected");
    check(!reader->read(3, &out), "read out of range rejected");
    check(!reader->write(0, &q1), "read-only handle cannot write");
}

void testWideRecord() {
    const std::string name = uniqueName("wide");
    auto writer = ShmemLVC::create(name, sizeof(Wide), 2);
    auto reader = ShmemLVC::attach(name, sizeof(Wide));

    Wide w{};
    w.seq = 7;
    for (auto& f : w.fill) f = 7;
    writer->write(1, &w);

    Wide out{};
    check(reader->read(1, &out), "wide read succeeds");
    bool allEqual = out.seq == 7;
    for (auto f : out.fill) allEqual = allEqual && f == 7;
    check(allEqual, "wide record copied intact");
}

void testValidation() {
    const std::string name = uniqueName("validate");
    auto writer = ShmemLVC::create(name, sizeof(Quote), 2);

    bool threw = false;
    try {
        auto bad = ShmemLVC::attach(name, sizeof(Quote) + 8);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "attach with wrong element size throws");

    threw = false;
    try {
        auto missing = ShmemLVC::attach(uniqueName("missing"), sizeof(Quote));
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "attach to missing segment throws");

    threw = false;
    try {
        auto noSlash = ShmemLVC::create("no_leading_slash", sizeof(Quote), 2);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "name without leading '/' rejected");

    threw = false;
    try {
        auto zero = ShmemLVC::create(uniqueName("zero"), sizeof(Quote), 0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "zero key count rejected");
}

void testOwnerUnlinksOnDestruction() {
    const std::string name = uniqueName("unlink");
    {
        auto writer = ShmemLVC::create(name, sizeof(Quote), 2);
    }
    bool threw = false;
    try {
        auto gone = ShmemLVC::attach(name, sizeof(Quote));
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "segment removed when writer is destroyed");
}

// Two real processes: the parent writes; a forked child reads concurrently.
// The child checks for torn copies and non-decreasing sequence numbers, and must
// eventually see the final value.
void testTwoProcesses() {
    constexpr std::uint64_t kWrites = 300'000;
    const std::string name = uniqueName("fork");

    auto writer = ShmemLVC::create(name, sizeof(Wide), 2);

    const pid_t pid = fork();
    if (pid < 0) {
        check(false, "fork");
        return;
    }

    if (pid == 0) {
        // Child: reader. _exit avoids running the parent's destructors.
        int code = 0;
        try {
            auto reader = ShmemLVC::attach(name, sizeof(Wide));
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            std::uint64_t last = 0;
            Wide out{};
            while (last < kWrites) {
                if (std::chrono::steady_clock::now() > deadline) {
                    code = 4;  // never reached the final value
                    break;
                }
                if (!reader->read(0, &out)) {
                    continue;
                }
                bool ok = true;
                for (auto f : out.fill) ok = ok && f == out.seq;
                if (!ok) {
                    code = 2;  // torn read
                    break;
                }
                if (out.seq < last) {
                    code = 3;  // went backwards
                    break;
                }
                last = out.seq;
            }
        } catch (...) {
            code = 5;
        }
        _exit(code);
    }

    // Parent: writer.
    Wide w{};
    for (std::uint64_t i = 1; i <= kWrites; ++i) {
        w.seq = i;
        for (auto& f : w.fill) f = i;
        writer->write(0, &w);
    }

    int status = 0;
    waitpid(pid, &status, 0);
    const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    check(code == 0, "child read consistent, monotonic values and reached the final write");
}

}  // namespace

int main() {
    testSingleProcess();
    testWideRecord();
    testValidation();
    testOwnerUnlinksOnDestruction();
    testTwoProcesses();

    if (failures == 0) {
        std::puts("PASS all ShmemLVC tests");
        return 0;
    }
    std::printf("%d check(s) failed\n", failures);
    return 1;
}

