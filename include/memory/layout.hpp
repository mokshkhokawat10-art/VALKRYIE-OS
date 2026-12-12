#pragma once

// The kernel's virtual address space (ARCHITECTURE.md §4). x86_64 values; the
// i686 build of `make check-i686` compiles them but never uses them.
//
//   0xFFFF800000000000  direct map of physical 0-4 GiB (phys_to_virt())
//   0xFFFFC00000000000  kernel heap, at most kHeapMaxSize (ROADMAP 4.6)
//   0xFFFFD00000000000  thread stacks, each below an unmapped guard (ROADMAP 5.7)
//   0xFFFFFFFF80000000  kernel image, + its physical address (linker/kernel.ld)

#include <stdint.h>

namespace valk::mm {

inline constexpr uint64_t kDirectMapBase = 0xFFFF'8000'0000'0000;   // boot/boot.inc DIRECT_MAP_BASE
inline constexpr uint64_t kDirectMapSize = uint64_t{4} << 30;       // DIRECT_MAP_GIB
inline constexpr uint64_t kHeapBase = 0xFFFF'C000'0000'0000;
inline constexpr uint64_t kHeapMaxSize = uint64_t{256} << 20;       // virtual space reserved
inline constexpr uint64_t kStackRegionBase = 0xFFFF'D000'0000'0000;
inline constexpr uint64_t kThreadStackSize = 16 * 1024;              // kernel stacks (CLAUDE.md)
// A slot: an unmapped guard of the same size at its bottom, then the stack.
inline constexpr uint64_t kStackSlotSize = 2 * kThreadStackSize;
inline constexpr uint64_t kStackSlotCount = 64;  // one bitmap word
inline constexpr uint64_t kKernelVirtBase = 0xFFFF'FFFF'8000'0000;  // KERNEL_VIRT_BASE

static_assert(kDirectMapBase + kDirectMapSize <= kHeapBase, "direct map and heap overlap");
static_assert(kHeapBase + kHeapMaxSize <= kStackRegionBase, "heap and thread stacks overlap");
static_assert(kStackRegionBase + kStackSlotSize * kStackSlotCount <= kKernelVirtBase,
              "thread stacks and kernel image overlap");

}  // namespace valk::mm
