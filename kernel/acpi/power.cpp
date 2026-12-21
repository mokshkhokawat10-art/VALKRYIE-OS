// ACPI fixed hardware: ACPI mode, S5, reset, the PM timer, the SCI and the
// power button (ROADMAP 10.6, include/acpi/power.hpp). Register layouts: ACPI
// 6.5, 4.8 (fixed hardware registers): PM1 status and enable (4.8.3.1), PM1
// control (4.8.3.2), the GPE blocks (4.8.4.1), sleep (7.4.2).

#include "acpi/power.hpp"

#include <stddef.h>
#include <stdint.h>

#include "acpi/acpi.hpp"
#include "acpi/aml.hpp"
#include "acpi/tables.hpp"
#include "arch/x86/cpu.hpp"
#include "arch/x86/io.hpp"
#include "arch/x86/mmio.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "drivers/pit.hpp"
#include "interrupts/irq.hpp"
#include "memory/address.hpp"
#include "memory/phys_map.hpp"
#include "pci/pci.hpp"
#include "process/scheduler.hpp"

namespace valk::acpi::power {

namespace {

// PM1 status and enable bits.
constexpr uint16_t kPm1Timer = 1u << 0;
constexpr uint16_t kPm1BusMaster = 1u << 4;
constexpr uint16_t kPm1Global = 1u << 5;
constexpr uint16_t kPm1PowerButton = 1u << 8;
constexpr uint16_t kPm1SleepButton = 1u << 9;
constexpr uint16_t kPm1Rtc = 1u << 10;
constexpr uint16_t kPm1Wake = 1u << 15;
// The fixed events the enable register has (BM_STS and WAK_STS have no enable bit).
constexpr uint16_t kPm1EnableMask = kPm1Timer | kPm1Global | kPm1PowerButton | kPm1SleepButton |
                                    kPm1Rtc;
constexpr uint16_t kPm1StatusMask = kPm1EnableMask | kPm1BusMaster | kPm1Wake;

// PM1 control.
constexpr uint16_t kPm1ControlSciEnable = 1u << 0;
constexpr uint16_t kPm1ControlSleepTypeShift = 10;
constexpr uint16_t kPm1ControlSleepTypeMask = 0x7u << kPm1ControlSleepTypeShift;
constexpr uint16_t kPm1ControlSleepEnable = 1u << 13;

constexpr uint32_t kPmTimer24BitMask = 0x00FF'FFFFu;
constexpr uint32_t kSettleDelay = 20'000;  // io_wait() calls, about 20 ms

constinit Info the_info = {};
constinit bool initialized = false;
constinit PowerButtonHandler button_handler = nullptr;
constinit sched::WaitQueue event_queue = {};
constinit bool button_pending = false;

void settle() {
    for (uint32_t i = 0; i < kSettleDelay; ++i) {
        arch::io_wait();
    }
}

// A register block's port, if it is in I/O space and fits a port number.
[[nodiscard]] uint16_t io_port(const GenericAddress& block) {
    if (!block.present() || !block.is_io() || block.m_address > 0xFFFF) {
        return 0;
    }
    return static_cast<uint16_t>(block.m_address);
}

// PM1 status is the first half of the event block, enable the second.
[[nodiscard]] uint16_t pm1_status_port(uint16_t event_block) {
    return event_block;
}

[[nodiscard]] uint16_t pm1_enable_port(uint16_t event_block) {
    return static_cast<uint16_t>(event_block + the_info.m_pm1_event_length / 2);
}

[[nodiscard]] uint16_t read_pm1_status() {
    uint16_t status = arch::inw(pm1_status_port(the_info.m_pm1a_event));
    if (the_info.m_pm1b_event != 0) {
        status |= arch::inw(pm1_status_port(the_info.m_pm1b_event));
    }
    return status;
}

void clear_pm1_status(uint16_t bits) {
    arch::outw(pm1_status_port(the_info.m_pm1a_event), bits);
    if (the_info.m_pm1b_event != 0) {
        arch::outw(pm1_status_port(the_info.m_pm1b_event), bits);
    }
}

void write_pm1_enable(uint16_t bits) {
    arch::outw(pm1_enable_port(the_info.m_pm1a_event), bits);
    if (the_info.m_pm1b_event != 0) {
        arch::outw(pm1_enable_port(the_info.m_pm1b_event), bits);
    }
}

[[nodiscard]] uint16_t read_pm1_enable() {
    return arch::inw(pm1_enable_port(the_info.m_pm1a_event));
}

// Disables and clears every GPE of one block (status first half, enable second
// half, byte registers). With `only_raised`, only those that are raised and
// enabled; returns how many it found so.
uint64_t quiet_gpes(uint16_t block, uint8_t length, bool only_raised) {
    if (block == 0 || length < 2) {
        return 0;
    }
    uint64_t found = 0;
    const uint8_t half = length / 2;
    for (uint8_t i = 0; i < half; ++i) {
        const auto status_port = static_cast<uint16_t>(block + i);
        const auto enable_port = static_cast<uint16_t>(block + half + i);
        if (!only_raised) {
            arch::outb(enable_port, 0);
            arch::outb(status_port, 0xFF);
            continue;
        }
        const uint8_t enabled = arch::inb(enable_port);
        const uint8_t raised = static_cast<uint8_t>(arch::inb(status_port) & enabled);
        if (raised == 0) {
            continue;
        }
        arch::outb(enable_port, static_cast<uint8_t>(enabled & ~raised));
        arch::outb(status_port, raised);
        for (uint8_t bit = 0; bit < 8; ++bit) {
            found += (raised >> bit) & 1;
        }
    }
    return found;
}

// The SCI, in interrupt context (a shared handler on its line).
void sci_handler(void*) {
    const uint16_t enabled = read_pm1_enable();
    const uint16_t raised = static_cast<uint16_t>(read_pm1_status() & enabled & kPm1EnableMask);
    uint64_t gpes = quiet_gpes(the_info.m_gpe0, the_info.m_gpe0_length, true);
    gpes += quiet_gpes(the_info.m_gpe1, the_info.m_gpe1_length, true);
    if (raised == 0 && gpes == 0) {
        return;  // another device's interrupt on a shared line
    }
    ++the_info.m_sci_count;
    the_info.m_gpes_disabled += gpes;
    if ((raised & kPm1PowerButton) != 0) {
        clear_pm1_status(kPm1PowerButton);
        ++the_info.m_power_button_presses;
        button_pending = true;
        sched::wake_all(event_queue);
    }
    const auto other = static_cast<uint16_t>(raised & ~kPm1PowerButton);
    if (other != 0) {
        clear_pm1_status(other);
        write_pm1_enable(static_cast<uint16_t>(enabled & ~other));
        ++the_info.m_other_fixed_events;
    }
}

void event_thread(void*) {
    for (;;) {
        {
            const arch::InterruptGuard guard;
            while (!button_pending) {
                sched::wait(event_queue);
            }
            button_pending = false;
        }
        log::info("acpi: power button pressed");
        if (button_handler != nullptr) {
            button_handler();
        } else {
            log::info("acpi: no power-button action registered; the press is only counted");
        }
    }
}

// Waits for SCI_EN after ACPI_ENABLE, bounded on the PIT's counter.
[[nodiscard]] bool wait_for_acpi_mode() {
    drivers::pit::Stopwatch watch;
    watch.start();
    while (watch.elapsed_us() < kAcpiEnableWaitMs * 1000) {
        if ((arch::inw(the_info.m_pm1a_control) & kPm1ControlSciEnable) != 0) {
            return true;
        }
        arch::io_wait();
    }
    return false;
}

void find_sleep_states() {
    // The DSDT first, then every SSDT; the first definition of a state counts.
    for (size_t instance = 0;; ++instance) {
        const Bytes table = instance == 0 ? find_table("DSDT") : find_table("SSDT", instance - 1);
        if (table.empty()) {
            if (instance == 0) {
                continue;  // no DSDT: the SSDTs may still say something
            }
            break;
        }
        const Bytes aml = table.subspan(kHeaderSize, table.size() - kHeaderSize);
        for (uint8_t state = 0; state <= 5; ++state) {
            SleepType type;
            if (!the_info.m_sleep_states[state] && find_sleep_type(aml, state, type)) {
                the_info.m_sleep_states[state] = true;
                if (state == 5) {
                    the_info.m_s5 = type;
                }
            }
        }
    }
}

void setup_sci(const Fadt& fadt) {
    const uint16_t irq = fadt.m_sci_interrupt;
    if (irq >= 16 || irq == irq::kCascade) {
        log::warn("acpi: SCI on interrupt %u, not a PIC line: no ACPI events", irq);
        return;
    }
    the_info.m_sci_irq = static_cast<uint8_t>(irq);
    const irq::Status registered =
        irq::register_shared_handler(the_info.m_sci_irq, &sci_handler, nullptr);
    if (registered != irq::Status::kOk) {
        log::warn("acpi: SCI on IRQ %u not taken: %s; no ACPI events", irq,
                  irq::status_name(registered));
        return;
    }
    the_info.m_sci_handled = true;
    const bool fixed_button = (fadt.m_flags & kFadtPowerButtonIsMethod) == 0;
    if (fixed_button) {
        clear_pm1_status(kPm1PowerButton);
        write_pm1_enable(kPm1PowerButton);
        the_info.m_power_button = true;
    }
    const irq::Status unmasked = irq::unmask(the_info.m_sci_irq);
    VALK_ASSERT(unmasked == irq::Status::kOk, "acpi: cannot unmask the SCI");
    log::info("acpi: SCI handler on IRQ %u (shared); %s", irq,
              fixed_button ? lib::StringView{"fixed power button enabled"}
                           : lib::StringView{"the power button is a control-method device "
                                             "(AML): not handled"});
}

}  // namespace

Status init() {
    VALK_ASSERT(!initialized, "acpi: power::init() called twice");
    VALK_ASSERT(!arch::interrupts_enabled(), "acpi: power::init() with interrupts on");
    initialized = true;
    const Fadt* const fadt = acpi::fadt();
    if (fadt == nullptr) {
        log::info("acpi: no FADT: power management through the emulators' ports only");
        return Status::kNotFound;
    }
    if ((fadt->m_flags & kFadtHardwareReduced) != 0) {
        the_info.m_hardware_reduced = true;
        log::warn("acpi: hardware-reduced ACPI: no fixed power-management hardware to use");
        return Status::kNotFound;
    }
    the_info.m_pm1a_control = io_port(fadt->m_pm1a_control);
    the_info.m_pm1b_control = io_port(fadt->m_pm1b_control);
    the_info.m_pm1a_event = io_port(fadt->m_pm1a_event);
    the_info.m_pm1b_event = io_port(fadt->m_pm1b_event);
    the_info.m_pm1_event_length = fadt->m_pm1_event_length;
    the_info.m_pm_timer = io_port(fadt->m_pm_timer);
    the_info.m_pm_timer_32bit = (fadt->m_flags & kFadtTimerIs32Bit) != 0;
    the_info.m_gpe0 = io_port(fadt->m_gpe0);
    the_info.m_gpe0_length = fadt->m_gpe0_length;
    the_info.m_gpe1 = io_port(fadt->m_gpe1);
    the_info.m_gpe1_length = fadt->m_gpe1_length;
    the_info.m_reset_register = fadt->m_has_reset_register;
    the_info.m_reset = fadt->m_reset_register;
    the_info.m_reset_value = fadt->m_reset_value;
    if (the_info.m_pm1a_control == 0 || the_info.m_pm1a_event == 0 ||
        the_info.m_pm1_event_length < 4) {
        log::warn("acpi: PM1 registers not in I/O space or missing: ACPI power management off");
        return Status::kNotFound;
    }
    the_info.m_available = true;

    find_sleep_states();
    if (the_info.m_sleep_states[5]) {
        log::info("acpi: sleep states:%s%s%s%s%s%s; S5 (soft off) SLP_TYPa %u, SLP_TYPb %u",
                  the_info.m_sleep_states[0] ? " S0" : "", the_info.m_sleep_states[1] ? " S1" : "",
                  the_info.m_sleep_states[2] ? " S2" : "", the_info.m_sleep_states[3] ? " S3" : "",
                  the_info.m_sleep_states[4] ? " S4" : "", " S5", the_info.m_s5.m_a,
                  the_info.m_s5.m_b);
    } else {
        log::warn("acpi: no \\_S5 package in the DSDT or SSDTs: no ACPI power-off");
    }

    // ACPI mode: the SCI and the fixed events need SCI_EN.
    the_info.m_acpi_mode = (arch::inw(the_info.m_pm1a_control) & kPm1ControlSciEnable) != 0;
    if (!the_info.m_acpi_mode && fadt->m_smi_command != 0 && fadt->m_acpi_enable != 0 &&
        fadt->m_smi_command <= 0xFFFF) {
        arch::outb(static_cast<uint16_t>(fadt->m_smi_command), fadt->m_acpi_enable);
        the_info.m_acpi_mode = wait_for_acpi_mode();
        the_info.m_enabled_by_kernel = the_info.m_acpi_mode;
        log::info("acpi: ACPI mode %s through SMI port 0x%X", the_info.m_acpi_mode
                                                                  ? lib::StringView{"entered"}
                                                                  : lib::StringView{"not entered"},
                  fadt->m_smi_command);
    } else {
        log::info("acpi: ACPI mode %s", the_info.m_acpi_mode
                                            ? lib::StringView{"already on (SCI_EN set)"}
                                            : lib::StringView{"off and no way to enter it"});
    }

    // No AML runs here: every GPE off, every fixed event off and cleared, then
    // the power button alone (setup_sci()).
    static_cast<void>(quiet_gpes(the_info.m_gpe0, the_info.m_gpe0_length, false));
    static_cast<void>(quiet_gpes(the_info.m_gpe1, the_info.m_gpe1_length, false));
    write_pm1_enable(0);
    clear_pm1_status(kPm1StatusMask);
    if (the_info.m_acpi_mode) {
        setup_sci(*fadt);
    }
    if (the_info.m_pm_timer != 0) {
        log::info("acpi: PM timer at port 0x%X, %u-bit, %u Hz", the_info.m_pm_timer,
                  the_info.m_pm_timer_32bit ? 32u : 24u, kPmTimerHz);
    }
    return Status::kOk;
}

Info info() {
    const arch::InterruptGuard guard;
    return the_info;
}

void power_off() {
    if (!the_info.m_available || !the_info.m_sleep_states[5]) {
        return;
    }
    // On the log before the write: the emulators' fallback port is often the
    // same register, so this line is what tells which path powered off.
    log::info("acpi: entering S5 (soft off): SLP_TYPa %u, SLP_EN to PM1a control 0x%X",
              the_info.m_s5.m_a, the_info.m_pm1a_control);
    log::flush();
    const arch::InterruptGuard guard;
    // SLP_TYP first, then SLP_TYP with SLP_EN, the rest of the register kept
    // (SCI_EN above all): the order ACPI's sleep sequence uses (7.4.2.4).
    const auto set_type = [](uint16_t port, uint8_t type) {
        const auto value = static_cast<uint16_t>(
            (arch::inw(port) & ~(kPm1ControlSleepTypeMask | kPm1ControlSleepEnable)) |
            (uint16_t{type} << kPm1ControlSleepTypeShift));
        arch::outw(port, value);
        return value;
    };
    const uint16_t a = set_type(the_info.m_pm1a_control, the_info.m_s5.m_a);
    const uint16_t b = the_info.m_pm1b_control != 0
                           ? set_type(the_info.m_pm1b_control, the_info.m_s5.m_b)
                           : 0;
    arch::outw(the_info.m_pm1a_control, static_cast<uint16_t>(a | kPm1ControlSleepEnable));
    if (the_info.m_pm1b_control != 0) {
        arch::outw(the_info.m_pm1b_control, static_cast<uint16_t>(b | kPm1ControlSleepEnable));
    }
    settle();
}

void reset() {
    if (!the_info.m_reset_register) {
        return;
    }
    const GenericAddress& r = the_info.m_reset;
    log::info("acpi: reset through the FADT reset register: %s 0x%X = 0x%02X",
              address_space_name(r.m_space), r.m_address, the_info.m_reset_value);
    log::flush();
    switch (static_cast<AddressSpace>(r.m_space)) {
    case AddressSpace::kIo:
        if (r.m_address <= 0xFFFF) {
            arch::outb(static_cast<uint16_t>(r.m_address), the_info.m_reset_value);
        }
        break;
    case AddressSpace::kMemory: {
        mm::VirtAddr virt;
        if (mm::phys_to_virt(mm::PhysAddr{r.m_address}, 1, virt)) {
            const arch::MmioWindow window{virt.as_ptr<volatile uint8_t>(), 1};
            window.write8(0, the_info.m_reset_value);
        }
        break;
    }
    case AddressSpace::kPciConfig: {
        // Bus 0; device in bits 32-47, function in 16-31, register in 0-15.
        const pci::Address where{0, static_cast<uint8_t>(r.m_address >> 32),
                                 static_cast<uint8_t>(r.m_address >> 16)};
        pci::write8(where, static_cast<uint16_t>(r.m_address & 0xFFFF), the_info.m_reset_value);
        break;
    }
    default:
        return;
    }
    settle();
}

uint32_t pm_timer() {
    if (the_info.m_pm_timer == 0) {
        return 0;
    }
    const uint32_t count = arch::inl(the_info.m_pm_timer);
    return the_info.m_pm_timer_32bit ? count : count & kPmTimer24BitMask;
}

void set_power_button_handler(PowerButtonHandler handler) {
    button_handler = handler;
}

bool start_event_thread() {
    if (!the_info.m_sci_handled) {
        return false;
    }
    sched::ThreadId id = 0;
    return sched::spawn("acpi", &event_thread, nullptr, id);
}

}  // namespace valk::acpi::power
