#pragma once

// Interrupts of PCI functions (ROADMAP 10.4, ARCHITECTURE.md §5, §7): which
// interrupt a function gets and how it is delivered.
//
//   pci::InterruptRoute route;
//   if (pci::request_interrupt(index, &on_irq, &device, "edu0", pci::InterruptMode::kMsiX,
//                              route) == pci::InterruptStatus::kOk) { ... }
//   pci::release_interrupt(index);
//
// Three ways, the best first:
// - MSI-X: entry 0 of the function's table (in one of its memory BARs) gets an
//   MSI vector's message; the table is reached through mm::map_mmio() (the
//   direct map below 4 GiB, an uncached mapping above: ROADMAP 11.1).
// - MSI: one vector (multiple-message enable 0).
// - INTx: the function's pin, on the PIC line the firmware routed it to and
//   wrote into its interrupt line register (its PIRQ router set up for the
//   PICs). The kernel interprets no AML, so ACPI's _PRT is not consulted; the
//   firmware's routing is the one the PICs use anyway. The line is shared
//   (irq::register_shared_handler()) with any other function on it; a function
//   whose status register shows no interrupt pending is skipped.
// MSI and MSI-X need the local APIC (msi::available()) and bus mastering: the
// message is a memory write by the function, so request_interrupt() turns the
// function's bus-master bit on for them. Either one disables INTx at the
// function (command bit 10).
//
// The handler runs in interrupt context, as an IRQ handler does (irq.hpp): it
// must clear its device's condition before it returns (a level-triggered INTx
// line would fire again).

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "pci/pci.hpp"

namespace valk::pci {

enum class InterruptMode : uint8_t {
    kNone,
    kIntx,
    kMsi,
    kMsiX,
};

[[nodiscard]] lib::StringView interrupt_mode_name(InterruptMode mode);

struct InterruptRoute {
    InterruptMode m_mode = InterruptMode::kNone;
    uint8_t m_pin = kInterruptPinNone;   // INTx: 1-4 for INTA#-INTD#
    uint8_t m_irq = kInterruptLineUnknown;  // INTx: the PIC line
    uint8_t m_vector = 0;                // the CPU vector it raises
};

// Where the function's INTx goes in PIC mode: its routed line, or kNone if it
// has no pin or the firmware routed none (line above 15).
[[nodiscard]] InterruptRoute legacy_route(const Function& function);

enum class InterruptStatus : uint8_t {
    kOk,
    kNoSuchFunction,
    kInvalidHandler,
    kBusy,            // the function has an interrupt already
    kNoRoute,         // no usable MSI or MSI-X, and no routed INTx
    kLineUnavailable, // INTx: the line has an exclusive handler or is full
};

[[nodiscard]] lib::StringView interrupt_status_name(InterruptStatus status);

using InterruptHandler = void (*)(void* context);

// Gives function `index` an interrupt for `handler`, called with `context`: the
// first of MSI-X, MSI and INTx (above) that the function and the machine
// support, starting from `best` (kMsiX: any of them; kMsi: MSI or INTx; kIntx:
// INTx only). `owner` names the vector (msi::VectorInfo). On kOk `out` tells
// which, and the interrupt is live. Normal kernel code, not interrupt context.
[[nodiscard]] InterruptStatus request_interrupt(size_t index, InterruptHandler handler,
                                                void* context, lib::StringView owner,
                                                InterruptMode best, InterruptRoute& out);

// Undoes request_interrupt(): MSI or MSI-X off at the function and the vector
// freed, or INTx disabled at the function and its share of the line removed (the
// line is masked with the last one). Nothing if the function has none.
void release_interrupt(size_t index);

// Whether request_interrupt() may hand out MSI and MSI-X (default: yes). Off,
// every function gets INTx: the kernel command line's "nomsi", for machines
// whose MSI misbehaves and to exercise the INTx path. Before any request.
void set_message_interrupts_allowed(bool allowed);
[[nodiscard]] bool message_interrupts_allowed();

struct InterruptUse {
    InterruptRoute m_route;  // kNone: no interrupt assigned
    uint64_t m_count = 0;    // interrupts given to its handler since assigned
};

[[nodiscard]] InterruptUse interrupt_use(size_t index);

}  // namespace valk::pci
