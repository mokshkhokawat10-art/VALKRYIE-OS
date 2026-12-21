#pragma once

// PCI in the kernel (ROADMAP 10.1-10.3, ARCHITECTURE.md §7): configuration
// access, the enumeration of every bus the firmware configured, and the table
// of the functions found.
//
//   pci::init_access(ecam)   kmain, once: ECAM from ACPI's MCFG, else mechanism #1
//   pci::enumerate()         kmain, once: every function into the table, logged
//   pci::function_count(), pci::function(i)      the table, read-only
//   pci::read32(address, offset), pci::write32(...)   drivers, through the device manager
//
// The table is filled once at boot, with interrupts off, and never changes
// after: entries are stable, and readers need no lock. Configuration accesses
// may come from any context: mechanism #1 needs its two port accesses
// together, so each runs with interrupts off.
//
// Interrupt routing of PCI functions (INTx, MSI, MSI-X: ROADMAP 10.4) is
// pci/interrupts.hpp.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "pci/config.hpp"

namespace valk::pci {

// ---- Configuration access (ROADMAP 10.1) ----------------------------------------------

enum class Access : uint8_t {
    kNone,        // no mechanism answered: no PCI
    kMechanism1,  // ports 0xCF8/0xCFC, 256 bytes per function
    kEcam,        // memory-mapped (PCIe), 4096 bytes per function
};

[[nodiscard]] lib::StringView access_name(Access access);

// An ECAM window, as ACPI's MCFG describes one (segment 0 only).
struct EcamWindow {
    mm::PhysAddr m_base;  // the window's base: bus 0's address, even if m_start_bus > 0
    uint16_t m_segment = 0;
    uint8_t m_start_bus = 0;
    uint8_t m_end_bus = 0;
};

// Chooses the access mechanism, once, with interrupts off. With `ecam` (not
// null): ECAM, if the window is in the direct map and function 00:00.0 reads
// the same through it as through mechanism #1 (when that answers). Otherwise
// mechanism #1 if the host bridge answers its presence test, else kNone.
Access init_access(const EcamWindow* ecam);

[[nodiscard]] Access access();
// The ECAM window in use; meaningful only when access() is kEcam.
[[nodiscard]] const EcamWindow& ecam_window();
// The bytes of configuration space each function has through the mechanism.
[[nodiscard]] uint16_t config_space_size();

// Configuration reads and writes. An access that is not aligned to its width,
// lies outside config_space_size(), names a bus outside the ECAM window, or
// comes without a mechanism, reads all ones and writes nothing; it is counted
// (Stats::m_refused_accesses). Any context.
[[nodiscard]] uint8_t read8(Address address, uint16_t offset);
[[nodiscard]] uint16_t read16(Address address, uint16_t offset);
[[nodiscard]] uint32_t read32(Address address, uint16_t offset);
void write8(Address address, uint16_t offset, uint8_t value);
void write16(Address address, uint16_t offset, uint16_t value);
void write32(Address address, uint16_t offset, uint32_t value);

// ---- The functions found (ROADMAP 10.2, 10.3) ------------------------------------------

inline constexpr size_t kMaxFunctions = 64;
inline constexpr size_t kMaxCapabilities = 12;
inline constexpr uint8_t kNoParent = 0xFF;

struct Bar {
    BarKind m_kind = BarKind::kNone;
    bool m_prefetchable = false;
    uint64_t m_base = 0;  // a bus address; on a PC, the physical address
    uint64_t m_size = 0;
};

struct Capability {
    uint8_t m_id = 0;
    uint8_t m_offset = 0;
};

struct Function {
    Address m_address;
    uint16_t m_vendor = kNoVendor;
    uint16_t m_device = 0;
    uint16_t m_subsystem_vendor = 0;  // type 0 headers only
    uint16_t m_subsystem = 0;
    uint8_t m_class = 0;
    uint8_t m_subclass = 0;
    uint8_t m_prog_if = 0;
    uint8_t m_revision = 0;
    uint8_t m_header_layout = 0;  // HeaderType's value
    bool m_multifunction = false;
    uint16_t m_command = 0;  // as the firmware left it
    uint16_t m_status = 0;
    // Indexed by BAR register: a 64-bit BAR fills its index, and the next one
    // stays kNone. Type 1 headers have two.
    Bar m_bars[kEndpointBarCount];
    uint8_t m_bar_count = 0;
    uint8_t m_interrupt_pin = kInterruptPinNone;
    uint8_t m_interrupt_line = kInterruptLineUnknown;
    // Type 1 headers: the buses behind the bridge.
    uint8_t m_secondary_bus = 0;
    uint8_t m_subordinate_bus = 0;
    // The table index of the bridge in front of its bus, kNoParent on a root bus.
    uint8_t m_parent = kNoParent;
    Capability m_capabilities[kMaxCapabilities];
    uint8_t m_capability_count = 0;
    bool m_capabilities_truncated = false;
    // Offsets of the capabilities the kernel uses, 0 if absent.
    uint8_t m_msi = 0;
    uint8_t m_msix = 0;
    uint8_t m_pcie = 0;
    uint8_t m_power_management = 0;

    [[nodiscard]] constexpr bool is_bridge() const {
        return m_header_layout == static_cast<uint8_t>(HeaderType::kPciBridge);
    }
    [[nodiscard]] constexpr bool has_capability(CapabilityId id) const {
        for (uint8_t i = 0; i < m_capability_count; ++i) {
            if (m_capabilities[i].m_id == static_cast<uint8_t>(id)) {
                return true;
            }
        }
        return false;
    }
};

struct Stats {
    uint32_t m_buses = 0;          // buses scanned
    uint32_t m_functions = 0;      // functions in the table
    uint32_t m_bridges = 0;        // PCI-to-PCI bridges among them
    uint32_t m_dropped = 0;        // functions found beyond kMaxFunctions
    uint32_t m_unconfigured_bridges = 0;  // bridges the firmware gave no bus number
    uint64_t m_refused_accesses = 0;      // configuration accesses refused (above)
};

// Scans every bus reachable from the host bridges: bus 0, or with a
// multi-function host bridge one root bus per function, then the secondary
// bus of each bridge the firmware configured (no bus is renumbered), each bus
// once. Each function's header, BARs (sized with the function's decoding off,
// interrupts off, and the values restored) and capability list go into the
// table, and one log line or more describe it. Once, from kmain, after
// init_access(), with interrupts off.
void enumerate();

[[nodiscard]] bool enumerated();
[[nodiscard]] size_t function_count();
// Precondition: index < function_count().
[[nodiscard]] const Function& function(size_t index);
// The table index of the function at `address`, or -1.
[[nodiscard]] int32_t find(Address address);
[[nodiscard]] Stats stats();

// The best name for the function: its model, else its class.
[[nodiscard]] lib::StringView display_name(const Function& function);

}  // namespace valk::pci
