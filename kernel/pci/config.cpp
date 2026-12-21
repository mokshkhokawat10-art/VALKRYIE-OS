// PCI configuration access (ROADMAP 10.1, ARCHITECTURE.md §7): mechanism #1
// through ports 0xCF8/0xCFC, or ECAM through the direct map when ACPI's MCFG
// describes a window (ROADMAP 10.5). Every access is checked before it reaches
// the hardware; a refused one reads all ones, as an absent function does.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/io.hpp"
#include "arch/x86/mmio.hpp"
#include "core/assert.hpp"
#include "memory/phys_map.hpp"
#include "pci/config.hpp"
#include "pci/pci.hpp"
#include "pci_internal.hpp"

namespace valk::pci {

namespace {

constinit Access the_access = Access::kNone;
constinit bool access_chosen = false;
constinit EcamWindow the_ecam = {};
constinit arch::MmioWindow ecam_registers = {};
constinit uint64_t refused_accesses = 0;

// ---- Mechanism #1 ------------------------------------------------------------------------

// The address and data ports form one access: nothing may run between them
// that uses them too, so each access keeps interrupts off.
[[nodiscard]] uint32_t port_read(Address address, uint16_t offset, uint8_t width) {
    const arch::InterruptGuard guard;
    arch::outl(kConfigAddressPort, mechanism1_address(address, offset));
    const auto port = static_cast<uint16_t>(kConfigDataPort + (offset & 3));
    switch (width) {
    case 1:
        return arch::inb(port);
    case 2:
        return arch::inw(port);
    default:
        return arch::inl(kConfigDataPort);
    }
}

void port_write(Address address, uint16_t offset, uint8_t width, uint32_t value) {
    const arch::InterruptGuard guard;
    arch::outl(kConfigAddressPort, mechanism1_address(address, offset));
    const auto port = static_cast<uint16_t>(kConfigDataPort + (offset & 3));
    switch (width) {
    case 1:
        arch::outb(port, static_cast<uint8_t>(value));
        return;
    case 2:
        arch::outw(port, static_cast<uint16_t>(value));
        return;
    default:
        arch::outl(kConfigDataPort, value);
        return;
    }
}

// The classic presence test: CONFIG_ADDRESS keeps a value with bit 31 set
// only where mechanism #1 exists. The old value is put back.
[[nodiscard]] bool mechanism1_present() {
    const arch::InterruptGuard guard;
    const uint32_t saved = arch::inl(kConfigAddressPort);
    arch::outl(kConfigAddressPort, kConfigEnable);
    const uint32_t probe = arch::inl(kConfigAddressPort);
    arch::outl(kConfigAddressPort, saved);
    return probe == kConfigEnable;
}

// ---- ECAM --------------------------------------------------------------------------------

[[nodiscard]] bool ecam_covers(Address address) {
    return address.m_bus >= the_ecam.m_start_bus && address.m_bus <= the_ecam.m_end_bus;
}

[[nodiscard]] uint32_t ecam_read(Address address, uint16_t offset, uint8_t width) {
    const size_t at = static_cast<size_t>(ecam_offset(address, the_ecam.m_start_bus, offset));
    switch (width) {
    case 1:
        return ecam_registers.read8(at);
    case 2:
        return ecam_registers.read16(at);
    default:
        return ecam_registers.read32(at);
    }
}

void ecam_write(Address address, uint16_t offset, uint8_t width, uint32_t value) {
    const size_t at = static_cast<size_t>(ecam_offset(address, the_ecam.m_start_bus, offset));
    switch (width) {
    case 1:
        ecam_registers.write8(at, static_cast<uint8_t>(value));
        return;
    case 2:
        ecam_registers.write16(at, static_cast<uint16_t>(value));
        return;
    default:
        ecam_registers.write32(at, value);
        return;
    }
}

// Maps the window's buses through the direct map. False if it is malformed
// or not reachable there (a window above 4 GiB, ARCHITECTURE.md §4).
[[nodiscard]] bool map_ecam(const EcamWindow& window) {
    if (window.m_segment != 0 || window.m_end_bus < window.m_start_bus) {
        return false;
    }
    const uint64_t first = window.m_base.value() + (uint64_t{window.m_start_bus} << 20);
    const uint64_t size = (uint64_t{window.m_end_bus} - window.m_start_bus + 1) << 20;
    mm::VirtAddr base;
    if (!mm::phys_to_virt(mm::PhysAddr{first}, size, base)) {
        return false;
    }
    the_ecam = window;
    ecam_registers = arch::MmioWindow{base.as_ptr<volatile uint8_t>(), static_cast<size_t>(size)};
    return true;
}

// ---- Both --------------------------------------------------------------------------------

[[nodiscard]] bool check(Address address, uint16_t offset, uint8_t width) {
    if (the_access == Access::kNone || !address.valid() ||
        !access_ok(offset, width, config_space_size()) ||
        (the_access == Access::kEcam && !ecam_covers(address))) {
        ++refused_accesses;
        return false;
    }
    return true;
}

[[nodiscard]] uint32_t read(Address address, uint16_t offset, uint8_t width) {
    if (!check(address, offset, width)) {
        return 0xFFFF'FFFFu;
    }
    return the_access == Access::kEcam ? ecam_read(address, offset, width)
                                       : port_read(address, offset, width);
}

void write(Address address, uint16_t offset, uint8_t width, uint32_t value) {
    if (!check(address, offset, width)) {
        return;
    }
    if (the_access == Access::kEcam) {
        ecam_write(address, offset, width, value);
    } else {
        port_write(address, offset, width, value);
    }
}

}  // namespace

lib::StringView access_name(Access access) {
    switch (access) {
    case Access::kNone:
        return "none";
    case Access::kMechanism1:
        return "mechanism #1 (ports 0xCF8/0xCFC)";
    case Access::kEcam:
        return "ECAM (memory-mapped)";
    }
    return "unknown";
}

Access init_access(const EcamWindow* ecam) {
    VALK_ASSERT(!access_chosen, "pci: init_access() called twice");
    access_chosen = true;
    const bool port_ok = mechanism1_present();
    if (ecam != nullptr && map_ecam(*ecam)) {
        // The window must agree with mechanism #1 where both work: a wrong MCFG
        // would otherwise send every access to memory that is not the bus.
        const Address host{0, 0, 0};
        the_access = Access::kEcam;
        const uint32_t through_ecam = ecam_read(host, kVendorId, 4);
        const bool agrees =
            !port_ok || port_read(host, kVendorId, 4) == through_ecam;
        if (agrees && (through_ecam & 0xFFFF) != kNoVendor) {
            return the_access;
        }
        the_ecam = EcamWindow{};
        ecam_registers = arch::MmioWindow{};
    }
    the_access = port_ok ? Access::kMechanism1 : Access::kNone;
    return the_access;
}

Access access() {
    return the_access;
}

const EcamWindow& ecam_window() {
    return the_ecam;
}

uint16_t config_space_size() {
    return the_access == Access::kEcam ? kExtendedConfigSize : kConfigSize;
}

uint8_t read8(Address address, uint16_t offset) {
    return static_cast<uint8_t>(read(address, offset, 1));
}

uint16_t read16(Address address, uint16_t offset) {
    return static_cast<uint16_t>(read(address, offset, 2));
}

uint32_t read32(Address address, uint16_t offset) {
    return read(address, offset, 4);
}

void write8(Address address, uint16_t offset, uint8_t value) {
    write(address, offset, 1, value);
}

void write16(Address address, uint16_t offset, uint16_t value) {
    write(address, offset, 2, value);
}

void write32(Address address, uint16_t offset, uint32_t value) {
    write(address, offset, 4, value);
}

uint64_t refused_access_count() {
    return refused_accesses;
}

}  // namespace valk::pci
