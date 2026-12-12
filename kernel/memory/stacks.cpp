#include "memory/stacks.hpp"

#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/paging.hpp"
#include "core/assert.hpp"
#include "interrupts/irq.hpp"
#include "memory/layout.hpp"
#include "memory/pmm.hpp"
#include "memory/vmm.hpp"

namespace valk::mm::stacks {

namespace {

static_assert(kStackSlotCount == 64, "the slot bitmap is one 64-bit word");
static_assert(kThreadStackSize % arch::kPageSize == 0);

constinit uint64_t used_slots = 0;  // bit n: slot n holds a stack

[[nodiscard]] uint64_t slot_base(uint64_t slot) {
    return kStackRegionBase + slot * kStackSlotSize;
}

// Unmaps the first `bytes` of the stack at `bottom` and frees their frames.
void unmap_stack(uint64_t bottom, uint64_t bytes) {
    for (uint64_t offset = 0; offset < bytes; offset += arch::kPageSize) {
        PhysAddr frame;
        const vmm::Status status = vmm::unmap_page(VirtAddr{bottom + offset}, frame);
        VALK_ASSERT(status == vmm::Status::kOk, "stacks: a stack page was not mapped");
        pmm::free_frame(frame);
    }
}

}  // namespace

bool allocate(VirtRange& out) {
    VALK_ASSERT(vmm::ready(), "stacks: used before vmm::init()");
    VALK_ASSERT(!irq::in_interrupt(), "stacks: allocate() in an interrupt handler");
    uint64_t slot = 0;
    {
        const arch::InterruptGuard guard;
        if (used_slots == ~uint64_t{0}) {
            return false;
        }
        slot = static_cast<uint64_t>(__builtin_ctzll(~used_slots));
        used_slots |= uint64_t{1} << slot;
    }
    // The guard is the lower half of the slot and stays unmapped.
    const uint64_t bottom = slot_base(slot) + kThreadStackSize;
    for (uint64_t offset = 0; offset < kThreadStackSize; offset += arch::kPageSize) {
        PhysAddr frame;
        bool mapped = pmm::alloc_frame(frame);
        if (mapped) {
            mapped = vmm::map_page(VirtAddr{bottom + offset}, frame, vmm::kWritable) ==
                     vmm::Status::kOk;
            if (!mapped) {
                pmm::free_frame(frame);
            }
        }
        if (!mapped) {
            unmap_stack(bottom, offset);
            const arch::InterruptGuard guard;
            used_slots &= ~(uint64_t{1} << slot);
            return false;
        }
    }
    out = VirtRange{VirtAddr{bottom}, VirtAddr{bottom + kThreadStackSize}};
    return true;
}

void release(const VirtRange& stack) {
    VALK_ASSERT(!irq::in_interrupt(), "stacks: release() in an interrupt handler");
    const uint64_t bottom = stack.m_start.value();
    VALK_ASSERT(bottom >= kStackRegionBase + kThreadStackSize &&
                    stack.m_end.value() == bottom + kThreadStackSize,
                "stacks: release() of a range that allocate() did not return");
    const uint64_t slot = (bottom - kStackRegionBase) / kStackSlotSize;
    VALK_ASSERT(slot < kStackSlotCount && slot_base(slot) + kThreadStackSize == bottom,
                "stacks: release() of a range that allocate() did not return");
    VALK_ASSERT((used_slots & (uint64_t{1} << slot)) != 0, "stacks: stack released twice");
    unmap_stack(bottom, kThreadStackSize);
    const arch::InterruptGuard guard;
    used_slots &= ~(uint64_t{1} << slot);
}

bool in_guard(uint64_t address) {
    const uint64_t end = kStackRegionBase + kStackSlotSize * kStackSlotCount;
    if (address < kStackRegionBase || address >= end) {
        return false;
    }
    return (address - kStackRegionBase) % kStackSlotSize < kThreadStackSize;
}

}  // namespace valk::mm::stacks
