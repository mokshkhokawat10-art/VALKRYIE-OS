#pragma once

// The virtual address space (ARCHITECTURE.md §4). x86_64 values; the i686
// build of `make check-i686` compiles them but never uses them.
//
//   0x0000000000400000  user half, private to each process (ROADMAP 8.2):
//   0x00007FFFFFFFF000    [kUserBase, kUserEnd), through vmm::AddressSpace
//   0xFFFF800000000000  kernel half, the same in every address space:
//                       direct map of physical 0-4 GiB (phys_to_virt())
//   0xFFFFC00000000000  kernel heap, at most kHeapMaxSize (ROADMAP 4.6)
//   0xFFFFD00000000000  thread stacks, each below an unmapped guard (ROADMAP 5.7)
//   0xFFFFE00000000000  device memory beyond the direct map, uncached (ROADMAP 11.1)
//   0xFFFFFFFF80000000  kernel image, + its physical address (linker/kernel.ld)

#include <stdint.h>

namespace valk::mm {

// The upper canonical half: PML4 entries 256-511.
inline constexpr uint64_t kKernelHalfBase = 0xFFFF'8000'0000'0000;

// User mappings, made through an AddressSpace only. From 4 MiB, so that a null
// pointer plus any offset below 4 MiB faults, up to one page below the end of
// the lower canonical half: that last page stays unmapped, so no access runs
// over the canonical boundary.
inline constexpr uint64_t kUserBase = 0x0000'0000'0040'0000;
inline constexpr uint64_t kUserEnd = 0x0000'7FFF'FFFF'F000;  // exclusive

// Whether [virt, virt + size) lies in the user region.
[[nodiscard]] constexpr bool is_user_range(uint64_t virt, uint64_t size) {
    return virt >= kUserBase && virt <= kUserEnd && size <= kUserEnd - virt;
}

// Whether [virt, virt + size) lies in the kernel half without wrapping past
// the top of the address space (ROADMAP 9.1: the block layer's buffer check).
[[nodiscard]] constexpr bool is_kernel_range(uint64_t virt, uint64_t size) {
    return virt >= kKernelHalfBase && size <= uint64_t{0} - virt;
}

inline constexpr uint64_t kDirectMapBase = 0xFFFF'8000'0000'0000;   // boot/boot.inc DIRECT_MAP_BASE
inline constexpr uint64_t kDirectMapSize = uint64_t{4} << 30;       // DIRECT_MAP_GIB
inline constexpr uint64_t kHeapBase = 0xFFFF'C000'0000'0000;
inline constexpr uint64_t kHeapMaxSize = uint64_t{256} << 20;       // virtual space reserved
inline constexpr uint64_t kStackRegionBase = 0xFFFF'D000'0000'0000;
inline constexpr uint64_t kThreadStackSize = 16 * 1024;              // kernel stacks (CLAUDE.md)
// A slot: an unmapped guard of the same size at its bottom, then the stack.
inline constexpr uint64_t kStackSlotSize = 2 * kThreadStackSize;
inline constexpr uint64_t kStackSlotCount = 64;  // one bitmap word
// Device memory the direct map does not reach (ROADMAP 11.1: a PCI BAR that the
// firmware put above 4 GiB, as OVMF does with 64-bit BARs), mapped uncached on
// demand by mm::map_mmio() (memory/mmio.hpp).
inline constexpr uint64_t kMmioBase = 0xFFFF'E000'0000'0000;
inline constexpr uint64_t kMmioMaxSize = uint64_t{1} << 30;          // virtual space reserved
inline constexpr uint64_t kKernelVirtBase = 0xFFFF'FFFF'8000'0000;  // KERNEL_VIRT_BASE

static_assert(kDirectMapBase + kDirectMapSize <= kHeapBase, "direct map and heap overlap");
static_assert(kHeapBase + kHeapMaxSize <= kStackRegionBase, "heap and thread stacks overlap");
static_assert(kStackRegionBase + kStackSlotSize * kStackSlotCount <= kMmioBase,
              "thread stacks and device memory overlap");
static_assert(kMmioBase + kMmioMaxSize <= kKernelVirtBase,
              "device memory and kernel image overlap");
static_assert(kDirectMapBase >= kKernelHalfBase, "the direct map is in the kernel half");

// Every kernel mapping lies in one of these regions. vmm::init() gives each
// the PML4 entries it spans, once, and afterwards the kernel half never gains
// another: address spaces copy the kernel's PML4 entries when they are created
// (ROADMAP 8.2). A new kernel region must be added here.
struct KernelRegion {
    uint64_t m_base = 0;
    uint64_t m_size = 0;
};

inline constexpr KernelRegion kKernelRegions[] = {
    {kDirectMapBase, kDirectMapSize},
    {kHeapBase, kHeapMaxSize},
    {kStackRegionBase, kStackSlotSize * kStackSlotCount},
    {kMmioBase, kMmioMaxSize},               // ROADMAP 11.1
    {kKernelVirtBase, 0 - kKernelVirtBase},  // up to the top of the address space: 2 GiB
};

}  // namespace valk::mm
