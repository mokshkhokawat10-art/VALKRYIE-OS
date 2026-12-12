#include "memory/vmm.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/cpuid.hpp"
#include "arch/x86/paging.hpp"
#include "core/assert.hpp"
#include "memory/kernel_image.hpp"
#include "memory/layout.hpp"
#include "memory/phys_map.hpp"
#include "memory/pmm.hpp"
#include "vmm_internal.hpp"

namespace valk::vmm {

namespace {

using detail::table_at;
using mm::PhysAddr;
using mm::VirtAddr;

static_assert(mm::kPhysMapOffset == mm::kDirectMapBase && mm::kPhysMapLimit == mm::kDirectMapSize,
              "phys_to_virt() and the VMM's direct map must agree");

constexpr uint64_t kPageMask = arch::kPageSize - 1;

constinit PhysAddr root;
constinit bool initialized = false;
constinit bool nx = false;
// Set by init() once every kernel region has its PML4 entries: from then on
// the kernel half's PML4 entries never change (memory/address_space.hpp).
constinit bool kernel_half_sealed = false;

// The table at physical `table_phys`, through the direct map; nullptr if the
// direct map does not reach it (only a corrupt entry can point there).
[[nodiscard]] uint64_t* table_or_null(uint64_t table_phys) {
    VirtAddr virt;
    if (!mm::phys_to_virt(PhysAddr{table_phys}, arch::kPageSize, virt)) {
        return nullptr;
    }
    return virt.as_ptr<uint64_t>();
}

// The bits of a page's entry for `permissions`. Every level must allow a
// write or a ring-3 access for it to happen; the intermediate entries allow
// both where needed, so the leaf decides.
[[nodiscard]] uint64_t leaf_bits(uint32_t permissions) {
    uint64_t bits = arch::kPtePresent;
    if ((permissions & kWritable) != 0) {
        bits |= arch::kPteWritable;
    }
    if ((permissions & kUser) != 0) {
        bits |= arch::kPteUser;
    }
    if ((permissions & kUncached) != 0) {
        bits |= arch::kPteCacheDisable | arch::kPteWriteThrough;
    }
    if ((permissions & kExecutable) == 0 && nx) {
        bits |= arch::kPteNoExecute;
    }
    return bits;
}

// Follows `entry` to the next table. With `create`, an empty entry gets a new
// zeroed table from the PMM, counted in `*created` if given. `user` lets ring 3
// through the entry, for the user half; the leaf decides.
[[nodiscard]] Status descend(uint64_t& entry, bool create, bool user, uint64_t*& next,
                             uint64_t* created) {
    if ((entry & arch::kPtePresent) == 0) {
        if (!create) {
            return Status::kNotMapped;
        }
        PhysAddr frame;
        if (!pmm::alloc_frame(frame)) {
            return Status::kOutOfMemory;
        }
        uint64_t* const table = table_at(frame.value());
        for (size_t i = 0; i < arch::kPageTableEntries; ++i) {
            table[i] = 0;
        }
        entry = frame.value() | arch::kPtePresent | arch::kPteWritable |
                (user ? arch::kPteUser : 0);
        if (created != nullptr) {
            ++*created;
        }
    } else if ((entry & arch::kPteLargePage) != 0) {
        return Status::kLargePage;
    } else if (user) {
        entry |= arch::kPteUser;
    }
    next = table_at(entry & arch::kPteAddressMask);
    return Status::kOk;
}

// The page-table entry for the 4 KiB page at `virt` under `root_phys`.
[[nodiscard]] Status find_pte(uint64_t root_phys, uint64_t virt, bool create, bool user,
                              uint64_t*& pte, uint64_t* created) {
    uint64_t* const pml4 = table_at(root_phys);
    uint64_t& top = pml4[arch::pml4_index(virt)];
    // Address spaces copied the kernel half's PML4 entries when they were
    // created: an entry made now would be missing from all of them.
    VALK_ASSERT(!create || !kernel_half_sealed || virt < mm::kKernelHalfBase ||
                    (top & arch::kPtePresent) != 0,
                "vmm: a kernel mapping outside the regions of memory/layout.hpp");
    uint64_t* pdpt = nullptr;
    uint64_t* pd = nullptr;
    uint64_t* pt = nullptr;
    Status status = descend(top, create, user, pdpt, created);
    if (status == Status::kOk) {
        status = descend(pdpt[arch::pdpt_index(virt)], create, user, pd, created);
    }
    if (status == Status::kOk) {
        status = descend(pd[arch::pd_index(virt)], create, user, pt, created);
    }
    if (status == Status::kOk) {
        pte = &pt[arch::pt_index(virt)];
    }
    return status;
}

[[nodiscard]] Status check_virtual(uint64_t virt) {
    if (!arch::is_canonical(virt)) {
        return Status::kNotCanonical;
    }
    return (virt & kPageMask) != 0 ? Status::kNotAligned : Status::kOk;
}

// The checks of the kernel-half calls: a canonical, aligned address in the
// kernel half, and no ring-3 access to it.
[[nodiscard]] Status check_kernel_page(uint64_t virt, uint32_t permissions) {
    if (const Status status = check_virtual(virt); status != Status::kOk) {
        return status;
    }
    if (virt < mm::kKernelHalfBase) {
        return Status::kWrongRegion;
    }
    return (permissions & kUser) != 0 ? Status::kBadPermissions : Status::kOk;
}

// A 2 MiB page, for the direct map. Precondition: both addresses 2 MiB-aligned.
void map_large_in(uint64_t root_phys, uint64_t virt, uint64_t phys, uint32_t permissions) {
    uint64_t* const pml4 = table_at(root_phys);
    uint64_t* pdpt = nullptr;
    uint64_t* pd = nullptr;
    Status status = descend(pml4[arch::pml4_index(virt)], true, false, pdpt, nullptr);
    if (status == Status::kOk) {
        status = descend(pdpt[arch::pdpt_index(virt)], true, false, pd, nullptr);
    }
    VALK_ASSERT(status == Status::kOk, "vmm: no page tables for the direct map");
    uint64_t& pde = pd[arch::pd_index(virt)];
    VALK_ASSERT((pde & arch::kPtePresent) == 0, "vmm: the direct map overlaps another mapping");
    pde = phys | leaf_bits(permissions) | arch::kPteLargePage;
}

// One section of the kernel image at its link address, except the stack's
// guard page.
void map_kernel_section(uint64_t root_phys, mm::VirtRange section, uint32_t permissions) {
    const mm::VirtRange guard = mm::kernel_stack_guard();
    for (uint64_t virt = section.m_start.value(); virt < section.m_end.value();
         virt += arch::kPageSize) {
        if (guard.contains(virt)) {
            continue;
        }
        const uint64_t phys = mm::kernel_virt_to_phys(VirtAddr{virt}).value();
        const Status status = detail::map_in(root_phys, virt, phys, permissions, {});
        VALK_ASSERT(status == Status::kOk, "vmm: cannot map the kernel image");
    }
}

// Gives every kernel region of memory/layout.hpp the PML4 entries it spans:
// empty PDPTs where none is yet. Address spaces copy these entries (ROADMAP 8.2).
void reserve_kernel_half(uint64_t root_phys) {
    uint64_t* const pml4 = table_at(root_phys);
    for (const mm::KernelRegion& region : mm::kKernelRegions) {
        VALK_ASSERT(region.m_base >= mm::kKernelHalfBase && region.m_size > 0,
                    "vmm: a kernel region outside the kernel half");
        const size_t first = arch::pml4_index(region.m_base);
        const size_t last = arch::pml4_index(region.m_base + (region.m_size - 1));
        for (size_t index = first; index <= last; ++index) {
            uint64_t* unused = nullptr;
            const Status status = descend(pml4[index], true, false, unused, nullptr);
            VALK_ASSERT(status == Status::kOk, "vmm: no frame for a kernel PML4 entry");
        }
    }
}

}  // namespace

namespace detail {

uint64_t* table_at(uint64_t table_phys) {
    uint64_t* const table = table_or_null(table_phys);
    VALK_ASSERT(table != nullptr, "vmm: a page table outside the direct map");
    return table;
}

Status map_in(uint64_t root_phys, uint64_t virt, uint64_t phys, uint32_t permissions,
              const MapOptions& options) {
    if (const Status status = check_virtual(virt); status != Status::kOk) {
        return status;
    }
    if ((phys & kPageMask) != 0) {
        return Status::kNotAligned;
    }
    if (phys >= arch::kMaxPhysicalAddress) {
        return Status::kBadPhysical;
    }
    uint64_t* pte = nullptr;
    if (const Status status = find_pte(root_phys, virt, true, options.m_user_tables, pte,
                                       options.m_tables_created);
        status != Status::kOk) {
        return status;
    }
    if ((*pte & arch::kPtePresent) != 0) {
        return Status::kAlreadyMapped;
    }
    // Not present before: no TLB entry to invalidate.
    *pte = phys | leaf_bits(permissions) | options.m_extra_bits;
    return Status::kOk;
}

Status unmap_in(uint64_t root_phys, uint64_t virt, bool flush, uint64_t& old_entry) {
    uint64_t* pte = nullptr;
    if (const Status status = find_pte(root_phys, virt, false, false, pte, nullptr);
        status != Status::kOk) {
        return status;
    }
    if ((*pte & arch::kPtePresent) == 0) {
        return Status::kNotMapped;
    }
    old_entry = *pte;
    *pte = 0;
    if (flush) {
        arch::invlpg(virt);
    }
    return Status::kOk;
}

Status protect_in(uint64_t root_phys, uint64_t virt, uint32_t permissions, bool user_tables,
                  bool flush) {
    uint64_t* pte = nullptr;
    if (const Status status = find_pte(root_phys, virt, false, user_tables, pte, nullptr);
        status != Status::kOk) {
        return status;
    }
    if ((*pte & arch::kPtePresent) == 0) {
        return Status::kNotMapped;
    }
    *pte = (*pte & (arch::kPteAddressMask | kPteOwnedFrame)) | leaf_bits(permissions);
    if (flush) {
        arch::invlpg(virt);
    }
    return Status::kOk;
}

Translation translate_in(uint64_t root_phys, uint64_t virt) {
    Translation result;
    if (!arch::is_canonical(virt)) {
        return result;
    }
    const size_t indices[4] = {arch::pml4_index(virt), arch::pdpt_index(virt),
                               arch::pd_index(virt), arch::pt_index(virt)};
    // The size of a page that an entry at each level maps (none at the PML4).
    const uint64_t page_sizes[4] = {0, arch::kHugePageSize, arch::kLargePageSize,
                                    arch::kPageSize};
    uint64_t table = root_phys;
    for (uint8_t level = 0; level < 4; ++level) {
        const uint64_t* const entries = table_or_null(table);
        if (entries == nullptr) {
            return result;
        }
        const uint64_t entry = entries[indices[level]];
        result.m_entries[level] = entry;
        result.m_levels = static_cast<uint8_t>(level + 1);
        if ((entry & arch::kPtePresent) == 0) {
            return result;
        }
        const bool page = level == 3 || (level > 0 && (entry & arch::kPteLargePage) != 0);
        if (page) {
            const uint64_t size = page_sizes[level];
            result.m_mapped = true;
            result.m_page_size = size;
            result.m_phys =
                PhysAddr{(entry & arch::kPteAddressMask & ~(size - 1)) + (virt & (size - 1))};
            return result;
        }
        table = entry & arch::kPteAddressMask;
    }
    return result;
}

}  // namespace detail

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNotAligned:
        return "address not page-aligned";
    case Status::kNotCanonical:
        return "virtual address not canonical";
    case Status::kBadPhysical:
        return "physical address beyond 52 bits";
    case Status::kAlreadyMapped:
        return "page already mapped";
    case Status::kNotMapped:
        return "page not mapped";
    case Status::kLargePage:
        return "address inside a large page";
    case Status::kOutOfMemory:
        return "out of physical memory for page tables";
    case Status::kWrongRegion:
        return "address in the wrong half of the address space";
    case Status::kBadPermissions:
        return "user access to a kernel page";
    }
    return "unknown status";
}

void init() {
    VALK_ASSERT(!initialized, "vmm: init() called twice");
    VALK_ASSERT(pmm::ready(), "vmm: init() before pmm::init()");

    // NX first: a no-execute bit without EFER.NXE is a reserved bit, and every
    // access through that entry would fault.
    nx = arch::cpu_has_nx();
    if (nx) {
        const uint64_t efer = arch::read_msr(arch::kMsrEfer);
        arch::write_msr(arch::kMsrEfer, efer | arch::kEferNoExecuteEnable);
    }

    PhysAddr pml4;
    const bool allocated = pmm::alloc_frame(pml4);
    VALK_ASSERT(allocated, "vmm: no frame for the PML4");
    uint64_t* const pml4_table = table_at(pml4.value());
    for (size_t i = 0; i < arch::kPageTableEntries; ++i) {
        pml4_table[i] = 0;
    }

    // The direct map, as the boot tables have it, but no-execute.
    for (uint64_t phys = 0; phys < mm::kDirectMapSize; phys += arch::kLargePageSize) {
        map_large_in(pml4.value(), mm::kDirectMapBase + phys, phys, kWritable);
    }

    // The kernel image, section by section.
    map_kernel_section(pml4.value(), mm::kernel_text(), kExecutable);
    map_kernel_section(pml4.value(), mm::kernel_rodata(), 0);
    map_kernel_section(pml4.value(), mm::kernel_data(), kWritable);

    // The rest of the kernel half's PML4 entries (heap, thread stacks), then
    // the seal: every address space created from now on shares this half.
    reserve_kernel_half(pml4.value());
    kernel_half_sealed = true;

    // The switch. The code, the stack, the GDT, IDT and TSS and the page
    // tables themselves are at the same virtual addresses in both, so
    // execution goes on; only the identity map disappears.
    arch::write_cr3(pml4.value());
    arch::write_cr0(arch::read_cr0() | arch::kCr0WriteProtect);
    root = pml4;
    initialized = true;
}

bool ready() {
    return initialized;
}

Status map_page(VirtAddr virt, PhysAddr phys, uint32_t permissions) {
    VALK_ASSERT(initialized, "vmm: used before init()");
    if (const Status status = check_kernel_page(virt.value(), permissions);
        status != Status::kOk) {
        return status;
    }
    const arch::InterruptGuard guard;
    return detail::map_in(root.value(), virt.value(), phys.value(), permissions, {});
}

Status map_range(VirtAddr virt, PhysAddr phys, uint64_t size, uint32_t permissions) {
    const uint64_t pages = (size + kPageMask) / arch::kPageSize;
    for (uint64_t i = 0; i < pages; ++i) {
        const uint64_t offset = i * arch::kPageSize;
        const Status status =
            map_page(VirtAddr{virt.value() + offset}, phys + offset, permissions);
        if (status != Status::kOk) {
            for (uint64_t j = 0; j < i; ++j) {
                const VirtAddr mapped{virt.value() + j * arch::kPageSize};
                PhysAddr unused;
                static_cast<void>(unmap_page(mapped, unused));
            }
            return status;
        }
    }
    return Status::kOk;
}

// The kernel half's tables are shared by every address space, and the TLB
// holds only the loaded space's entries: invlpg on the kernel's root is right
// whichever space is loaded.
Status unmap_page(VirtAddr virt, PhysAddr& phys) {
    VALK_ASSERT(initialized, "vmm: used before init()");
    if (const Status status = check_kernel_page(virt.value(), 0); status != Status::kOk) {
        return status;
    }
    const arch::InterruptGuard guard;
    uint64_t old_entry = 0;
    if (const Status status = detail::unmap_in(root.value(), virt.value(), true, old_entry);
        status != Status::kOk) {
        return status;
    }
    phys = PhysAddr{old_entry & arch::kPteAddressMask};
    return Status::kOk;
}

Status protect_page(VirtAddr virt, uint32_t permissions) {
    VALK_ASSERT(initialized, "vmm: used before init()");
    if (const Status status = check_kernel_page(virt.value(), permissions);
        status != Status::kOk) {
        return status;
    }
    const arch::InterruptGuard guard;
    return detail::protect_in(root.value(), virt.value(), permissions, false, true);
}

Translation translate(VirtAddr virt) {
    return detail::translate_in(arch::read_cr3() & arch::kPteAddressMask, virt.value());
}

bool is_mapped(VirtAddr virt) {
    return translate(virt).m_mapped;
}

bool nx_enabled() {
    return nx;
}

mm::PhysAddr kernel_root() {
    return root;
}

}  // namespace valk::vmm
