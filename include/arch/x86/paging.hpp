#pragma once

// x86_64 4-level paging: entry bits, table indices, the TLB, and the page-fault
// error code (Intel SDM Vol. 3, 4.5 and 4.7). The VMM (kernel/memory/vmm.cpp,
// ROADMAP 4.5) builds tables from these; nothing here allocates. Long-mode
// layout, like arch/x86/registers.hpp (ARCHITECTURE.md §12): `make check-i686`
// checks its syntax only.

#include <stddef.h>
#include <stdint.h>

namespace valk::arch {

inline constexpr uint64_t kPageSize = 4096;
inline constexpr uint64_t kLargePageSize = uint64_t{1} << 21;  // 2 MiB, a PD entry with PS
inline constexpr uint64_t kHugePageSize = uint64_t{1} << 30;   // 1 GiB, a PDPT entry with PS
inline constexpr size_t kPageTableEntries = 512;

// Bits of a paging-structure entry (PML4E, PDPTE, PDE, PTE).
inline constexpr uint64_t kPtePresent = uint64_t{1} << 0;
inline constexpr uint64_t kPteWritable = uint64_t{1} << 1;
inline constexpr uint64_t kPteUser = uint64_t{1} << 2;
inline constexpr uint64_t kPteWriteThrough = uint64_t{1} << 3;
inline constexpr uint64_t kPteCacheDisable = uint64_t{1} << 4;
inline constexpr uint64_t kPteAccessed = uint64_t{1} << 5;
inline constexpr uint64_t kPteDirty = uint64_t{1} << 6;
inline constexpr uint64_t kPteLargePage = uint64_t{1} << 7;  // PS: in a PDE or PDPTE, maps a page
inline constexpr uint64_t kPteGlobal = uint64_t{1} << 8;
// Bits 9-11 of an entry are ignored by the CPU and free for software.
inline constexpr uint64_t kPteSoftware0 = uint64_t{1} << 9;
inline constexpr uint64_t kPteNoExecute = uint64_t{1} << 63;  // needs EFER.NXE

// The physical address in an entry, or in CR3: bits 12-51.
inline constexpr uint64_t kPteAddressMask = 0x000F'FFFF'FFFF'F000;
// The highest physical address width the architecture defines.
inline constexpr uint64_t kMaxPhysicalAddress = uint64_t{1} << 52;

// Table indices of a virtual address, 9 bits per level.
[[nodiscard]] constexpr size_t pml4_index(uint64_t virt) { return (virt >> 39) & 0x1FF; }
[[nodiscard]] constexpr size_t pdpt_index(uint64_t virt) { return (virt >> 30) & 0x1FF; }
[[nodiscard]] constexpr size_t pd_index(uint64_t virt) { return (virt >> 21) & 0x1FF; }
[[nodiscard]] constexpr size_t pt_index(uint64_t virt) { return (virt >> 12) & 0x1FF; }

// With 48-bit virtual addresses, bits 63-47 must all equal bit 47. Any other
// address raises #GP (#SS for the stack) on use, never #PF.
[[nodiscard]] constexpr bool is_canonical(uint64_t virt) {
    const uint64_t top = virt >> 47;
    return top == 0 || top == 0x1'FFFF;
}

static_assert(is_canonical(0x0000'7FFF'FFFF'F000) && is_canonical(0xFFFF'8000'0000'0000));
static_assert(!is_canonical(0x0000'8000'0000'0000) && !is_canonical(0xFFFF'7FFF'FFFF'FFFF));
static_assert(pml4_index(0xFFFF'8000'0000'0000) == 256 && pml4_index(0xFFFF'FFFF'8000'0000) == 511);
static_assert(pdpt_index(0xFFFF'FFFF'8000'0000) == 510);

// Drops the TLB entry for the page that holds `virt`.
inline void invlpg(uintptr_t virt) {
    asm volatile("invlpg (%0)" : : "r"(virt) : "memory");
}

// The page-fault error code (pushed with #PF).
inline constexpr uint64_t kPageFaultPresent = uint64_t{1} << 0;  // 0: page not present
inline constexpr uint64_t kPageFaultWrite = uint64_t{1} << 1;    // 0: read
inline constexpr uint64_t kPageFaultUser = uint64_t{1} << 2;     // 0: supervisor mode
inline constexpr uint64_t kPageFaultReservedBit = uint64_t{1} << 3;
inline constexpr uint64_t kPageFaultInstructionFetch = uint64_t{1} << 4;
inline constexpr uint64_t kPageFaultProtectionKey = uint64_t{1} << 5;
inline constexpr uint64_t kPageFaultShadowStack = uint64_t{1} << 6;
inline constexpr uint64_t kPageFaultSgx = uint64_t{1} << 15;

}  // namespace valk::arch
