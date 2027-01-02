/* SPDX-License-Identifier: MIT */
/* Run with run-restore.sh against the Adreno740 host fixture. */
#include "NativeAdrenoRing.h"
#include <cassert>
#include <cstdio>

namespace {
constexpr unsigned count = 2048;
uint32_t ring[count], fence[1024], rptr, wptr;
bool followShadow, followRegister, failPublish;
unsigned writes, reads;
int write(void *, uint32_t reg, uint32_t value)
{
    if (reg == 0x0807) {
        ++writes;
        wptr = value;
        if (followShadow) fence[0] = value;
        if (followRegister) rptr = value;
    }
    return 0;
}
int read(void *, uint32_t reg, uint32_t *value)
{
    assert(reg == 0x0806);
    ++reads;
    *value = rptr;
    return 0;
}
int barrier(void *) { return 0; }
int publish(void *, const volatile uint32_t *, size_t) { return failPublish; }
int acquire(void *, volatile uint32_t *, size_t) { return 0; }
uint64_t frozen(void *) { return 42; }
}

int main()
{
    NativeAdrenoRingIo io{nullptr, write, read, barrier, nullptr, nullptr};
    NativeAdrenoRingCache cache{nullptr, publish, acquire};
    NativeAdrenoRing r;
    assert(r.attach(&io, &cache, ring, sizeof ring, 0x100000, fence, sizeof fence, 0x108000) == kIOReturnSuccess);
    assert(r.restorePreemptState(nullptr, nullptr, 3) == kIOReturnNotReady);
    assert(r.setPreempt(0x120000000ULL, 0x300000, 0x108008) == kIOReturnSuccess);
    r.setCurrent(false);
    assert(r.restorePreemptState(nullptr, nullptr, 3) == kIOReturnNotReady);
    r.setCurrent(true);
    const unsigned initial = reads;
    assert(r.restorePreemptState(frozen, nullptr, 3) == kIOReturnTimeout);
    assert(reads == initial + 4 && wptr == 32 && !r.poisoned());
    auto opcode = [](uint32_t h) { assert((h >> 28) == 7); return (h >> 16) & 127; };
    assert(opcode(ring[0]) == 0x17 && ring[1] == 3);
    assert(opcode(ring[2]) == 0x65 && ring[3] == 0x101);
    assert(opcode(ring[4]) == 0x17 && ring[5] == 0x80000001);
    assert(opcode(ring[6]) == 0x56 && ring[10] == 1 && ring[11] == 0x20000000 && ring[12] == 1);
    assert(opcode(ring[19]) == 0x55 && ring[20] == 0x108040 && ring[22] == (11 | (3 << 20)));
    assert(opcode(ring[23]) == 0x17 && ring[24] == 3);
    assert(opcode(ring[25]) == 0x65 && ring[26] == 0x100);
    assert(opcode(ring[27]) == 0x6b && ring[30] == 1);
    assert(r.outstanding() == 0);

    fence[0] = wptr;
    followRegister = true;
    assert(r.restorePreemptState(nullptr, nullptr, 0) == kIOReturnSuccess && r.readPointer() == 64);
    followRegister = false;
    fence[0] = wptr;
    followShadow = true;
    const uint32_t pad[count - 64 - 8] = {};
    assert(r.submitUnfenced(pad, sizeof pad / sizeof *pad) == kIOReturnSuccess && wptr == count - 8);
    const unsigned before = reads;
    assert(r.restorePreemptState(nullptr, nullptr, 0) == kIOReturnSuccess && wptr == 24);
    assert(reads == before && opcode(ring[count - 2]) == 0x56 && opcode(ring[19]) == 0x6b);

    fence[0] = wptr + 16;
    const unsigned oldWrites = writes;
    assert(r.restorePreemptState(nullptr, nullptr, 3) == kIOReturnNoResources);
    assert(!r.poisoned() && writes == oldWrites);
    fence[0] = wptr;
    failPublish = true;
    assert(r.restorePreemptState(nullptr, nullptr, 3) == kIOReturnIOError);
    assert(r.poisoned() && writes == oldWrites);
    std::puts("PASS A840 restore, PM4 sequence, timeout, register and shadow completion, wrap, space and publication errors");
}
