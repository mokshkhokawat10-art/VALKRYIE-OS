#pragma once

// The local APIC and the I/O APICs (ROADMAP 10.4, ARCHITECTURE.md §5).
//
// The 8259 PICs stay the kernel's interrupt controller for the ISA and PCI
// lines (ROADMAP 2.7). The bootstrap processor's local APIC is switched on
// only so that it accepts message-signalled interrupts (MSI, MSI-X: a PCI
// function writes a vector to the APIC's address window): virtual-wire mode,
// LINT0 delivering the PICs' interrupts as ExtINT exactly as before, LINT1 the
// NMI, every other local source (timer, thermal, performance, error) masked.
// An I/O APIC, found in ACPI's MADT (ROADMAP 10.5), is described, not used:
// moving the lines to it would change every driver's interrupt path.
//
//   apic::init(madt_address)   kmain, once, after idt::init(), interrupts off
//   apic::end_of_interrupt()   the MSI dispatcher, after each MSI
//
// Without a local APIC (CPUID), with it disabled by the firmware (IA32_APIC_BASE
// bit 11 clear) or outside the direct map, init() reports why and the kernel
// runs as before: no MSI, PCI functions fall back to INTx.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::apic {

// The vector the local APIC raises for a spurious interrupt: never
// acknowledged (Intel SDM Vol. 3, 11.9). Bits 0-3 are ones, as older APICs need.
inline constexpr uint8_t kSpuriousVector = 0xFF;

enum class Status : uint8_t {
    kOk,
    kNoApic,            // CPUID.1:EDX.APIC clear
    kDisabled,          // IA32_APIC_BASE.EN clear: the firmware turned it off
    kNotMapped,         // its registers lie outside the direct map
};

[[nodiscard]] lib::StringView status_name(Status status);

struct Info {
    bool m_present = false;   // the CPU has a local APIC
    bool m_enabled = false;   // init() switched it on
    bool m_x2apic = false;    // in x2APIC mode: registers through MSRs
    bool m_bsp = false;       // IA32_APIC_BASE says this is the bootstrap processor
    uint64_t m_base = 0;      // the registers' physical address (IA32_APIC_BASE)
    uint64_t m_madt_base = 0; // what ACPI's MADT said, 0 if nothing
    uint32_t m_id = 0;
    uint8_t m_version = 0;
    uint8_t m_lvt_entries = 0;
    uint32_t m_lint0 = 0;     // the LVT entries as programmed
    uint32_t m_lint1 = 0;
    uint64_t m_spurious = 0;  // spurious interrupts seen
};

// Switches the local APIC on in virtual-wire mode (above). `madt_address` is
// the local APIC address from ACPI's MADT, 0 without one: recorded and
// compared, the MSR's address is the one used. Once, with interrupts off.
Status init(uint64_t madt_address);

// True once init() has switched the APIC on.
[[nodiscard]] bool ready();
[[nodiscard]] Info info();

// Signals the end of the interrupt being served. Precondition: ready().
void end_of_interrupt();

// The vector kSpuriousVector arrived (interrupt dispatcher). No EOI.
void count_spurious();

// ---- I/O APICs (described only) --------------------------------------------------------

struct IoApicInfo {
    uint8_t m_id = 0;              // its APIC ID register
    uint8_t m_version = 0;
    uint8_t m_redirection_entries = 0;  // inputs
};

// Reads an I/O APIC's identification and version registers at physical
// `address` (from the MADT). False if it is outside the direct map or answers
// with all ones (nothing there). Changes nothing on the I/O APIC.
[[nodiscard]] bool probe_io_apic(uint64_t address, IoApicInfo& out);

}  // namespace valk::apic
