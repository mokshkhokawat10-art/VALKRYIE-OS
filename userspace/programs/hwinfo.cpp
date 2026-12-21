// hwinfo (ROADMAP 10.9): the machine's hardware as the kernel's device registry
// knows it, from ring 3, through system calls 22 and 23 alone (user/hardware.hpp).
//
//     hwinfo           a summary of the machine, then the device tree
//     hwinfo list      one line per device, with its state and driver
//     hwinfo pci       the PCI functions: IDs, class, driver, interrupt, BARs
//     hwinfo irq       every device with an interrupt, and how many it had
//     hwinfo <id>      one device in full
//
// Exit status 0, 1 if the kernel refused a call, 2 for a usage error.

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr size_t kMaxDevices = 128;

// The registry, read once: in .bss, not on the stack (41 KiB).
constinit syscall::DeviceRecord devices[kMaxDevices] = {};
constinit size_t device_count = 0;

constexpr lib::StringView kSpaces = "                                ";

[[nodiscard]] lib::StringView indent(size_t depth) {
    const size_t n = 2 * depth < kSpaces.size() ? 2 * depth : kSpaces.size();
    return kSpaces.substr(0, n);
}

[[nodiscard]] bool load_devices() {
    for (size_t i = 0; i < kMaxDevices; ++i) {
        const ulib::Result<bool> read = ulib::device_info(i, devices[i]);
        if (!read.ok()) {
            ulib::println("hwinfo: device_info(%u) failed: %s", i, ulib::error_name(read.error()));
            return false;
        }
        if (!read.value()) {
            break;
        }
        device_count = i + 1;
    }
    return true;
}

[[nodiscard]] const syscall::DeviceRecord* find(uint32_t id) {
    for (size_t i = 0; i < device_count; ++i) {
        if (devices[i].m_id == id) {
            return &devices[i];
        }
    }
    return nullptr;
}

// "16 MiB", "4 KiB", "32 B": the largest unit that divides the size.
void print_size(uint64_t bytes) {
    constexpr lib::StringView kUnits[] = {"B", "KiB", "MiB", "GiB"};
    size_t unit = 0;
    while (unit + 1 < 4 && bytes >= 1024 && (bytes & 1023) == 0) {
        bytes >>= 10;
        ++unit;
    }
    ulib::print("%u %s", bytes, kUnits[unit]);
}

void print_resources(const syscall::DeviceRecord& d) {
    for (uint8_t i = 0; i < d.m_resource_count && i < syscall::kMaxDeviceResources; ++i) {
        const syscall::DeviceResourceRecord& r = d.m_resources[i];
        ulib::print("%s", i == 0 ? "" : "; ");
        switch (r.m_kind) {
        case 1:  // I/O ports
            ulib::print("I/O 0x%X-0x%X", r.m_start, r.m_start + r.m_size - 1);
            break;
        case 2:  // memory
            ulib::print("memory 0x%X (", r.m_start);
            print_size(r.m_size);
            ulib::print(")");
            break;
        case 3:
            ulib::print("IRQ %u", r.m_start);
            break;
        case 4:
            ulib::print("vector 0x%X", r.m_start);
            break;
        case 5:
            ulib::print("buses %02X-%02X", r.m_start, r.m_start + r.m_size - 1);
            break;
        default:
            ulib::print("?");
            break;
        }
    }
}

// Its driver if bound, else its state.
[[nodiscard]] lib::StringView owner(const syscall::DeviceRecord& d) {
    const lib::StringView driver = ulib::field(d.m_driver);
    if (d.m_state == static_cast<uint8_t>(syscall::DeviceState::kBound) && !driver.empty()) {
        return driver;
    }
    return ulib::device_state_name(d.m_state);
}

void print_summary(const syscall::HardwareRecord& h) {
    using syscall::kHardwareAcpi;
    ulib::println("VALKRYIE OS hardware (hwinfo, ring 3)");
    if ((h.m_flags & kHardwareAcpi) != 0) {
        ulib::println("firmware:    ACPI %s (%s), OEM \"%s\", %u tables",
                      h.m_acpi_revision >= 2 ? "2.0 or later" : "1.0",
                      (h.m_flags & syscall::kHardwareXsdt) != 0 ? "XSDT" : "RSDT",
                      ulib::field(h.m_acpi_oem), h.m_acpi_tables);
    } else {
        ulib::println("firmware:    no ACPI tables");
    }
    if ((h.m_flags & syscall::kHardwareLocalApic) != 0) {
        ulib::println("processors:  %u (%u enabled); local APIC %u at 0x%X, %s, delivers MSI",
                      h.m_cpus, h.m_cpus_enabled, h.m_lapic_id, h.m_lapic_base,
                      (h.m_flags & syscall::kHardwareX2Apic) != 0 ? "x2APIC" : "xAPIC");
    } else {
        ulib::println("processors:  %u (%u enabled); no local APIC in use: no MSI", h.m_cpus,
                      h.m_cpus_enabled);
    }
    ulib::println("interrupts:  8259 PICs for the lines; %u I/O APIC(s), not used; MSI vectors "
                  "%u of %u in use, %u delivered",
                  h.m_io_apics, h.m_msi_vectors_used, h.m_msi_vectors_total, h.m_msi_interrupts);
    if ((h.m_flags & syscall::kHardwareEcam) != 0) {
        ulib::println("PCI:         %u functions on %u bus(es), %u bridge(s); ECAM at 0x%X",
                      h.m_pci_functions, h.m_pci_buses, h.m_pci_bridges, h.m_ecam_base);
    } else {
        ulib::println("PCI:         %u functions on %u bus(es), %u bridge(s); mechanism #1",
                      h.m_pci_functions, h.m_pci_buses, h.m_pci_bridges);
    }
    ulib::print("power:       ");
    if ((h.m_flags & syscall::kHardwareAcpiMode) == 0) {
        ulib::print("not in ACPI mode");
    } else {
        ulib::print("ACPI mode");
    }
    ulib::print(", sleep states:");
    for (uint8_t s = 0; s <= 5; ++s) {
        if (((h.m_sleep_states >> s) & 1) != 0) {
            ulib::print(" S%u", s);
        }
    }
    ulib::println("%s%s", (h.m_flags & syscall::kHardwareSoftOff) != 0 ? "; S5 soft-off" : "",
                  (h.m_flags & syscall::kHardwareResetRegister) != 0 ? "; reset register" : "");
    if ((h.m_flags & syscall::kHardwarePowerButton) != 0) {
        ulib::println("             power button on IRQ %u: %u press(es), %u SCI(s)", h.m_sci_irq,
                      h.m_power_button_presses, h.m_sci_count);
    }
    if ((h.m_flags & syscall::kHardwarePmTimer) != 0) {
        ulib::print("timers:      ACPI PM timer at port 0x%X (%s-bit, count %u)", h.m_pm_timer_port,
                    (h.m_flags & syscall::kHardwarePmTimer32) != 0 ? "32" : "24", h.m_pm_timer);
    } else {
        ulib::print("timers:      no ACPI PM timer");
    }
    if ((h.m_flags & syscall::kHardwareHpet) != 0 && h.m_hpet_period_fs != 0) {
        const uint64_t khz = 1'000'000'000'000ull / h.m_hpet_period_fs;
        ulib::println("; HPET at 0x%X, %u timers, %u.%03u MHz", h.m_hpet_base, h.m_hpet_timers,
                      khz / 1000, khz % 1000);
    } else {
        ulib::println("");
    }
    ulib::println("devices:     %u in the registry: %u bound, %u without a driver, %u refused; "
                  "%u drivers",
                  h.m_devices, h.m_bound, h.m_no_driver, h.m_failed, h.m_drivers);
}

// Depth first from the root, children in id order; an explicit stack, not
// recursion.
void print_tree() {
    size_t stack[kMaxDevices];
    size_t depth[kMaxDevices];
    size_t top = 0;
    for (size_t i = device_count; i-- > 0;) {
        if (devices[i].m_parent == 0 && top < kMaxDevices) {
            stack[top] = i;
            depth[top] = 0;
            ++top;
        }
    }
    while (top > 0) {
        --top;
        const size_t at = stack[top];
        const size_t level = depth[top];
        const syscall::DeviceRecord& d = devices[at];
        ulib::println("%s%s  %s  [%s]", indent(level), ulib::field(d.m_name),
                      ulib::field(d.m_description), owner(d));
        for (size_t i = device_count; i-- > 0;) {
            if (devices[i].m_parent == d.m_id && top < kMaxDevices) {
                stack[top] = i;
                depth[top] = level + 1;
                ++top;
            }
        }
    }
}

void print_list() {
    ulib::println(" id  name        class                 state        driver       description");
    for (size_t i = 0; i < device_count; ++i) {
        const syscall::DeviceRecord& d = devices[i];
        ulib::println("%3u  %-10s  %-20s  %-11s  %-11s  %s", d.m_id, ulib::field(d.m_name),
                      ulib::device_class_name(d.m_class), ulib::device_state_name(d.m_state),
                      ulib::field(d.m_driver), ulib::field(d.m_description));
    }
}

void print_pci() {
    size_t shown = 0;
    for (size_t i = 0; i < device_count; ++i) {
        const syscall::DeviceRecord& d = devices[i];
        if (d.m_bus != static_cast<uint8_t>(syscall::DeviceBus::kPci)) {
            continue;
        }
        ++shown;
        // Two calls: the formatter takes at most 8 arguments.
        ulib::print("%02X:%02X.%u [%04X:%04X] ", d.m_pci_bus, d.m_pci_device, d.m_pci_function,
                    d.m_vendor, d.m_device);
        ulib::println("class %02X:%02X:%02X rev %02X  %s", d.m_class_code, d.m_subclass,
                      d.m_prog_if, d.m_revision, ulib::field(d.m_description));
        ulib::println("        %s: %s", owner(d), ulib::field(d.m_status));
        if (d.m_interrupt_mode != 0) {
            ulib::println("        interrupt: %s, vector 0x%02X, %u so far",
                          ulib::interrupt_mode_name(d.m_interrupt_mode), d.m_vector,
                          d.m_interrupts);
        }
        if (d.m_resource_count > 0) {
            ulib::print("        ");
            print_resources(d);
            ulib::println("");
        }
    }
    if (shown == 0) {
        ulib::println("no PCI functions");
    }
}

void print_interrupts() {
    ulib::println(" id  name        mode    line  vector  interrupts  driver");
    for (size_t i = 0; i < device_count; ++i) {
        const syscall::DeviceRecord& d = devices[i];
        if (d.m_interrupt_mode == 0) {
            continue;
        }
        if (d.m_irq < 16) {
            ulib::println("%3u  %-10s  %-6s  %4u  0x%02X    %10u  %s", d.m_id,
                          ulib::field(d.m_name),
                          ulib::interrupt_mode_name(d.m_interrupt_mode), d.m_irq, d.m_vector,
                          d.m_interrupts, owner(d));
        } else {
            ulib::println("%3u  %-10s  %-6s     -  0x%02X    %10u  %s", d.m_id,
                          ulib::field(d.m_name), ulib::interrupt_mode_name(d.m_interrupt_mode),
                          d.m_vector, d.m_interrupts, owner(d));
        }
    }
}

void print_device(const syscall::DeviceRecord& d) {
    ulib::println("device %u: %s, %s", d.m_id, ulib::field(d.m_name), ulib::field(d.m_description));
    ulib::println("  bus %s, class %s, state %s%s%s", ulib::device_bus_name(d.m_bus),
                  ulib::device_class_name(d.m_class), ulib::device_state_name(d.m_state),
                  ulib::field(d.m_driver).empty() ? "" : ", driver ", ulib::field(d.m_driver));
    if (!ulib::field(d.m_status).empty()) {
        ulib::println("  status: %s", ulib::field(d.m_status));
    }
    if (d.m_bus == static_cast<uint8_t>(syscall::DeviceBus::kPci)) {
        ulib::print("  PCI %02X:%02X.%u, vendor 0x%04X, device 0x%04X, ", d.m_pci_bus,
                    d.m_pci_device, d.m_pci_function, d.m_vendor, d.m_device);
        ulib::println("class %02X:%02X:%02X, revision %02X", d.m_class_code, d.m_subclass,
                      d.m_prog_if, d.m_revision);
    }
    if (d.m_interrupt_mode != 0) {
        ulib::println("  interrupt: %s, vector 0x%02X, %u so far",
                      ulib::interrupt_mode_name(d.m_interrupt_mode), d.m_vector, d.m_interrupts);
    }
    if (d.m_resource_count > 0) {
        ulib::print("  resources: ");
        print_resources(d);
        ulib::println("");
    }
    const syscall::DeviceRecord* const parent = find(d.m_parent);
    if (parent != nullptr) {
        ulib::println("  parent: %u (%s)", parent->m_id, ulib::field(parent->m_name));
    }
    ulib::print("  children:");
    size_t children = 0;
    for (size_t i = 0; i < device_count; ++i) {
        if (devices[i].m_parent == d.m_id) {
            ulib::print(" %u (%s)", devices[i].m_id, ulib::field(devices[i].m_name));
            ++children;
        }
    }
    ulib::println("%s", children == 0 ? " none" : "");
    if ((d.m_flags & syscall::kDeviceCanDetach) != 0) {
        ulib::println("  its driver can let it go: devctl detach %u (in the shell)", d.m_id);
    }
}

}  // namespace

int main() {
    const lib::StringView command = ulib::argc() >= 2 ? lib::StringView{ulib::arg(1)} : "";
    if (ulib::argc() > 2 || command == "-h" || command == "--help") {
        ulib::println("usage: hwinfo [list | pci | irq | <device id>]");
        return command.empty() || ulib::argc() > 2 ? 2 : 0;
    }
    if (!load_devices()) {
        return 1;
    }
    if (command.empty()) {
        syscall::HardwareRecord hardware{};
        const ulib::Result<ulib::Done> read = ulib::hardware_info(hardware);
        if (!read.ok()) {
            ulib::println("hwinfo: hardware_info failed: %s", ulib::error_name(read.error()));
            return 1;
        }
        print_summary(hardware);
        ulib::println("");
        print_tree();
        return 0;
    }
    if (command == "list") {
        print_list();
        return 0;
    }
    if (command == "pci") {
        print_pci();
        return 0;
    }
    if (command == "irq") {
        print_interrupts();
        return 0;
    }
    uint64_t id = 0;
    if (!ulib::parse_unsigned(command, id) || id > 0xFFFF'FFFFu) {
        ulib::println("usage: hwinfo [list | pci | irq | <device id>]");
        return 2;
    }
    const syscall::DeviceRecord* const device = find(static_cast<uint32_t>(id));
    if (device == nullptr) {
        ulib::println("hwinfo: no device %u", id);
        return 1;
    }
    print_device(*device);
    return 0;
}
