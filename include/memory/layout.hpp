#pragma once

// The kernel's virtual address space (ARCHITECTURE.md §4). x86_64 values; the
// i686 build of `make check-i686` compiles them but never uses them.
//
//   0xFFFF800000000000  direct map of physical 0-4 GiB (phys_to_virt())
//   0xFFFFC00000000000  kernel heap, at most kHeapMaxSize (ROADMAP 4.6)
//   0xFFFFFFFF80000000  kernel image, + its physical address (linker/kernel.ld)

#include <stdint.h>

namespace valk::mm {

inline constexpr uint64_t kDirectMapBase = 0xFFFF'8000'0000'0000;   // boot/boot.inc DIRECT_MAP_BASE
inline constexpr uint64_t kDirectMapSize = uint64_t{4} << 30;       // DIRECT_MAP_GIB
inline constexpr uint64_t kHeapBase = 0xFFFF'C000'0000'0000;
inline constexpr uint64_t kHeapMaxSize = uint64_t{256} << 20;       // virtual space reserved
inline constexpr uint64_t kKernelVirtBase = 0xFFFF'FFFF'8000'0000;  // KERNEL_VIRT_BASE

static_assert(kDirectMapBase + kDirectMapSize <= kHeapBase, "direct map and heap overlap");
static_assert(kHeapBase + kHeapMaxSize <= kKernelVirtBase, "heap and kernel image overlap");

}  // namespace valk::mm
