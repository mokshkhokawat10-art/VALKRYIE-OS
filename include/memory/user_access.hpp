#pragma once

// Access to a process's user memory from the kernel (ROADMAP 8.5A,
// ARCHITECTURE.md §9): how a system call reads a buffer a ring-3 program
// passes in and writes a result back. The kernel never dereferences a user
// pointer. Each copy:
//
// - checks the whole range first, without overflow: it must lie in
//   [mm::kUserBase, mm::kUserEnd), so it can never name kernel memory;
// - then, page by page, walks the space's own page tables and needs every
//   level present and marked user, and writable for a write. Read-only code
//   pages can be read, never written; kernel pages are refused even if mapped;
// - copies through the direct map (mm::phys_to_virt()) to the frame that walk
//   found, with the walk and the copy of each page under one InterruptGuard,
//   so that no other thread can change the mapping between the check and the
//   copy (one CPU).
//
// A page that fails ends the copy with an error and no fault: the bytes before
// it may already be copied. Normal kernel code only, not an interrupt handler.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "memory/address.hpp"
#include "memory/address_space.hpp"
#include "memory/vmm.hpp"

namespace valk::vmm {

// What a user access needs of a page, combined with |. Reading is implied.
inline constexpr uint32_t kUserAccessWrite = 1u << 0;
inline constexpr uint32_t kUserAccessExecute = 1u << 1;

// Whether `walk` ends at a page that ring 3 may use for `access`: every level
// present and marked user, writable at every level for kUserAccessWrite, and
// no NX at any level for kUserAccessExecute.
[[nodiscard]] bool allows_user_access(const Translation& walk, uint32_t access);

// Whether every page of [start, start + size) in `space` allows `access`.
// kWrongRegion if the range leaves the user region or wraps, kNotMapped if a
// page is not mapped, kBadPermissions if one does not allow `access`. A size
// of 0 checks nothing and is kOk.
[[nodiscard]] Status check_user_range(const AddressSpace& space, mm::VirtAddr start,
                                      uint64_t size, uint32_t access);

// Copies destination.size() bytes from user address `source` in `space` into
// the kernel buffer `destination`. Errors as check_user_range().
[[nodiscard]] Status copy_from_user(const AddressSpace& space, mm::VirtAddr source,
                                    lib::Span<uint8_t> destination);

// Copies the NUL-terminated string at user address `source` in `space` into
// `destination`, its NUL included, never reading a page past the one that
// holds the NUL (ROADMAP 9.6). `length` is the string's length without the NUL,
// or destination.size() if no NUL was found in as many bytes: then the string
// is too long and `destination` holds only its start. Errors as
// check_user_range().
[[nodiscard]] Status copy_string_from_user(const AddressSpace& space, mm::VirtAddr source,
                                           lib::Span<char> destination, size_t& length);

// Copies the kernel bytes `source` to user address `destination` in `space`,
// which must be writable there. Errors as check_user_range().
[[nodiscard]] Status copy_to_user(const AddressSpace& space, mm::VirtAddr destination,
                                  lib::Span<const uint8_t> source);

}  // namespace valk::vmm
