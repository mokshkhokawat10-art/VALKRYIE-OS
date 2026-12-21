#pragma once

// ACPI power management (ROADMAP 10.6, ARCHITECTURE.md §7): the FADT's fixed
// hardware, without an AML interpreter.
//
//   acpi::power::init()                kmain, after acpi::init() and irq::init(),
//                                      interrupts off
//   acpi::power::start_event_thread()  kmain, after sched::init()
//   acpi::power::power_off()           sys::shutdown(): S5 (soft off)
//   acpi::power::reset()               sys::reboot(): the FADT's reset register
//
// What it does:
// - ACPI mode. If SCI_EN is clear, it writes ACPI_ENABLE to the SMI command
//   port and waits (at most kAcpiEnableWaitMs) for SCI_EN.
// - Sleep states. \_S0-\_S5 are looked up in the DSDT and the SSDTs
//   (acpi/aml.hpp); S5's SLP_TYPa/b power the machine off. No other state is
//   entered: S1-S4 need the firmware's AML methods (_PTS, _WAK) run.
// - Events. Every general-purpose event (GPE) is disabled: their handlers are
//   AML methods. Of the fixed events only the power button is enabled, where
//   the FADT says the button is fixed hardware. The SCI (the FADT's SCI_INT,
//   an ISA IRQ on the PICs) is a shared IRQ handler: it clears what it finds
//   and wakes the "acpi" kernel thread, which runs the power-button handler
//   that kmain registered (normal kernel code: it may sync the disks and power
//   off). An enabled event found raised that the kernel does not handle is
//   cleared and disabled, so a level-triggered SCI cannot storm.
// - The PM timer (3.579545 MHz, 24 or 32 bits) is readable for measurements.
// Hardware-reduced ACPI (no fixed hardware) and register blocks outside I/O
// space are reported and left alone.

#include <stddef.h>
#include <stdint.h>

#include "acpi/aml.hpp"
#include "acpi/tables.hpp"
#include "lib/string_view.hpp"

namespace valk::acpi::power {

inline constexpr uint32_t kPmTimerHz = 3'579'545;
inline constexpr uint64_t kAcpiEnableWaitMs = 300;

struct Info {
    bool m_available = false;          // PM1a control is usable: power-off can work
    bool m_hardware_reduced = false;
    bool m_acpi_mode = false;          // SCI_EN is set
    bool m_enabled_by_kernel = false;  // init() switched to ACPI mode through the SMI port
    bool m_sleep_states[6] = {};       // \_S0-\_S5 found
    SleepType m_s5;                    // valid if m_sleep_states[5]
    uint16_t m_pm1a_event = 0;         // I/O ports; 0 if absent
    uint16_t m_pm1b_event = 0;
    uint16_t m_pm1a_control = 0;
    uint16_t m_pm1b_control = 0;
    uint8_t m_pm1_event_length = 0;
    uint16_t m_pm_timer = 0;
    bool m_pm_timer_32bit = false;
    uint16_t m_gpe0 = 0;
    uint8_t m_gpe0_length = 0;
    uint16_t m_gpe1 = 0;
    uint8_t m_gpe1_length = 0;
    bool m_reset_register = false;
    GenericAddress m_reset;
    uint8_t m_reset_value = 0;
    uint8_t m_sci_irq = 0xFF;          // the PIC line; 0xFF if none
    bool m_sci_handled = false;        // the SCI handler is on its line
    bool m_power_button = false;       // the fixed power button is enabled
    uint64_t m_sci_count = 0;          // SCIs taken
    uint64_t m_power_button_presses = 0;
    uint64_t m_other_fixed_events = 0; // cleared and disabled, not handled
    uint64_t m_gpes_disabled = 0;      // GPEs found raised and disabled
};

// Sets up the fixed hardware (above) from the FADT. kNotFound without one.
// Once, with interrupts off.
Status init();

// A copy of the state and the counters.
[[nodiscard]] Info info();

// Enters S5 through PM1a (and PM1b) control. Returns only if the machine is
// still on a moment later, or if S5 is not available. Interrupts off.
void power_off();

// Writes the FADT's reset value to its reset register (I/O, memory or PCI
// configuration space). Returns only if the machine is still on a moment
// later, or if there is no reset register. Interrupts off.
void reset();

// The PM timer's count; 0 without one.
[[nodiscard]] uint32_t pm_timer();

// What a press of the power button does: `handler` runs in the "acpi" thread.
// Without one a press is only counted. Normal kernel code.
using PowerButtonHandler = void (*)();
void set_power_button_handler(PowerButtonHandler handler);

// Starts the "acpi" kernel thread that runs the handler. After sched::init();
// false without memory for the thread, or with no SCI to wait for.
[[nodiscard]] bool start_event_thread();

}  // namespace valk::acpi::power
