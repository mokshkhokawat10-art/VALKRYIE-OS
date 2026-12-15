#include "memory/user_access.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/paging.hpp"
#include "lib/bytes.hpp"
#include "memory/layout.hpp"
#include "memory/phys_map.hpp"

namespace valk::vmm {

namespace {

// Calls visit(kernel_view, offset, chunk) for each piece of the user range
// [start, start + size) of `space`, a piece being the part of the range in one
// 4 KiB page (user pages are 4 KiB). Each piece's page walk, checks and visit
// run under one InterruptGuard. Stops at the first piece that fails.
template <typename Visit>
[[nodiscard]] Status for_each_user_chunk(const AddressSpace& space, uint64_t start, uint64_t size,
                                         uint32_t access, Visit visit) {
    if (size == 0) {
        return Status::kOk;
    }
    if (!mm::is_user_range(start, size)) {
        return Status::kWrongRegion;
    }
    uint64_t done = 0;
    while (done < size) {
        const uint64_t at = start + done;
        const uint64_t in_page = arch::kPageSize - (at & (arch::kPageSize - 1));
        const uint64_t chunk = size - done < in_page ? size - done : in_page;

        const arch::InterruptGuard guard;
        const Translation walk = space.translate(mm::VirtAddr{at});
        if (!walk.m_mapped) {
            return Status::kNotMapped;
        }
        if (!allows_user_access(walk, access)) {
            return Status::kBadPermissions;
        }
        // A user frame lies below 4 GiB, in the direct map; one beyond it is
        // refused rather than reached some other way.
        mm::VirtAddr view;
        if (!mm::phys_to_virt(walk.m_phys, chunk, view)) {
            return Status::kBadPhysical;
        }
        visit(view, done, chunk);
        done += chunk;
    }
    return Status::kOk;
}

}  // namespace

bool allows_user_access(const Translation& walk, uint32_t access) {
    if (!walk.m_mapped || walk.m_levels == 0) {
        return false;
    }
    const bool write = (access & kUserAccessWrite) != 0;
    const bool execute = (access & kUserAccessExecute) != 0;
    for (uint8_t level = 0; level < walk.m_levels; ++level) {
        const uint64_t entry = walk.m_entries[level];
        if ((entry & arch::kPtePresent) == 0 || (entry & arch::kPteUser) == 0) {
            return false;
        }
        if (write && (entry & arch::kPteWritable) == 0) {
            return false;
        }
        if (execute && (entry & arch::kPteNoExecute) != 0) {
            return false;
        }
    }
    return true;
}

Status check_user_range(const AddressSpace& space, mm::VirtAddr start, uint64_t size,
                        uint32_t access) {
    return for_each_user_chunk(space, start.value(), size, access,
                               [](mm::VirtAddr, uint64_t, uint64_t) {});
}

Status copy_from_user(const AddressSpace& space, mm::VirtAddr source,
                      lib::Span<uint8_t> destination) {
    unsigned char* const out = destination.data();
    return for_each_user_chunk(space, source.value(), destination.size(), 0,
                               [out](mm::VirtAddr view, uint64_t offset, uint64_t chunk) {
                                   lib::copy_bytes_forward(out + offset,
                                                           view.as_ptr<const unsigned char>(),
                                                           chunk);
                               });
}

Status copy_string_from_user(const AddressSpace& space, mm::VirtAddr source,
                             lib::Span<char> destination, size_t& length) {
    length = 0;
    while (length < destination.size()) {
        // One page at a time: the string may end just before a page that is
        // not the program's. An address that wraps fails the range check.
        const uint64_t at = source.value() + length;
        const uint64_t in_page = arch::kPageSize - (at & (arch::kPageSize - 1));
        const size_t left = destination.size() - length;
        const size_t chunk = in_page < left ? static_cast<size_t>(in_page) : left;
        char* const out = destination.data() + length;
        if (const Status status =
                copy_from_user(space, mm::VirtAddr{at},
                               lib::Span<uint8_t>{reinterpret_cast<uint8_t*>(out), chunk});
            status != Status::kOk) {
            return status;
        }
        for (size_t i = 0; i < chunk; ++i) {
            if (out[i] == '\0') {
                length += i;
                return Status::kOk;
            }
        }
        length += chunk;
    }
    return Status::kOk;
}

Status copy_to_user(const AddressSpace& space, mm::VirtAddr destination,
                    lib::Span<const uint8_t> source) {
    const unsigned char* const in = source.data();
    return for_each_user_chunk(space, destination.value(), source.size(), kUserAccessWrite,
                               [in](mm::VirtAddr view, uint64_t offset, uint64_t chunk) {
                                   lib::copy_bytes_forward(view.as_ptr<unsigned char>(),
                                                           in + offset, chunk);
                               });
}

}  // namespace valk::vmm
