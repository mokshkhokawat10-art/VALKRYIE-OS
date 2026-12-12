#include "memory/pmm.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "boot/boot_info.hpp"
#include "core/assert.hpp"
#include "lib/span.hpp"
#include "memory/frame_bitmap.hpp"
#include "memory/kernel_image.hpp"
#include "memory/phys_map.hpp"

namespace valk::pmm {

namespace {

using mm::FrameBitmap;
using mm::kFrameShift;
using mm::kFrameSize;
using mm::PhysAddr;

constexpr uint64_t kLowMemoryEnd = 0x10'0000;  // 1 MiB

// A physical range [m_start, m_end).
struct Range {
    uint64_t m_start = 0;
    uint64_t m_end = 0;
};

// The first MiB with the kernel image, the boot information, the framebuffer,
// the bitmap, and the modules.
constexpr size_t kMaxReserved = 4 + boot::kMaxModules;

constinit FrameBitmap bitmap;
constinit Stats statistics;
constinit bool initialized = false;
constinit Range reserved[kMaxReserved] = {};
constinit size_t reserved_count = 0;

[[nodiscard]] uint64_t align_up(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

[[nodiscard]] uint64_t align_down(uint64_t value, uint64_t alignment) {
    return value & ~(alignment - 1);
}

[[nodiscard]] uint64_t min_of(uint64_t a, uint64_t b) {
    return a < b ? a : b;
}

[[nodiscard]] uint64_t max_of(uint64_t a, uint64_t b) {
    return a > b ? a : b;
}

// A region's end, saturated instead of wrapping past 2^64.
[[nodiscard]] uint64_t region_end(const boot::MemoryRegion& region) {
    const uint64_t base = region.m_base.value();
    return region.m_length > UINT64_MAX - base ? UINT64_MAX : base + region.m_length;
}

void add_reserved(uint64_t start, uint64_t end) {
    VALK_ASSERT(reserved_count < kMaxReserved, "pmm: too many reserved ranges");
    if (end > start) {
        reserved[reserved_count++] = Range{start, end};
    }
}

[[nodiscard]] bool overlaps(uint64_t a_start, uint64_t a_end, uint64_t b_start, uint64_t b_end) {
    return a_start < b_end && b_start < a_end;
}

// Whether [start, end) collides with a reserved range or with a region that
// is not available. If it does, `next` is the end of what it collides with.
[[nodiscard]] bool collides(const boot::MemoryMap& map, uint64_t start, uint64_t end,
                            uint64_t& next) {
    for (size_t i = 0; i < reserved_count; ++i) {
        if (overlaps(start, end, reserved[i].m_start, reserved[i].m_end)) {
            next = reserved[i].m_end;
            return true;
        }
    }
    for (const boot::MemoryRegion region : map) {
        if (!region.available() &&
            overlaps(start, end, region.m_base.value(), region_end(region))) {
            next = region_end(region);
            return true;
        }
    }
    return false;
}

// The lowest page-aligned place for `bytes` in available RAM above 1 MiB and
// below `limit` that collides with nothing. The bitmap must sit in memory that
// the allocator itself will never hand out.
[[nodiscard]] bool place_bitmap(const boot::MemoryMap& map, uint64_t bytes, uint64_t limit,
                                uint64_t& out) {
    for (const boot::MemoryRegion region : map) {
        if (!region.available()) {
            continue;
        }
        const uint64_t end = align_down(min_of(region_end(region), limit), kFrameSize);
        uint64_t start = align_up(max_of(region.m_base.value(), kLowMemoryEnd), kFrameSize);
        while (start < end && bytes <= end - start) {
            uint64_t next = 0;
            if (!collides(map, start, start + bytes, next)) {
                out = start;
                return true;
            }
            if (next >= end) {
                break;
            }
            start = align_up(next, kFrameSize);
        }
    }
    return false;
}

// Marks the frames of [start, end), clipped to the managed range: every frame
// the range touches when `used`, only the frames wholly inside it when free.
void mark(uint64_t start, uint64_t end, bool used) {
    const uint64_t limit = bitmap.frame_count() << kFrameShift;
    end = min_of(end, limit);
    if (start >= end) {
        return;
    }
    if (used) {
        const uint64_t first = align_down(start, kFrameSize);
        const uint64_t last = align_up(end, kFrameSize);
        static_cast<void>(bitmap.mark_used(first >> kFrameShift, (last - first) >> kFrameShift));
    } else {
        const uint64_t first = align_up(start, kFrameSize);
        const uint64_t last = align_down(end, kFrameSize);
        if (last > first) {
            static_cast<void>(
                bitmap.mark_free(first >> kFrameShift, (last - first) >> kFrameShift));
        }
    }
}

}  // namespace

lib::StringView status_name(InitStatus status) {
    switch (status) {
    case InitStatus::kOk:
        return "ok";
    case InitStatus::kNoMemoryMap:
        return "no memory map from the boot loader";
    case InitStatus::kNoUsableMemory:
        return "no available RAM below 4 GiB";
    case InitStatus::kNoRoomForBitmap:
        return "no free RAM for the frame bitmap";
    }
    return "unknown status";
}

InitStatus init(const boot::BootInfo& info) {
    VALK_ASSERT(!initialized, "pmm: init() called twice");
    if (!info.has_memory_map() || info.memory_map().empty()) {
        return InitStatus::kNoMemoryMap;
    }
    const boot::MemoryMap& map = info.memory_map();

    // The extent: the end of the highest available region, capped at the
    // direct map, so that every frame has a virtual address.
    uint64_t available_bytes = 0;
    uint64_t ignored_bytes = 0;
    uint64_t top = 0;
    for (const boot::MemoryRegion region : map) {
        if (!region.available()) {
            continue;
        }
        const uint64_t base = region.m_base.value();
        const uint64_t end = region_end(region);
        available_bytes += region.m_length;
        if (end > mm::kPhysMapLimit) {
            ignored_bytes += end - max_of(base, mm::kPhysMapLimit);
        }
        top = max_of(top, min_of(end, mm::kPhysMapLimit));
    }
    const uint64_t frame_count = top >> kFrameShift;
    if (frame_count == 0) {
        return InitStatus::kNoUsableMemory;
    }

    // What must never be handed out. The kernel image starts at 1 MiB, so one
    // range covers the first MiB and the image.
    reserved_count = 0;
    add_reserved(0, max_of(kLowMemoryEnd, mm::kernel_phys_end().value()));
    const uint64_t info_start = info.phys_address().value();
    add_reserved(info_start, info_start + info.size());
    for (const boot::Module& module : info.modules()) {
        add_reserved(module.m_start.value(), module.m_end.value());
    }
    if (info.has_framebuffer()) {
        const boot::FramebufferInfo& fb = info.framebuffer();
        const uint64_t fb_start = fb.m_address.value();
        add_reserved(fb_start, fb_start + uint64_t{fb.m_pitch} * fb.m_height);
    }

    // The bitmap, in free RAM.
    const uint64_t words = FrameBitmap::words_for(frame_count);
    const uint64_t bitmap_bytes = align_up(words * sizeof(uint64_t), kFrameSize);
    uint64_t bitmap_phys = 0;
    if (!place_bitmap(map, bitmap_bytes, frame_count << kFrameShift, bitmap_phys)) {
        return InitStatus::kNoRoomForBitmap;
    }
    add_reserved(bitmap_phys, bitmap_phys + bitmap_bytes);
    mm::VirtAddr bitmap_virt;
    const bool mapped = mm::phys_to_virt(PhysAddr{bitmap_phys}, bitmap_bytes, bitmap_virt);
    VALK_ASSERT(mapped, "pmm: the bitmap is outside the direct map");
    bitmap.reset(lib::Span<uint64_t>{bitmap_virt.as_ptr<uint64_t>(), static_cast<size_t>(words)},
                 frame_count);

    // Every frame starts used. Free the whole frames of available regions,
    // then take back every frame that another region or a reserved range touches.
    for (const boot::MemoryRegion region : map) {
        if (region.available()) {
            mark(region.m_base.value(), region_end(region), false);
        }
    }
    for (const boot::MemoryRegion region : map) {
        if (!region.available()) {
            mark(region.m_base.value(), region_end(region), true);
        }
    }
    for (size_t i = 0; i < reserved_count; ++i) {
        mark(reserved[i].m_start, reserved[i].m_end, true);
    }

    statistics.m_frame_count = frame_count;
    statistics.m_available_bytes = available_bytes;
    statistics.m_ignored_bytes = ignored_bytes;
    statistics.m_bitmap = PhysAddr{bitmap_phys};
    statistics.m_bitmap_bytes = bitmap_bytes;
    initialized = true;
    return InitStatus::kOk;
}

bool ready() {
    return initialized;
}

bool alloc_frame(PhysAddr& out) {
    VALK_ASSERT(initialized, "pmm: used before init()");
    const arch::InterruptGuard guard;
    uint64_t frame = 0;
    if (!bitmap.allocate(frame)) {
        return false;
    }
    out = PhysAddr{frame << kFrameShift};
    return true;
}

bool alloc_frames(size_t count, uint64_t alignment, PhysAddr& out) {
    VALK_ASSERT(initialized, "pmm: used before init()");
    VALK_ASSERT(alignment >= kFrameSize && (alignment & (alignment - 1)) == 0,
                "pmm: alignment is not a power of two of at least 4 KiB");
    const arch::InterruptGuard guard;
    uint64_t first = 0;
    if (!bitmap.allocate_contiguous(count, alignment >> kFrameShift, first)) {
        return false;
    }
    out = PhysAddr{first << kFrameShift};
    return true;
}

void free_frame(PhysAddr frame) {
    VALK_ASSERT(initialized, "pmm: used before init()");
    VALK_ASSERT((frame.value() & (kFrameSize - 1)) == 0, "pmm: freeing a misaligned frame");
    const arch::InterruptGuard guard;
    const FrameBitmap::FreeStatus status = bitmap.release(frame.value() >> kFrameShift);
    VALK_ASSERT(status != FrameBitmap::FreeStatus::kNotAllocated,
                "pmm: freeing a frame that is not allocated (double free)");
    VALK_ASSERT(status == FrameBitmap::FreeStatus::kOk,
                "pmm: freeing a frame outside the managed range");
}

void free_frames(PhysAddr first, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        free_frame(first + (uint64_t{i} << kFrameShift));
    }
}

Stats stats() {
    const arch::InterruptGuard guard;
    Stats result = statistics;
    result.m_free_frames = bitmap.free_count();
    return result;
}

}  // namespace valk::pmm
