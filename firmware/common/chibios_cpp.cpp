/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 *
 * This file is part of PortaPack.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */

#include "chibios_cpp.hpp"

#include <cstdint>
#include <cstring>

#include <ch.h>

#if defined(LPC43XX_M0)
// The heap's own address is private to the kernel; a block's header has it.
static MemoryHeap* default_heap() {
    void* const probe = chHeapAlloc(0x0, 1);
    if (probe == nullptr) return nullptr;
    MemoryHeap* const heap = (static_cast<union heap_header*>(probe) - 1)->h.u.heap;
    chHeapFree(probe);
    return heap;
}

// The heap takes from the "core" (the top of the RAM, never handed out yet) only when no
// freed block is large enough, and what it took never goes back. So after a large menu
// has been open and closed, the free memory is freed blocks below and the rest of the
// core above, side by side but not one piece: with 7 kB freed next to 14 kB of core, a
// request for 14.5 kB fails with 30 kB free.
//
// This hands all that is left of the core to the heap as one block and frees it, which
// joins it to a freed block that ends where it starts. From then on the core is empty
// and everything is the heap's: chCoreStatus() reads zero, so free memory is
// chibios::heap_size() - chibios::heap_used().
static bool heap_take_core() {
    MemoryHeap* const heap = default_heap();
    if (heap == nullptr) return false;

    const size_t bytes = chCoreStatus() & ~static_cast<size_t>(MEM_ALIGN_SIZE - 1);
    if (bytes < sizeof(union heap_header) + 64) return false;
    auto* const block = static_cast<union heap_header*>(chCoreAlloc(bytes));
    if (block == nullptr) return false; /* another thread was quicker */
    block->h.u.heap = heap;
    block->h.size = bytes - sizeof(union heap_header);
    chHeapFree(block + 1);
    return true;
}
#endif

static void* alloc_or_stop(size_t size) {
    void* p = chHeapAlloc(0x0, size);
#if defined(LPC43XX_M0)
    if (p == nullptr && heap_take_core())
        p = chHeapAlloc(0x0, size);
#endif
    if (p == nullptr)
        chDbgPanic("Out of Memory");
    return p;
}

void* operator new(size_t size) {
    return alloc_or_stop(size);
}

void* operator new[](size_t size) {
    return alloc_or_stop(size);
}

void operator delete(void* p) noexcept {
    chHeapFree(p);
}

void operator delete[](void* p) noexcept {
    chHeapFree(p);
}

void operator delete(void* ptr, std::size_t) noexcept {
    ::operator delete(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
    ::operator delete(ptr);
}

#if defined(LPC43XX_M0)
struct _reent;

// Route newlib's C heap (malloc/calloc/realloc/free/strtod/...) onto the
// ChibiOS heap so libc never calls _sbrk at `end == __heap_base__` and
// collides with ChibiOS allocations.
extern "C" {

__attribute__((used)) void* _malloc_r(struct _reent*, size_t size) {
    return alloc_or_stop(size);
}

__attribute__((used)) void _free_r(struct _reent*, void* ptr) {
    if (ptr != nullptr) {
        chHeapFree(ptr);
    }
}

__attribute__((used)) void* _realloc_r(struct _reent*, void* ptr, size_t size) {
    if (ptr == nullptr) {
        return alloc_or_stop(size);
    }
    if (size == 0) {
        chHeapFree(ptr);
        return nullptr;
    }
    const size_t old_size = (static_cast<const union heap_header*>(ptr) - 1)->h.size;
    void* const next = alloc_or_stop(size);
    memcpy(next, ptr, old_size < size ? old_size : size);
    chHeapFree(ptr);
    return next;
}

} /* extern "C" */
#endif

#if defined(LPC43XX_M4)
// Newlib's public log10f/logf/powf wrap the IEEE-754 single-precision routines
// in software-double errno/matherr checks, pulling __aeabi_d* and _impure_data
// into M4 images even under -fno-math-errno. Override them here (linked before
// -lm) so M4 callers automatically use the lean routines; --gc-sections drops
// any wrapper an image does not call.
extern "C" {

float __ieee754_log10f(float x);
float __ieee754_logf(float x);
float __ieee754_powf(float x, float y);

float log10f(float x) {
    return __ieee754_log10f(x);
}

float logf(float x) {
    return __ieee754_logf(x);
}

float powf(float x, float y) {
    return __ieee754_powf(x, y);
}

} /* extern "C" */
#endif

extern uint8_t __heap_base__[];
extern uint8_t __heap_end__[];

namespace chibios {

size_t heap_size() {
    return __heap_end__ - __heap_base__;
}

size_t heap_used() {
    const auto core_free = chCoreStatus();
    size_t heap_free = 0;
    chHeapStatus(NULL, &heap_free);
    return heap_size() - (core_free + heap_free);
}

#if defined(LPC43XX_M0)
size_t heap_largest() {
    heap_take_core();
    MemoryHeap* const heap = default_heap();
    if (heap == nullptr) return 0;

    size_t largest = 0;
    chMtxLock(&heap->h_mtx);
    for (auto* block = heap->h_free.h.u.next; block != nullptr; block = block->h.u.next) {
        if (block->h.size > largest) largest = block->h.size;
    }
    chMtxUnlock();
    return largest;
}
#endif

} /* namespace chibios */
