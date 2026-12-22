#pragma once

// Memory-mapped device registers (ROADMAP 10.1, CLAUDE.md rule 6): the only way
// the kernel touches MMIO. Every access is one volatile load or store of exactly
// the register's width, so the compiler neither merges, splits nor drops it.
//
// An MmioWindow is a mapped register block with its size: the local APIC's
// page, an I/O APIC, the HPET, a PCI memory BAR, the PCI ECAM window. An access
// outside it is a broken invariant and panics: a driver computes register
// offsets from constants, so a wrong one is a bug, never a device's doing. Core
// code maps the block (phys_to_virt(), ARCHITECTURE.md §4, §7) and hands the
// window to the driver, which never sees a physical address it could cast.
//
// Caching: the direct map uses write-back page attributes; on a PC the
// firmware's MTRRs make the device ranges below 4 GiB uncacheable, which takes
// precedence, and QEMU does not cache device memory at all (ARCHITECTURE.md §7).

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"

namespace valk::arch {

class MmioWindow {
public:
    constexpr MmioWindow() = default;
    constexpr MmioWindow(volatile uint8_t* base, size_t size) : m_base(base), m_size(size) {}

    [[nodiscard]] constexpr bool valid() const { return m_base != nullptr && m_size != 0; }
    [[nodiscard]] constexpr size_t size() const { return m_size; }

    // Whether `width` bytes at `offset` lie inside the window and are aligned to
    // their width, as device registers are.
    [[nodiscard]] constexpr bool contains(size_t offset, size_t width) const {
        return valid() && width != 0 && offset <= m_size && width <= m_size - offset &&
               (offset & (width - 1)) == 0;
    }

    // The `size` bytes at `offset` as a window of their own (a VirtIO structure
    // inside its BAR, an AHCI port's registers: ROADMAP 11.2, 11.8). An
    // invalid window if they do not lie inside this one.
    [[nodiscard]] MmioWindow subwindow(size_t offset, size_t size) const {
        if (!valid() || size == 0 || offset > m_size || size > m_size - offset) {
            return MmioWindow{};
        }
        return MmioWindow{m_base + offset, size};
    }

    [[nodiscard]] uint8_t read8(size_t offset) const {
        return *reinterpret_cast<volatile uint8_t*>(at(offset, 1));
    }
    [[nodiscard]] uint16_t read16(size_t offset) const {
        return *reinterpret_cast<volatile uint16_t*>(at(offset, 2));
    }
    [[nodiscard]] uint32_t read32(size_t offset) const {
        return *reinterpret_cast<volatile uint32_t*>(at(offset, 4));
    }
    // One 64-bit load: for registers the device defines as 64 bits wide (HPET).
    [[nodiscard]] uint64_t read64(size_t offset) const {
        return *reinterpret_cast<volatile uint64_t*>(at(offset, 8));
    }

    void write8(size_t offset, uint8_t value) const {
        *reinterpret_cast<volatile uint8_t*>(at(offset, 1)) = value;
    }
    void write16(size_t offset, uint16_t value) const {
        *reinterpret_cast<volatile uint16_t*>(at(offset, 2)) = value;
    }
    void write32(size_t offset, uint32_t value) const {
        *reinterpret_cast<volatile uint32_t*>(at(offset, 4)) = value;
    }
    void write64(size_t offset, uint64_t value) const {
        *reinterpret_cast<volatile uint64_t*>(at(offset, 8)) = value;
    }

private:
    [[nodiscard]] volatile uint8_t* at(size_t offset, size_t width) const {
        VALK_ASSERT(contains(offset, width), "mmio: access outside its register window");
        return m_base + offset;
    }

    volatile uint8_t* m_base = nullptr;
    size_t m_size = 0;
};

}  // namespace valk::arch
