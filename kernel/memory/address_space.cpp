#include "memory/address_space.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/paging.hpp"
#include "core/assert.hpp"
#include "interrupts/irq.hpp"
#include "lib/bytes.hpp"
#include "memory/heap.hpp"
#include "memory/layout.hpp"
#include "memory/phys_map.hpp"
#include "memory/pmm.hpp"
#include "vmm_internal.hpp"

namespace valk::vmm {

namespace {

using mm::PhysAddr;
using mm::VirtAddr;

constexpr uint64_t kPageMask = arch::kPageSize - 1;
constexpr uint64_t kPageShift = 12;
static_assert(uint64_t{1} << kPageShift == arch::kPageSize);

// The first PML4 entry of the kernel half; the entries below it are the user half.
constexpr size_t kFirstKernelEntry = arch::pml4_index(mm::kKernelHalfBase);
static_assert(kFirstKernelEntry == arch::kPageTableEntries / 2);

constinit AddressSpace kernel_space;
// The space in CR3: vmm::init() loads the kernel's, and afterwards only
// activate() loads CR3.
constinit AddressSpace* active_space = &kernel_space;

[[nodiscard]] Status check_user_page(uint64_t virt) {
    if (!arch::is_canonical(virt)) {
        return Status::kNotCanonical;
    }
    if ((virt & kPageMask) != 0) {
        return Status::kNotAligned;
    }
    return mm::is_user_range(virt, arch::kPageSize) ? Status::kOk : Status::kWrongRegion;
}

void zero_frame(PhysAddr frame) {
    VirtAddr page;
    const bool reachable = mm::phys_to_virt(frame, arch::kPageSize, page);
    VALK_ASSERT(reachable, "vmm: a frame outside the direct map");
    lib::fill_bytes(page.as_ptr<unsigned char>(), 0, arch::kPageSize);
}

void free_frame_of(uint64_t entry) {
    pmm::free_frame(PhysAddr{entry & arch::kPteAddressMask});
}

[[nodiscard]] uint64_t* next_table(uint64_t entry) {
    VALK_ASSERT((entry & arch::kPteLargePage) == 0, "vmm: a large page in a user half");
    return detail::table_at(entry & arch::kPteAddressMask);
}

// The frames that a page table's entries own, then the table itself.
void free_page_table(uint64_t pde) {
    const uint64_t* const pt = next_table(pde);
    for (size_t i = 0; i < arch::kPageTableEntries; ++i) {
        const uint64_t pte = pt[i];
        if ((pte & arch::kPtePresent) != 0 && (pte & detail::kPteOwnedFrame) != 0) {
            free_frame_of(pte);
        }
    }
    free_frame_of(pde);
}

void free_page_directory(uint64_t pdpte) {
    const uint64_t* const pd = next_table(pdpte);
    for (size_t i = 0; i < arch::kPageTableEntries; ++i) {
        if ((pd[i] & arch::kPtePresent) != 0) {
            free_page_table(pd[i]);
        }
    }
    free_frame_of(pdpte);
}

void free_pdpt(uint64_t pml4e) {
    const uint64_t* const pdpt = next_table(pml4e);
    for (size_t i = 0; i < arch::kPageTableEntries; ++i) {
        if ((pdpt[i] & arch::kPtePresent) != 0) {
            free_page_directory(pdpt[i]);
        }
    }
    free_frame_of(pml4e);
}

}  // namespace

AddressSpace& AddressSpace::kernel() {
    VALK_ASSERT(vmm::ready(), "vmm: the kernel address space before vmm::init()");
    return kernel_space;
}

AddressSpace& AddressSpace::active() {
    const arch::InterruptGuard guard;
    return *active_space;
}

Status AddressSpace::create(AddressSpace*& out) {
    VALK_ASSERT(vmm::ready(), "vmm: AddressSpace::create() before vmm::init()");
    VALK_ASSERT(!irq::in_interrupt(), "vmm: AddressSpace::create() in an interrupt handler");
    AddressSpace* const space = heap::create<AddressSpace>();
    if (space == nullptr) {
        return Status::kOutOfMemory;
    }
    PhysAddr pml4;
    if (!pmm::alloc_frame(pml4)) {
        heap::destroy(space);
        return Status::kOutOfMemory;
    }
    // The kernel half's PML4 entries never change after vmm::init(), so this
    // copy stays exact for the life of the space.
    uint64_t* const table = detail::table_at(pml4.value());
    const uint64_t* const kernel_table = detail::table_at(vmm::kernel_root().value());
    for (size_t i = 0; i < arch::kPageTableEntries; ++i) {
        table[i] = i < kFirstKernelEntry ? 0 : kernel_table[i];
    }
    space->m_root = pml4;
    space->m_usage.m_table_pages = 1;
    out = space;
    return Status::kOk;
}

void AddressSpace::destroy(AddressSpace* space) {
    if (space == nullptr) {
        return;
    }
    VALK_ASSERT(!space->is_kernel(), "vmm: the kernel address space cannot be destroyed");
    VALK_ASSERT(!irq::in_interrupt(), "vmm: AddressSpace::destroy() in an interrupt handler");
    VALK_ASSERT(!space->is_active(), "vmm: destroying the active address space");
    // Not loaded, and its owner is gone: nothing else walks these tables now.
    // Only the user half is freed; the kernel half's tables are the kernel's.
    const uint64_t* const pml4 = detail::table_at(space->m_root.value());
    for (size_t i = 0; i < kFirstKernelEntry; ++i) {
        if ((pml4[i] & arch::kPtePresent) != 0) {
            free_pdpt(pml4[i]);
        }
    }
    pmm::free_frame(space->m_root);
    heap::destroy(space);
}

mm::PhysAddr AddressSpace::root() const {
    return is_kernel() ? vmm::kernel_root() : m_root;
}

bool AddressSpace::is_kernel() const {
    return this == &kernel_space;
}

bool AddressSpace::is_active() const {
    const arch::InterruptGuard guard;
    return active_space == this;
}

void AddressSpace::activate() {
    const arch::InterruptGuard guard;
    if (active_space == this) {
        return;
    }
    const uint64_t pml4 = root().value();
    VALK_ASSERT(pml4 != 0, "vmm: activating an empty address space");
    // Every non-global TLB entry goes; the kernel half is the same in the new
    // tables, so the code running now goes on.
    arch::write_cr3(pml4);
    active_space = this;
}

Status AddressSpace::map(VirtAddr virt, PhysAddr phys, uint32_t permissions) {
    return map_user_page(virt.value(), phys.value(), permissions, 0);
}

Status AddressSpace::map_user_page(uint64_t virt, uint64_t phys, uint32_t permissions,
                                   uint64_t extra_bits) {
    VALK_ASSERT(!irq::in_interrupt(), "vmm: AddressSpace::map() in an interrupt handler");
    if (is_kernel()) {
        return Status::kWrongRegion;
    }
    if (const Status status = check_user_page(virt); status != Status::kOk) {
        return status;
    }
    const arch::InterruptGuard guard;
    uint64_t created = 0;
    const Status status = detail::map_in(m_root.value(), virt, phys, permissions,
                                         detail::MapOptions{true, extra_bits, &created});
    m_usage.m_table_pages += created;
    if (status == Status::kOk) {
        ++m_usage.m_user_pages;
        if ((extra_bits & detail::kPteOwnedFrame) != 0) {
            ++m_usage.m_owned_pages;
        }
    }
    return status;
}

Status AddressSpace::allocate(VirtAddr virt, uint64_t size, uint32_t permissions) {
    if (is_kernel()) {
        return Status::kWrongRegion;
    }
    const uint64_t start = virt.value();
    if (const Status status = check_user_page(start); status != Status::kOk) {
        return status;
    }
    if (!mm::is_user_range(start, size)) {
        return Status::kWrongRegion;
    }
    // In range, so no overflow, and the rounded-up end is still in range.
    const uint64_t pages = (size + kPageMask) >> kPageShift;
    for (uint64_t i = 0; i < pages; ++i) {
        PhysAddr frame;
        Status status = Status::kOutOfMemory;
        if (pmm::alloc_frame(frame)) {
            zero_frame(frame);
            status = map_user_page(start + (i << kPageShift), frame.value(), permissions,
                                   detail::kPteOwnedFrame);
            if (status != Status::kOk) {
                pmm::free_frame(frame);
            }
        }
        if (status != Status::kOk) {
            for (uint64_t j = 0; j < i; ++j) {
                static_cast<void>(unmap(VirtAddr{start + (j << kPageShift)}));
            }
            return status;
        }
    }
    return Status::kOk;
}

Status AddressSpace::unmap(VirtAddr virt) {
    VALK_ASSERT(!irq::in_interrupt(), "vmm: AddressSpace::unmap() in an interrupt handler");
    if (is_kernel()) {
        return Status::kWrongRegion;
    }
    if (const Status status = check_user_page(virt.value()); status != Status::kOk) {
        return status;
    }
    uint64_t old_entry = 0;
    {
        const arch::InterruptGuard guard;
        // The TLB holds entries of the loaded space only.
        if (const Status status =
                detail::unmap_in(m_root.value(), virt.value(), active_space == this, old_entry);
            status != Status::kOk) {
            return status;
        }
        --m_usage.m_user_pages;
        if ((old_entry & detail::kPteOwnedFrame) != 0) {
            --m_usage.m_owned_pages;
        }
    }
    if ((old_entry & detail::kPteOwnedFrame) != 0) {
        free_frame_of(old_entry);
    }
    return Status::kOk;
}

Status AddressSpace::protect(VirtAddr virt, uint32_t permissions) {
    if (is_kernel()) {
        return Status::kWrongRegion;
    }
    if (const Status status = check_user_page(virt.value()); status != Status::kOk) {
        return status;
    }
    const arch::InterruptGuard guard;
    return detail::protect_in(m_root.value(), virt.value(), permissions, true,
                              active_space == this);
}

Translation AddressSpace::translate(VirtAddr virt) const {
    const arch::InterruptGuard guard;
    return detail::translate_in(root().value(), virt.value());
}

AddressSpace::Usage AddressSpace::usage() const {
    const arch::InterruptGuard guard;
    return m_usage;
}

}  // namespace valk::vmm
