#pragma once

// Kernel thread stacks (ROADMAP 5.7, ARCHITECTURE.md §4): kThreadStackSize of
// PMM frames mapped RW/NX in a slot of the stack region, above an unmapped
// guard as large as the stack. An overflow faults on the guard instead of
// overwriting the neighbouring memory. Normal kernel code only, after
// vmm::init().

#include <stdint.h>

#include "memory/kernel_image.hpp"

namespace valk::mm::stacks {

// A new stack in `out` (its lowest address and its top). False when every
// slot is taken or physical memory runs out.
[[nodiscard]] bool allocate(VirtRange& out);

// Unmaps a stack from allocate() and frees its frames. Panics on anything else.
void release(const VirtRange& stack);

// Whether `address` is in a guard of the stack region: a thread stack
// overflow, for the page-fault report.
[[nodiscard]] bool in_guard(uint64_t address);

}  // namespace valk::mm::stacks
