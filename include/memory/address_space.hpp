#pragma once

// Address spaces (ROADMAP 8.2, ARCHITECTURE.md §4): a PML4 per process.
//
// - Kernel half, PML4 entries 256-511: the same in every address space. A new
//   space copies the kernel PML4's entries 256-511 once. They point at the
//   kernel's own PDPTs, so a kernel mapping made later through vmm::map_page()
//   (heap growth, thread stacks) appears in every space at once. vmm::init()
//   gives every kernel region its PML4 entries first and then forbids new ones,
//   which keeps the copies valid.
// - User half, entries 0-255, mappings in [mm::kUserBase, mm::kUserEnd):
//   private. A space owns its PML4, its user-half page tables, and the frames
//   it allocate()d (marked in their entries); a frame given to map() stays the
//   caller's. The kernel half's tables belong to the kernel and are never freed.
// - kernel() is the kernel's own space, the tables vmm::init() built. Its user
//   half stays empty and it is never destroyed. Process 0 runs on it.
// - activate() loads CR3 only when another space is loaded; the scheduler calls
//   it on every switch, so threads of one process share one CR3 load. Without
//   PCIDs or global pages a CR3 load flushes the whole TLB. So a change to the
//   user half of a space that is not loaded needs no invalidation; a change to
//   the loaded one is followed by invlpg.
// - No ring 3 yet: user pages can be prepared (vmm::kUser, kWritable, NX for
//   non-executable pages where the CPU has NX), but nothing runs there.
//
// One CPU: each call runs under an arch::InterruptGuard. Normal kernel code
// only, never an interrupt handler, except activate(), which the scheduler
// calls with interrupts off.

#include <stdint.h>

#include "memory/address.hpp"
#include "memory/vmm.hpp"

namespace valk::vmm {

class AddressSpace {
public:
    struct Usage {
        uint64_t m_user_pages = 0;   // pages mapped in the user half
        uint64_t m_owned_pages = 0;  // of those, frames from allocate(), freed with the space
        uint64_t m_table_pages = 0;  // its own tables: the PML4 and the user half's tables
    };

    // An empty object: create() makes the real ones. Public for heap::create().
    constexpr AddressSpace() = default;
    AddressSpace(const AddressSpace&) = delete;
    AddressSpace& operator=(const AddressSpace&) = delete;

    // The kernel's own address space. After vmm::init().
    [[nodiscard]] static AddressSpace& kernel();

    // The space whose PML4 is in CR3.
    [[nodiscard]] static AddressSpace& active();

    // A new space: a PML4 with the kernel half and an empty user half. Its
    // control block comes from the heap. kOutOfMemory without a frame or memory.
    [[nodiscard]] static Status create(AddressSpace*& out);

    // Frees a space from create(): the frames it owns, its user-half tables,
    // its PML4 and the object. It must not be active. nullptr is ignored.
    static void destroy(AddressSpace* space);

    // The physical address of its PML4: the value for CR3.
    [[nodiscard]] mm::PhysAddr root() const;

    [[nodiscard]] bool is_kernel() const;
    [[nodiscard]] bool is_active() const;

    // Loads its PML4 into CR3, unless it is loaded already.
    void activate();

    // Maps the user page at `virt` to the frame at `phys`, which stays the
    // caller's. kWrongRegion outside [kUserBase, kUserEnd) or in kernel().
    [[nodiscard]] Status map(mm::VirtAddr virt, mm::PhysAddr phys, uint32_t permissions);

    // Maps [virt, virt + size) to new zeroed frames that the space owns. All
    // or nothing: on an error the pages mapped by this call are freed again.
    [[nodiscard]] Status allocate(mm::VirtAddr virt, uint64_t size, uint32_t permissions);

    // Unmaps one user page; frees its frame if the space owns it.
    [[nodiscard]] Status unmap(mm::VirtAddr virt);

    // Changes the permissions of one mapped user page.
    [[nodiscard]] Status protect(mm::VirtAddr virt, uint32_t permissions);

    // What this space's tables say about `virt`, in either half, loaded or not.
    [[nodiscard]] Translation translate(mm::VirtAddr virt) const;

    [[nodiscard]] Usage usage() const;

private:
    // map() and allocate(): one user page with `extra_bits` in its entry.
    [[nodiscard]] Status map_user_page(uint64_t virt, uint64_t phys, uint32_t permissions,
                                       uint64_t extra_bits);

    mm::PhysAddr m_root;  // unused in kernel(), whose root is vmm::kernel_root()
    Usage m_usage;
};

}  // namespace valk::vmm
