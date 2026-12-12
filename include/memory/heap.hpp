#pragma once

// The kernel heap (ROADMAP 4.6, ARCHITECTURE.md §4): kmalloc() and kfree(), and
// behind them the global operator new and delete. A first-fit allocator over
// one virtual region at 0xFFFFC00000000000 (memory/layout.hpp) that grows on
// demand: each growth maps fresh PMM frames with the VMM, up to kHeapMaxSize.
//
// Free chunks sit on one list sorted by address; kfree() merges a chunk with
// its free neighbours. Every block carries a tag just before the pointer
// returned, so kfree() finds its chunk at any alignment and a double free or a
// foreign pointer is caught (it panics).
//
// Never from an interrupt handler (CLAUDE.md): that is asserted. Each call
// runs under an arch::InterruptGuard.

#include <stddef.h>
#include <stdint.h>

#include "lib/new.hpp"

namespace valk::heap {

// Every block is aligned to at least this.
inline constexpr size_t kMinAlignment = 16;
// The largest alignment kmalloc() takes: one page.
inline constexpr size_t kMaxAlignment = 4096;

struct Stats {
    uint64_t m_mapped_bytes = 0;  // heap pages mapped so far
    uint64_t m_used_bytes = 0;    // in allocated chunks, headers and padding included
    uint64_t m_allocations = 0;   // blocks currently allocated
    uint64_t m_failures = 0;      // kmalloc() calls that returned nullptr
};

// Maps the first pages. Once, after vmm::init().
void init();

[[nodiscard]] bool ready();

// `size` bytes aligned to `alignment` (a power of two up to kMaxAlignment;
// smaller values mean kMinAlignment). nullptr for size 0, a size beyond the
// heap's maximum, or when physical memory or the heap's region runs out.
// An alignment that is not a power of two or too large is a bug: it panics.
[[nodiscard]] void* kmalloc(size_t size, size_t alignment = kMinAlignment);

// Frees a block from kmalloc(). nullptr is ignored. A pointer kmalloc() did not
// return, or one freed already, panics.
void kfree(void* block);

[[nodiscard]] Stats stats();

// A T constructed from `args` in a kmalloc() block, or nullptr when the heap is
// exhausted: unlike `new`, which panics then. Free it with destroy().
template <typename T, typename... Args>
[[nodiscard]] T* create(Args&&... args) {
    constexpr size_t alignment = alignof(T) < kMinAlignment ? kMinAlignment : alignof(T);
    void* const block = kmalloc(sizeof(T), alignment);
    return block == nullptr ? nullptr : new (block) T(static_cast<Args&&>(args)...);
}

// Destroys and frees an object from create(). nullptr is ignored.
template <typename T>
void destroy(T* object) {
    if (object != nullptr) {
        object->~T();
        kfree(object);
    }
}

}  // namespace valk::heap
