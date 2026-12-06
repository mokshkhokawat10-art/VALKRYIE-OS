#pragma once

// Physical-to-virtual translation. Who may use it (core code, not drivers):
// ARCHITECTURE.md §4 and §7. The two constants below are the only mode-specific
// C++ (ARCHITECTURE.md §12): the x86_64 migration (ROADMAP X.2) sets the offset
// to 0xFFFFFFFF80000000 and the limit to 1 GiB.

#include <stdint.h>

#include "memory/address.hpp"

namespace valk::mm {

// Day 1: paging is off, so a physical address is its own virtual address, and
// a 32-bit pointer reaches the first 4 GiB.
inline constexpr uintptr_t kPhysMapOffset = 0;
inline constexpr uint64_t kPhysMapLimit = uint64_t{1} << 32;  // first unmapped byte

// Translates the physical range [base, base + length). On success, stores the
// virtual address of `base` in `out` and returns true. Returns false, leaving
// `out` unchanged, if the range is empty, starts at physical address 0, or does
// not end at or below kPhysMapLimit. Address 0 is never translated: with the
// Day 1 identity mapping its virtual address would be the null pointer, and
// nothing in the kernel needs it.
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
