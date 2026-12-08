// Compile-time tests for include/memory/address.hpp and include/memory/phys_map.hpp
// (ROADMAP 1.4b). Every check is a static_assert. The file is compiled, never
// linked or run, with Day 1's 32-bit flags (make check-i686) and with the
// kernel's x86_64 flags (make check-x86_64), so every check holds in both modes.
// <type_traits> is not available in the kernel (CLAUDE.md), so type properties
// use GCC's built-in traits and C++20 concepts.

#include <stdint.h>

#include "memory/address.hpp"
#include "memory/phys_map.hpp"

namespace {

using valk::mm::kPhysMapLimit;
using valk::mm::kPhysMapOffset;
using valk::mm::PhysAddr;
using valk::mm::VirtAddr;

constexpr uint64_t kFourGiB = uint64_t{1} << 32;

// ---- Width --------------------------------------------------------------------

static_assert(sizeof(PhysAddr) == 8);
static_assert(sizeof(VirtAddr) == sizeof(void*) && sizeof(VirtAddr) == sizeof(uintptr_t));
static_assert(__is_trivially_copyable(PhysAddr) && __is_trivially_copyable(VirtAddr));
static_assert(PhysAddr{}.value() == 0 && VirtAddr{}.value() == 0);
static_assert(PhysAddr{kFourGiB}.value() == kFourGiB);  // above 32 bits in both modes
static_assert(PhysAddr{UINT64_MAX}.value() == UINT64_MAX);
static_assert(VirtAddr{UINTPTR_MAX}.value() == UINTPTR_MAX);

// ---- Conversions: explicit construction only; the two kinds never mix -----------

template <typename A, typename B>
concept EqualityComparable = requires(A a, B b) { a == b; };
template <typename A, typename B>
concept LessThanComparable = requires(A a, B b) { a < b; };
template <typename A, typename B>
concept Addable = requires(A a, B b) { a + b; };

static_assert(__is_constructible(PhysAddr, uint64_t) && __is_constructible(VirtAddr, uintptr_t));
static_assert(!__is_convertible(uint64_t, PhysAddr) && !__is_convertible(uint32_t, PhysAddr));
static_assert(!__is_convertible(uintptr_t, VirtAddr));
static_assert(!__is_convertible(PhysAddr, uint64_t) && !__is_convertible(VirtAddr, uintptr_t));
static_assert(!__is_assignable(PhysAddr&, uint64_t) && !__is_assignable(VirtAddr&, uintptr_t));
static_assert(!__is_constructible(PhysAddr, VirtAddr) && !__is_constructible(VirtAddr, PhysAddr));
static_assert(!__is_convertible(PhysAddr, VirtAddr) && !__is_convertible(VirtAddr, PhysAddr));
static_assert(!__is_assignable(PhysAddr&, VirtAddr) && !__is_assignable(VirtAddr&, PhysAddr));
static_assert(!__is_constructible(PhysAddr, const void*));
static_assert(!__is_constructible(VirtAddr, const void*));
static_assert(EqualityComparable<PhysAddr, PhysAddr> && EqualityComparable<VirtAddr, VirtAddr>);
static_assert(!EqualityComparable<PhysAddr, VirtAddr> && !EqualityComparable<PhysAddr, uint64_t>);
static_assert(!LessThanComparable<PhysAddr, VirtAddr> && !LessThanComparable<VirtAddr, uintptr_t>);
static_assert(Addable<PhysAddr, uint64_t>);
static_assert(!Addable<PhysAddr, PhysAddr>);  // the sum of two addresses means nothing
static_assert(!Addable<VirtAddr, uintptr_t>);  // not needed yet

// ---- Comparison ---------------------------------------------------------------

static_assert(PhysAddr{0x1000} == PhysAddr{0x1000} && PhysAddr{0x1000} != PhysAddr{0x2000});
static_assert(PhysAddr{0x1000} < PhysAddr{0x2000} && !(PhysAddr{0x2000} < PhysAddr{0x1000}));
static_assert(!(PhysAddr{0x1000} < PhysAddr{0x1000}));
static_assert(PhysAddr{0x1000} <= PhysAddr{0x1000} && !(PhysAddr{0x2000} <= PhysAddr{0x1000}));
static_assert(PhysAddr{0x2000} > PhysAddr{0x1000} && !(PhysAddr{0x1000} > PhysAddr{0x1000}));
static_assert(PhysAddr{0x2000} >= PhysAddr{0x2000} && !(PhysAddr{0x1000} >= PhysAddr{0x2000}));
// All 64 bits take part: addresses that differ only above bit 31 are distinct.
static_assert(PhysAddr{kFourGiB + 0x1000} != PhysAddr{0x1000});
static_assert(PhysAddr{0xFFFF'FFFF} < PhysAddr{kFourGiB});

static_assert(VirtAddr{0x1000} == VirtAddr{0x1000} && VirtAddr{0x1000} != VirtAddr{0x2000});
static_assert(VirtAddr{0x1000} < VirtAddr{0x2000} && !(VirtAddr{0x1000} < VirtAddr{0x1000}));
static_assert(VirtAddr{0x1000} <= VirtAddr{0x1000} && !(VirtAddr{0x2000} <= VirtAddr{0x1000}));
static_assert(VirtAddr{0x2000} > VirtAddr{0x1000} && !(VirtAddr{0x1000} > VirtAddr{0x1000}));
static_assert(VirtAddr{0x2000} >= VirtAddr{0x2000} && !(VirtAddr{0x1000} >= VirtAddr{0x2000}));

// ---- PhysAddr + offset ----------------------------------------------------------

static_assert(PhysAddr{0x100000} + 0 == PhysAddr{0x100000});
static_assert(PhysAddr{0xB8000} + 0xFA0 == PhysAddr{0xB8FA0});
static_assert(PhysAddr{0xFFFF'F000} + 0x1000 == PhysAddr{kFourGiB});  // carries past bit 31
static_assert(PhysAddr{UINT64_MAX} + 1 == PhysAddr{0});  // unchecked: wraps like uint64_t

// ---- VirtAddr::as_ptr ------------------------------------------------------------
// A reinterpret_cast cannot run in a constant expression; check the result type.

static_assert(__is_same(decltype(VirtAddr{}.as_ptr<volatile uint16_t>()), volatile uint16_t*));
static_assert(__is_same(decltype(VirtAddr{}.as_ptr<const uint8_t>()), const uint8_t*));

// ---- phys_to_virt -----------------------------------------------------------------

// Written to `out` before every call: a rejected range must leave it unchanged.
constexpr uintptr_t kUntouched = 0xDEAD'BEEF;

struct Translation {
    bool m_ok;
    uintptr_t m_virt;
};

constexpr Translation translate(uint64_t base, uint64_t length) {
    VirtAddr out{kUntouched};
    const bool ok = valk::mm::phys_to_virt(PhysAddr{base}, length, out);
    return {ok, out.value()};
}

// [base, base + length) is accepted, and base maps to kPhysMapOffset + base.
constexpr bool maps(uint64_t base, uint64_t length) {
    const Translation t = translate(base, length);
    return t.m_ok && t.m_virt == kPhysMapOffset + static_cast<uintptr_t>(base);
}

// [base, base + length) is rejected, and `out` keeps its previous value.
constexpr bool rejects(uint64_t base, uint64_t length) {
    const Translation t = translate(base, length);
    return !t.m_ok && t.m_virt == kUntouched;
}

// The mapping each mode must use (ARCHITECTURE.md §4, §12). x86_64 (the kernel
// since ROADMAP X.2): physical 0-1 GiB at the kernel's link base, the higher-half
// part of the boot mapping (boot/entry32.asm, linker/kernel.ld). i686 (Day 1's
// paging-off kernel, compiled by check-i686 only): the identity below 4 GiB.
// The expected addresses are uintptr_t, like the values they are compared with;
// on i686 the 64-bit constants sit only in the branch of ?: that is not taken.
// Every case after this block is written against the constants and holds in
// both modes.
constexpr bool kX86_64 = sizeof(void*) == 8;
constexpr uint64_t kOneGiB = uint64_t{1} << 30;
constexpr uintptr_t kExpectedOffset =
    kX86_64 ? static_cast<uintptr_t>(0xFFFF'FFFF'8000'0000) : uintptr_t{0};
constexpr uint64_t kExpectedLimit = kX86_64 ? kOneGiB : kFourGiB;
static_assert(kPhysMapOffset == kExpectedOffset);
static_assert(kPhysMapLimit == kExpectedLimit);

// The last mapped byte's virtual address does not wrap past the top of the
// address space (x86_64: 0xFFFFFFFFBFFFFFFF).
static_assert(kPhysMapLimit - 1 <= UINTPTR_MAX - kPhysMapOffset);

// The VGA text buffer translates to the address the boot log's vga: line prints.
constexpr uintptr_t kVgaVirt =
    kX86_64 ? static_cast<uintptr_t>(0xFFFF'FFFF'800B'8000) : uintptr_t{0xB8000};
static_assert(translate(0xB8000, 4000).m_ok && translate(0xB8000, 4000).m_virt == kVgaVirt);

// The 1 GiB boundary: outside the x86_64 boot mapping, inside Day 1's identity.
static_assert(kX86_64 ? rejects(kOneGiB, 0x1000) : maps(kOneGiB, 0x1000));
static_assert(kX86_64 ? rejects(kOneGiB - 0x1000, 0x1001) : maps(kOneGiB - 0x1000, 0x1001));

// Accepted ranges.
static_assert(maps(1, 1));                            // lowest translatable address
static_assert(maps(0x1000, 0x1000));                  // the page after page 0
static_assert(maps(0xB8000, 80 * 25 * 2));            // VGA text buffer (ROADMAP 1.6)
static_assert(maps(0x100000, 1));                     // kernel load address
static_assert(maps(kPhysMapLimit - 1, 1));            // last mapped byte
static_assert(maps(kPhysMapLimit - 0x1000, 0x1000));  // ends exactly at the limit
static_assert(maps(1, kPhysMapLimit - 1));            // the largest range

// Empty ranges, wherever they start.
static_assert(rejects(0x100000, 0));
static_assert(rejects(kPhysMapLimit - 1, 0));
static_assert(rejects(0, 0));

// Ranges that start at physical address 0.
static_assert(rejects(0, 1));
static_assert(rejects(0, 0x1000));
static_assert(rejects(0, kPhysMapLimit));

// Ranges that start at or above the limit.
static_assert(rejects(kPhysMapLimit, 1));
static_assert(rejects(kPhysMapLimit + 0x1000, 0x1000));
static_assert(rejects(UINT64_MAX, 1));

// Above 4 GiB with harmless-looking low 32 bits: truncating the base (or the
// length) to 32 bits before the check would accept these on i686.
static_assert(rejects(kFourGiB + 0xB8000, 4000));
static_assert(rejects(0x100000, kFourGiB + 1));

// Ranges that start below the limit and cross it.
static_assert(rejects(kPhysMapLimit - 1, 2));
static_assert(rejects(kPhysMapLimit - 0x1000, 0x1001));
static_assert(rejects(1, kPhysMapLimit));  // one byte too long
static_assert(rejects(0x100000, UINT64_MAX));

// base + length wraps past 2^64 to a small number; a naive
// `base + length <= limit` check would accept these.
static_assert(rejects(0x1000, UINT64_MAX - 0xFFF));  // sum wraps to 0
static_assert(rejects(0x2000, UINT64_MAX));          // sum wraps to 0x1FFF
static_assert(rejects(kPhysMapLimit - 1, UINT64_MAX));

}  // namespace
