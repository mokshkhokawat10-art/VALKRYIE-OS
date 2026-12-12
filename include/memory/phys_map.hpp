#pragma once

// Physical-to-virtual translation. Who may use it (core code, not drivers):
// ARCHITECTURE.md §4 and §7. The two constants below are the only mode-specific
// C++ (ARCHITECTURE.md §12), selected by pointer width like the banner's label.

#include <stdint.h>

#include "memory/address.hpp"

namespace valk::mm {

// x86_64 (the kernel since ROADMAP X.2): the direct map. Since ROADMAP 3.2 the
// boot mapping (boot/entry32.asm) maps physical 0-4 GiB at 0xFFFF800000000000
// (DIRECT_MAP_BASE in boot/boot.inc), so that the framebuffer and other MMIO
// below 4 GiB are reachable; the kernel image's own alias at KERNEL_VIRT_BASE
// covers only 0-1 GiB. The identity part of the boot mapping belongs to the
// bootstrap and is not used here (ARCHITECTURE.md §3, §4).
// i686 (Day 1's paging-off kernel; now compiled only by `make check-i686`): a
// physical address is its own virtual address, and a 32-bit pointer reaches
// the first 4 GiB.
inline constexpr uintptr_t kPhysMapOffset =
    sizeof(void*) == 8 ? static_cast<uintptr_t>(0xFFFF'8000'0000'0000) : 0;
inline constexpr uint64_t kPhysMapLimit = uint64_t{1} << 32;  // first unmapped byte

// Translates the physical range [base, base + length). On success, stores the
// virtual address of `base` in `out` and returns true. Returns false, leaving
// `out` unchanged, if the range is empty, starts at physical address 0, or does
// not end at or below kPhysMapLimit. Address 0 is never translated: with an
// identity mapping its virtual address would be the null pointer, and nothing
// in the kernel needs it.
[[nodiscard]] constexpr bool phys_to_virt(PhysAddr base, uint64_t length, VirtAddr& out) {
    const uint64_t start = base.value();
    // Checked in this order so that kPhysMapLimit - start cannot underflow and
    // start + length is never computed (it could wrap past 2^64).
    if (length == 0 || start == 0 || start >= kPhysMapLimit || length > kPhysMapLimit - start) {
        return false;
    }
    out = VirtAddr{kPhysMapOffset + static_cast<uintptr_t>(start)};
    return true;
}

}  // namespace valk::mm
