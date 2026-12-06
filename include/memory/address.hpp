#pragma once

// Physical and virtual addresses as distinct types. Neither is built implicitly
// from an integer, converts back to one implicitly, or converts to the other.
// Why PhysAddr is 64 bits wide in both modes, and why neither type belongs in a
// hardware or boot-protocol layout: ARCHITECTURE.md §4.
//
// Arithmetic is unchecked, like the underlying integers; phys_to_virt()
// (memory/phys_map.hpp) checks ranges. There is no operator<=>: it needs
// <compare>, which the kernel does not include (CLAUDE.md).

#include <stdint.h>

namespace valk::mm {

class PhysAddr {
public:
    constexpr PhysAddr() = default;
    constexpr explicit PhysAddr(uint64_t value) : m_value(value) {}

    [[nodiscard]] constexpr uint64_t value() const { return m_value; }

    // The address `offset` bytes higher. Wraps at 2^64 like uint64_t.
    [[nodiscard]] constexpr PhysAddr operator+(uint64_t offset) const {
        return PhysAddr{m_value + offset};
    }

    friend constexpr bool operator==(const PhysAddr&, const PhysAddr&) = default;
    friend constexpr bool operator<(PhysAddr a, PhysAddr b) { return a.m_value < b.m_value; }
    friend constexpr bool operator<=(PhysAddr a, PhysAddr b) { return a.m_value <= b.m_value; }
    friend constexpr bool operator>(PhysAddr a, PhysAddr b) { return a.m_value > b.m_value; }
    friend constexpr bool operator>=(PhysAddr a, PhysAddr b) { return a.m_value >= b.m_value; }

private:
    uint64_t m_value = 0;
};

class VirtAddr {
public:
    constexpr VirtAddr() = default;
    constexpr explicit VirtAddr(uintptr_t value) : m_value(value) {}

    [[nodiscard]] constexpr uintptr_t value() const { return m_value; }

    // The address as a pointer to T (volatile T for MMIO). Integer-to-pointer
    // casts are allowed only in the memory module and arch code (CLAUDE.md
    // rule 6); other code gets its pointers here, from a VirtAddr that
    // phys_to_virt() produced.
    template <typename T>
    [[nodiscard]] T* as_ptr() const {
        return reinterpret_cast<T*>(m_value);
    }

    friend constexpr bool operator==(const VirtAddr&, const VirtAddr&) = default;
    friend constexpr bool operator<(VirtAddr a, VirtAddr b) { return a.m_value < b.m_value; }
    friend constexpr bool operator<=(VirtAddr a, VirtAddr b) { return a.m_value <= b.m_value; }
    friend constexpr bool operator>(VirtAddr a, VirtAddr b) { return a.m_value > b.m_value; }
    friend constexpr bool operator>=(VirtAddr a, VirtAddr b) { return a.m_value >= b.m_value; }

private:
    uintptr_t m_value = 0;
};

static_assert(sizeof(PhysAddr) == 8, "PhysAddr is 64 bits wide in both modes");
static_assert(sizeof(VirtAddr) == sizeof(void*), "VirtAddr is pointer-sized");

}  // namespace valk::mm
