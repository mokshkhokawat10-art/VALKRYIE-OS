// Device memory beyond the direct map (ROADMAP 11.1, include/memory/mmio.hpp).

#include "memory/mmio.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "memory/layout.hpp"
#include "memory/phys_map.hpp"
#include "memory/vmm.hpp"

namespace valk::mm {

namespace {

constexpr uint64_t kPage = 4096;
constexpr size_t kMaxMappings = 32;

struct Mapping {
    uint64_t m_phys = 0;  // page-aligned
    uint64_t m_size = 0;  // whole pages
    uint64_t m_virt = 0;
};

constinit Mapping mappings[kMaxMappings] = {};
constinit size_t mapping_count = 0;
constinit uint64_t next_virt = kMmioBase;

}  // namespace

bool map_mmio(PhysAddr base, uint64_t size, VirtAddr& out, bool* mapped) {
    if (phys_to_virt(base, size, out)) {
        if (mapped != nullptr) {
            *mapped = false;
        }
        return true;  // inside the direct map
    }
    const uint64_t start = base.value();
    // Bounded first, so that the page rounding below cannot wrap: the
    // architecture's physical addresses have at most 52 bits (vmm refuses more).
    constexpr uint64_t kPhysicalLimit = uint64_t{1} << 52;
    if (size == 0 || start == 0 || start >= kPhysicalLimit || size > kPhysicalLimit - start) {
        return false;
    }
    const uint64_t first = start & ~(kPage - 1);
    const uint64_t end = (start + size + kPage - 1) & ~(kPage - 1);
    const arch::InterruptGuard guard;
    for (size_t i = 0; i < mapping_count; ++i) {
        const Mapping& m = mappings[i];
        if (first >= m.m_phys && end <= m.m_phys + m.m_size) {
            out = VirtAddr{static_cast<uintptr_t>(m.m_virt + (start - m.m_phys))};
            if (mapped != nullptr) {
                *mapped = true;
            }
            return true;
        }
    }
    const uint64_t length = end - first;
    if (mapping_count == kMaxMappings || length > kMmioBase + kMmioMaxSize - next_virt) {
        return false;
    }
    if (vmm::map_range(VirtAddr{static_cast<uintptr_t>(next_virt)}, PhysAddr{first}, length,
                       vmm::kWritable | vmm::kUncached) != vmm::Status::kOk) {
        return false;
    }
    mappings[mapping_count++] = Mapping{first, length, next_virt};
    out = VirtAddr{static_cast<uintptr_t>(next_virt + (start - first))};
    next_virt += length;
    if (mapped != nullptr) {
        *mapped = true;
    }
    return true;
}

MmioStats mmio_stats() {
    const arch::InterruptGuard guard;
    return MmioStats{mapping_count, next_virt - kMmioBase, kMmioMaxSize};
}

}  // namespace valk::mm
