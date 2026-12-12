#pragma once

// The virtual memory manager (ROADMAP 4.5, ARCHITECTURE.md §4): the kernel's
// own 4-level page tables, built from PMM frames, in place of the boot
// mapping. After init():
//   - the kernel image is mapped with 4 KiB pages by section: .text R-X,
//     .rodata R--, .data and .bss RW- (no-execute where the CPU has NX), and
//     the page below kmain's stack left unmapped as a guard (ROADMAP 4.4);
//   - the direct map keeps physical 0-4 GiB at 0xFFFF800000000000 (2 MiB
//     pages, RW-), so phys_to_virt() works unchanged;
//   - the identity map is gone: a null pointer, or any low address, faults;
//   - CR0.WP is set, so ring 0 honours read-only pages too.
//
// Page tables are reached through the direct map. The functions below edit the
// kernel half, which every address space shares (ROADMAP 8.2): init() gives
// each kernel region of memory/layout.hpp its PML4 entries and then seals the
// kernel half, so that a mapping made here later appears in every address
// space. The user half of a process goes through its vmm::AddressSpace
// (memory/address_space.hpp). Normal kernel code only; each call runs under an
// arch::InterruptGuard.

#include <stdint.h>

#include "lib/string_view.hpp"
#include "memory/address.hpp"

namespace valk::vmm {

// Page permissions, combined with |. A page is always readable.
inline constexpr uint32_t kWritable = 1u << 0;
inline constexpr uint32_t kExecutable = 1u << 1;  // without NX support, every page is
inline constexpr uint32_t kUser = 1u << 2;        // ring 3 may use it: user half only
inline constexpr uint32_t kUncached = 1u << 3;    // MMIO: cache disabled

enum class Status : uint8_t {
    kOk,
    kNotAligned,     // an address not on a 4 KiB boundary
    kNotCanonical,   // a virtual address outside the 48-bit canonical halves
    kBadPhysical,    // a physical address beyond the architecture's 52 bits
    kAlreadyMapped,  // the page is mapped already
    kNotMapped,      // the page is not mapped
    kLargePage,      // the address lies in a 2 MiB or 1 GiB page (the direct map)
    kOutOfMemory,    // no frame for a page table
    kWrongRegion,    // the address is in the other half: kernel half here, user half in an AddressSpace
    kBadPermissions, // kUser asked for a kernel-half page
};

[[nodiscard]] lib::StringView status_name(Status status);

// Builds the kernel's page tables, gives every kernel region its PML4 entries,
// and switches CR3 to them. Once, after pmm::init(). A failure here (no frames
// for the tables) panics.
void init();

[[nodiscard]] bool ready();

// Maps the 4 KiB page at `virt`, in the kernel half, to the frame at `phys`.
// The page must not be mapped. Missing page tables are allocated from the PMM.
// kWrongRegion for a user-half address, kBadPermissions with kUser. These and
// the calls below apply to the kernel half only.
[[nodiscard]] Status map_page(mm::VirtAddr virt, mm::PhysAddr phys, uint32_t permissions);

// Maps [virt, virt + size) to [phys, phys + size), page by page. All or
// nothing: on an error the pages mapped by this call are unmapped again.
[[nodiscard]] Status map_range(mm::VirtAddr virt, mm::PhysAddr phys, uint64_t size,
                               uint32_t permissions);

// Unmaps one 4 KiB page and gives back its frame in `phys`; the caller decides
// whether to free it. The TLB entry is invalidated.
[[nodiscard]] Status unmap_page(mm::VirtAddr virt, mm::PhysAddr& phys);

// Changes the permissions of one mapped 4 KiB page.
[[nodiscard]] Status protect_page(mm::VirtAddr virt, uint32_t permissions);

// What the active page tables (CR3) say about `virt`, at any time, before
// init() too. Used by the page-fault report.
struct Translation {
    bool m_mapped = false;
    mm::PhysAddr m_phys;      // the byte `virt` maps to, if mapped
    uint64_t m_page_size = 0; // 4 KiB, 2 MiB or 1 GiB, if mapped
    // The entry at each level that the walk read, PML4E first, and how many:
    // the walk stops at a non-present entry or at a page.
    uint64_t m_entries[4] = {};
    uint8_t m_levels = 0;
};

[[nodiscard]] Translation translate(mm::VirtAddr virt);

// Whether `virt` is mapped in the active tables.
[[nodiscard]] bool is_mapped(mm::VirtAddr virt);

// Whether page tables mark pages no-execute (CPUID NX, EFER.NXE), set by init().
[[nodiscard]] bool nx_enabled();

// The kernel's top-level table (CR3), once init() has run.
[[nodiscard]] mm::PhysAddr kernel_root();

}  // namespace valk::vmm
