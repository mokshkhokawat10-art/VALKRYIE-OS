#pragma once

// Device memory for drivers (ROADMAP 11.1, ARCHITECTURE.md §4, §7): a physical
// register range as a kernel virtual address.
//
// - Below 4 GiB the direct map already covers it (write-back page attributes;
//   the firmware's MTRRs make the PCI hole uncacheable, which takes precedence).
//   No second mapping is made there: two mappings of one frame with different
//   memory types are what the Intel SDM (vol. 3, 11.12.4) tells software to avoid.
// - Above 4 GiB (a 64-bit PCI BAR that the firmware placed high, as OVMF does:
//   ROADMAP 11.1 found a virtio BAR at 0xC000000000) it is mapped page by page
//   with PCD and PWT set, which the default PAT makes uncacheable (UC) whatever
//   the MTRRs say, into the kMmioBase region (memory/layout.hpp), whose page
//   tables every address space shares. Prefetchable BARs are mapped the same
//   way: no write-combining (the PAT is left as the CPU resets it).
//
// Mappings are never removed: device registers stay where the firmware put
// them, and a range mapped before is handed out again rather than mapped twice.

#include <stddef.h>
#include <stdint.h>

#include "memory/address.hpp"

namespace valk::mm {

// The virtual address of physical [base, base + size). False if the range is
// empty, starts at 0, wraps, or the MMIO region, its table of mappings or the
// page-table memory is exhausted. `mapped`, if given, says whether the range
// lies in the uncached region (true) or in the direct map (false). Normal
// kernel code, not interrupt context.
[[nodiscard]] bool map_mmio(PhysAddr base, uint64_t size, VirtAddr& out, bool* mapped = nullptr);

struct MmioStats {
    size_t m_mappings = 0;    // ranges mapped into the region
    uint64_t m_bytes = 0;     // of virtual space used
    uint64_t m_capacity = 0;  // the region's size
};

[[nodiscard]] MmioStats mmio_stats();

}  // namespace valk::mm
