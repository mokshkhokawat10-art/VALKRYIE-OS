#pragma once

// The VMM's page-table walk (vmm.cpp), shared with address_space.cpp so that
// the kernel half and the user halves are edited by the same code (ROADMAP
// 8.2). Private to kernel/memory/. Each function takes the physical address of
// a PML4; the caller holds an arch::InterruptGuard and has checked the address
// against its region.

#include <stdint.h>

#include "arch/x86/paging.hpp"
#include "memory/vmm.hpp"

namespace valk::vmm::detail {

// The software bit of a user page's entry: the frame belongs to the address
// space, which frees it when the page is unmapped or the space destroyed.
inline constexpr uint64_t kPteOwnedFrame = arch::kPteSoftware0;

struct MapOptions {
    bool m_user_tables = false;            // the intermediate entries allow ring 3 (user half)
    uint64_t m_extra_bits = 0;             // software bits for the leaf, such as kPteOwnedFrame
    uint64_t* m_tables_created = nullptr;  // counts the page tables allocated
};

// The page table at physical `table_phys`, through the direct map. Panics if
// the direct map does not reach it.
[[nodiscard]] uint64_t* table_at(uint64_t table_phys);

// Maps the 4 KiB page at `virt` to `phys`; missing tables come from the PMM.
[[nodiscard]] Status map_in(uint64_t root_phys, uint64_t virt, uint64_t phys,
                            uint32_t permissions, const MapOptions& options);

// Clears the entry of the mapped 4 KiB page at `virt`, its old value in
// `old_entry`. With `flush`, drops the page's TLB entry: needed only when the
// tables are loaded in CR3.
[[nodiscard]] Status unmap_in(uint64_t root_phys, uint64_t virt, bool flush, uint64_t& old_entry);

// New permissions for the mapped 4 KiB page at `virt`; software bits stay.
[[nodiscard]] Status protect_in(uint64_t root_phys, uint64_t virt, uint32_t permissions,
                                bool user_tables, bool flush);

// What the tables under `root_phys` say about `virt`.
[[nodiscard]] Translation translate_in(uint64_t root_phys, uint64_t virt);

}  // namespace valk::vmm::detail
