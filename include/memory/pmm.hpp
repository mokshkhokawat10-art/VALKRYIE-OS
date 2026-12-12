#pragma once

// The physical memory manager (ROADMAP 4.1, ARCHITECTURE.md §4): hands out 4 KiB
// frames of RAM. Built once from the Multiboot2 memory map; a bitmap
// (memory/frame_bitmap.hpp), placed in free RAM itself, records which frames
// are in use.
//
// Managed: physical memory below the end of the highest available region,
// capped at the direct map's 4 GiB (memory/phys_map.hpp): every frame it hands
// out is reachable through phys_to_virt(). Free at start: the frames that lie
// wholly inside available regions, minus the reserved ranges: the first MiB
// (real-mode structures, BIOS data, VGA), the kernel image, the boot
// information, the modules, the framebuffer, the bitmap itself, and any part
// of an available region that another region also claims.
//
// Normal kernel code only, not interrupt handlers; each call runs under an
// arch::InterruptGuard, so a future preemptive scheduler cannot interleave two.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "memory/address.hpp"

namespace valk::boot {
class BootInfo;
}

namespace valk::pmm {

enum class InitStatus : uint8_t {
    kOk,
    kNoMemoryMap,       // the boot loader gave no memory map
    kNoUsableMemory,    // no available RAM below 4 GiB
    kNoRoomForBitmap,   // no free run of RAM large enough for the bitmap
};

[[nodiscard]] lib::StringView status_name(InitStatus status);

struct Stats {
    uint64_t m_frame_count = 0;      // frames managed (free or used)
    uint64_t m_free_frames = 0;
    uint64_t m_available_bytes = 0;  // RAM the memory map calls available, all of it
    uint64_t m_ignored_bytes = 0;    // available RAM above 4 GiB, not managed
    mm::PhysAddr m_bitmap;           // where the bitmap lies
    uint64_t m_bitmap_bytes = 0;
};

// Builds the allocator from `info`'s memory map. Once, before the VMM.
[[nodiscard]] InitStatus init(const boot::BootInfo& info);

[[nodiscard]] bool ready();

// One free frame, 4 KiB-aligned. False, `out` unchanged, when memory is
// exhausted: callers decide whether that is fatal.
[[nodiscard]] bool alloc_frame(mm::PhysAddr& out);

// `count` physically contiguous frames starting at a multiple of `alignment`
// bytes (a power of two, at least 4 KiB). False, `out` unchanged, if there is
// no such run.
[[nodiscard]] bool alloc_frames(size_t count, uint64_t alignment, mm::PhysAddr& out);

// Returns frames. Freeing a frame that is not allocated, misaligned or outside
// the managed range is a bug: it panics.
void free_frame(mm::PhysAddr frame);
void free_frames(mm::PhysAddr first, size_t count);

[[nodiscard]] Stats stats();

}  // namespace valk::pmm
