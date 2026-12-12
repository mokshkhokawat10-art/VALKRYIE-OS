#pragma once

// Where the kernel image lies, from the symbols that linker/kernel.ld and
// boot/entry64.asm define (ARCHITECTURE.md §4). The PMM reserves the image, the
// VMM maps each part with its own permissions, and the exception reports use
// the stack's guard page to recognise a kernel stack overflow.

#include <stdint.h>

#include "memory/address.hpp"

namespace valk::mm {

// A range of virtual addresses, [m_start, m_end).
struct VirtRange {
    VirtAddr m_start;
    VirtAddr m_end;

    [[nodiscard]] constexpr bool contains(uint64_t address) const {
        return address >= m_start.value() && address < m_end.value();
    }
    [[nodiscard]] constexpr uint64_t size() const { return m_end.value() - m_start.value(); }
};

// The higher-half sections, each starting on a page boundary: code (R-X),
// read-only data (R--), and .data with .bss (RW-).
[[nodiscard]] VirtRange kernel_text();
[[nodiscard]] VirtRange kernel_rodata();
[[nodiscard]] VirtRange kernel_data();

// The physical address of an address inside the higher-half image.
[[nodiscard]] PhysAddr kernel_virt_to_phys(VirtAddr address);

// The first physical byte past the loaded image (page-aligned). The image
// starts at 1 MiB; everything below its end is reserved for the kernel.
[[nodiscard]] PhysAddr kernel_phys_end();

// kmain's stack (16 KiB, boot/entry64.asm), and the page below it, which the
// VMM leaves unmapped (ROADMAP 4.4): an overflow faults instead of silently
// overwriting .bss.
[[nodiscard]] VirtRange kernel_stack();
[[nodiscard]] VirtRange kernel_stack_guard();

}  // namespace valk::mm
