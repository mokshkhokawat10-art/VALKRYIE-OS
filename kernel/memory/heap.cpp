#include "memory/heap.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/panic.hpp"
#include "interrupts/irq.hpp"
#include "memory/address.hpp"
#include "memory/layout.hpp"
#include "memory/pmm.hpp"
#include "memory/vmm.hpp"

namespace valk::heap {

namespace {

constexpr uint64_t kUsedMagic = 0x5641'4C4B'5553'4544;  // "VALKUSED"
constexpr uint64_t kFreeMagic = 0x5641'4C4B'4652'4545;  // "VALKFREE"
constexpr uint64_t kPageSize = 4096;
constexpr uint64_t kInitialBytes = 64 * 1024;
constexpr uint64_t kMinGrowBytes = 64 * 1024;  // each growth maps at least this

// A piece of the heap: this header, then (after padding, for a larger
// alignment) the block. The last two fields are the tag of a block that
// starts right after the header.
struct Chunk {
    uint64_t m_size;   // the whole chunk, header included; a multiple of 16
    Chunk* m_next;     // free chunks: the next free chunk, by address
    Chunk* m_owner;    // tag: the chunk that holds the block (this one)
    uint64_t m_magic;  // tag: kUsedMagic or kFreeMagic
};

// The 16 bytes before every block kmalloc() returns.
struct Tag {
    Chunk* m_owner;
    uint64_t m_magic;
};

static_assert(sizeof(Chunk) == 32 && sizeof(Tag) == 16);
static_assert(offsetof(Chunk, m_owner) == sizeof(Chunk) - sizeof(Tag),
              "a block right after its header uses the header's tag fields");
static_assert(sizeof(Chunk) % kMinAlignment == 0, "blocks after a header stay aligned");

// The smallest chunk worth splitting off: a header and one minimal block.
constexpr uint64_t kMinChunk = sizeof(Chunk) + kMinAlignment;

constinit Chunk* free_list = nullptr;         // sorted by address
constinit uint64_t heap_end = mm::kHeapBase;  // the first byte not mapped yet
constinit Stats statistics;
constinit bool initialized = false;

[[nodiscard]] uint64_t address_of(const void* pointer) {
    return reinterpret_cast<uintptr_t>(pointer);
}

[[nodiscard]] Chunk* chunk_at(uint64_t address) {
    return reinterpret_cast<Chunk*>(address);
}

[[nodiscard]] uint64_t align_up(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

// Puts `chunk` on the free list at its address, merged with a free neighbour
// on either side.
void insert_free(Chunk* chunk) {
    chunk->m_owner = nullptr;
    chunk->m_magic = kFreeMagic;
    Chunk* prev = nullptr;
    Chunk* next = free_list;
    while (next != nullptr && address_of(next) < address_of(chunk)) {
        prev = next;
        next = next->m_next;
    }
    if (next != nullptr && address_of(chunk) + chunk->m_size == address_of(next)) {
        chunk->m_size += next->m_size;
        chunk->m_next = next->m_next;
        next->m_magic = 0;
    } else {
        chunk->m_next = next;
    }
    if (prev != nullptr && address_of(prev) + prev->m_size == address_of(chunk)) {
        prev->m_size += chunk->m_size;
        prev->m_next = chunk->m_next;
        chunk->m_magic = 0;
    } else if (prev != nullptr) {
        prev->m_next = chunk;
    } else {
        free_list = chunk;
    }
}

// First fit: takes the first free chunk of at least `bytes` off the list,
// splitting off the rest when it can hold another block.
[[nodiscard]] Chunk* take(uint64_t bytes) {
    Chunk* prev = nullptr;
    for (Chunk* chunk = free_list; chunk != nullptr; prev = chunk, chunk = chunk->m_next) {
        VALK_ASSERT(chunk->m_magic == kFreeMagic, "heap: free list corrupted");
        if (chunk->m_size < bytes) {
            continue;
        }
        Chunk* after = chunk->m_next;
        if (chunk->m_size - bytes >= kMinChunk) {
            Chunk* const rest = chunk_at(address_of(chunk) + bytes);
            rest->m_size = chunk->m_size - bytes;
            rest->m_next = chunk->m_next;
            rest->m_owner = nullptr;
            rest->m_magic = kFreeMagic;
            chunk->m_size = bytes;
            after = rest;
        }
        if (prev != nullptr) {
            prev->m_next = after;
        } else {
            free_list = after;
        }
        chunk->m_next = nullptr;
        return chunk;
    }
    return nullptr;
}

// Unmaps the heap pages [start, start + bytes) and frees their frames.
void release_pages(uint64_t start, uint64_t bytes) {
    for (uint64_t offset = 0; offset < bytes; offset += kPageSize) {
        mm::PhysAddr frame;
        if (vmm::unmap_page(mm::VirtAddr{start + offset}, frame) == vmm::Status::kOk) {
            pmm::free_frame(frame);
        }
    }
}

// Maps at least `bytes` more at the end of the heap and frees them into the
// list. False, nothing changed, when the heap's region or physical memory runs out.
[[nodiscard]] bool grow(uint64_t bytes) {
    const uint64_t limit = mm::kHeapBase + mm::kHeapMaxSize;
    const uint64_t needed = align_up(bytes, kPageSize);
    const uint64_t room = limit - heap_end;
    if (needed > room) {
        return false;
    }
    uint64_t amount = needed < kMinGrowBytes ? kMinGrowBytes : needed;
    amount = amount < room ? amount : room;

    for (uint64_t offset = 0; offset < amount; offset += kPageSize) {
        mm::PhysAddr frame;
        if (!pmm::alloc_frame(frame)) {
            release_pages(heap_end, offset);
            return false;
        }
        const vmm::Status status =
            vmm::map_page(mm::VirtAddr{heap_end + offset}, frame, vmm::kWritable);
        if (status != vmm::Status::kOk) {
            pmm::free_frame(frame);
            release_pages(heap_end, offset);
            return false;
        }
    }
    Chunk* const chunk = chunk_at(heap_end);
    chunk->m_size = amount;
    chunk->m_next = nullptr;
    heap_end += amount;
    statistics.m_mapped_bytes += amount;
    insert_free(chunk);  // merges with a free chunk that ended at the old end
    return true;
}

}  // namespace

void init() {
    VALK_ASSERT(!initialized, "heap: init() called twice");
    VALK_ASSERT(vmm::ready(), "heap: init() before vmm::init()");
    const bool grown = grow(kInitialBytes);
    VALK_ASSERT(grown, "heap: no memory for the first heap pages");
    initialized = true;
}

bool ready() {
    return initialized;
}

void* kmalloc(size_t size, size_t alignment) {
    VALK_ASSERT(initialized, "heap: kmalloc() before init()");
    VALK_ASSERT(!irq::in_interrupt(), "heap: kmalloc() in an interrupt handler");
    if (alignment < kMinAlignment) {
        alignment = kMinAlignment;
    }
    VALK_ASSERT((alignment & (alignment - 1)) == 0 && alignment <= kMaxAlignment,
                "heap: alignment not a power of two up to 4096");
    if (size == 0) {
        return nullptr;
    }
    const arch::InterruptGuard guard;
    if (size > mm::kHeapMaxSize) {
        ++statistics.m_failures;
        return nullptr;
    }
    // Header, block, and the padding the largest misalignment needs: chunks
    // are 16-byte aligned, so at most alignment - 16 bytes.
    const uint64_t padding = alignment - kMinAlignment;
    const uint64_t bytes = sizeof(Chunk) + align_up(size, kMinAlignment) + padding;
    Chunk* chunk = take(bytes);
    if (chunk == nullptr && grow(bytes)) {
        chunk = take(bytes);
    }
    if (chunk == nullptr) {
        ++statistics.m_failures;
        return nullptr;
    }
    chunk->m_owner = chunk;
    chunk->m_magic = kUsedMagic;
    const uint64_t block = align_up(address_of(chunk) + sizeof(Chunk), alignment);
    Tag* const tag = reinterpret_cast<Tag*>(block - sizeof(Tag));
    tag->m_owner = chunk;
    tag->m_magic = kUsedMagic;
    statistics.m_used_bytes += chunk->m_size;
    ++statistics.m_allocations;
    return reinterpret_cast<void*>(block);
}

void kfree(void* block) {
    if (block == nullptr) {
        return;
    }
    VALK_ASSERT(!irq::in_interrupt(), "heap: kfree() in an interrupt handler");
    const arch::InterruptGuard guard;
    const uint64_t address = address_of(block);
    VALK_ASSERT(address >= mm::kHeapBase + sizeof(Chunk) && address < heap_end &&
                    (address & (kMinAlignment - 1)) == 0,
                "heap: kfree() of a pointer that kmalloc() did not return");
    Tag* const tag = reinterpret_cast<Tag*>(address - sizeof(Tag));
    VALK_ASSERT(tag->m_magic == kUsedMagic, "heap: kfree() of a block not in use (double free?)");
    Chunk* const chunk = tag->m_owner;
    const uint64_t start = address_of(chunk);
    VALK_ASSERT(start >= mm::kHeapBase && start < address && chunk->m_magic == kUsedMagic &&
                    chunk->m_owner == chunk && address < start + chunk->m_size,
                "heap: block header corrupted");
    tag->m_magic = 0;  // a second kfree() of this pointer fails the check above
    statistics.m_used_bytes -= chunk->m_size;
    --statistics.m_allocations;
    insert_free(chunk);
}

Stats stats() {
    const arch::InterruptGuard guard;
    return statistics;
}

}  // namespace valk::heap

// The global allocation functions (ROADMAP 4.6). Without exceptions, operator
// new cannot report failure, and the compiler assumes its result is not null:
// running out of memory there panics. Code that can cope uses kmalloc().
void* operator new(size_t size) {
    void* const block = valk::heap::kmalloc(size == 0 ? 1 : size);
    if (block == nullptr) {
        valk::core::panic("heap: out of memory in operator new");
    }
    return block;
}

void* operator new[](size_t size) {
    return operator new(size);
}

void operator delete(void* block) noexcept {
    valk::heap::kfree(block);
}

void operator delete[](void* block) noexcept {
    valk::heap::kfree(block);
}

void operator delete(void* block, size_t /*size*/) noexcept {
    valk::heap::kfree(block);
}

void operator delete[](void* block, size_t /*size*/) noexcept {
    valk::heap::kfree(block);
}
