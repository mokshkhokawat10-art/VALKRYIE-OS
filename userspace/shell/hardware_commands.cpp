// The shell's hardware commands (ROADMAP 10.8): the device registry, PCI,
// ACPI and the interrupts, and the management of drivers (devctl). System
// service API only (sys/hardware.hpp).

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/string_view.hpp"
#include "sys/sys.hpp"

namespace valk::shell {

namespace {

constexpr size_t kMaxDevices = 128;

// The registry's shape for the tree walk: ids and parents only. A full
// DeviceInfo is some 340 bytes, too many of them for a kernel stack; the walk
// fetches each one again to print it. One shell, so static is safe.
constinit uint32_t tree_ids[kMaxDevices] = {};
constinit uint32_t tree_parents[kMaxDevices] = {};
constinit uint32_t walk_ids[kMaxDevices] = {};
constinit uint8_t walk_depths[kMaxDevices] = {};

constexpr lib::StringView kSpaces = "                                ";

// A NUL-terminated field of a record, bounded by its size.
template <size_t N>
[[nodiscard]] constexpr lib::StringView field(const char (&chars)[N]) {
    size_t n = 0;
    while (n < N && chars[n] != '\0') {
        ++n;
    }
    return lib::StringView{chars, n};
}

// Its driver if it is bound, else its state.
[[nodiscard]] lib::StringView owner(const sys::DeviceInfo& d) {
    const lib::StringView driver = field(d.m_driver);
    if (d.m_state == sys::DeviceState::kBound && !driver.empty()) {
        return driver;
    }
    return sys::device_state_name(d.m_state);
}

void print_size(uint64_t bytes) {
    constexpr lib::StringView kUnits[] = {"B", "KiB", "MiB", "GiB"};
    size_t unit = 0;
    while (unit + 1 < 4 && bytes >= 1024 && (bytes & 1023) == 0) {
        bytes >>= 10;
        ++unit;
    }
    sys::print("%u %s", bytes, kUnits[unit]);
}

void print_resources(const sys::DeviceInfo& d) {
    for (uint8_t i = 0; i < d.m_resource_count && i < sys::kMaxDeviceResources; ++i) {
        const sys::DeviceResource& r = d.m_resources[i];
        sys::print("%s", i == 0 ? "" : "; ");
        switch (r.m_kind) {
        case sys::ResourceKind::kIoPorts:
            sys::print("I/O 0x%X-0x%X", r.m_start, r.m_start + r.m_size - 1);
            break;
        case sys::ResourceKind::kMemory:
            sys::print("memory 0x%X (", r.m_start);
            print_size(r.m_size);
            sys::print(")");
            break;
        case sys::ResourceKind::kIrq:
            sys::print("IRQ %u", r.m_start);
            break;
        case sys::ResourceKind::kMsiVector:
            sys::print("vector 0x%X", r.m_start);
            break;
        case sys::ResourceKind::kBusRange:
            sys::print("buses %02X-%02X", r.m_start, r.m_start + r.m_size - 1);
            break;
        case sys::ResourceKind::kNone:
            break;
        }
    }
}

// The registry's ids and parents into the static arrays; their number.
[[nodiscard]] size_t load_tree() {
    size_t n = 0;
    sys::DeviceInfo d;
    while (n < kMaxDevices && sys::device_info(n, d) == sys::Status::kOk) {
        tree_ids[n] = d.m_id;
        tree_parents[n] = d.m_parent;
        ++n;
    }
    return n;
}

[[nodiscard]] bool parse_id(const Arguments& args, size_t at, lib::StringView command,
                            uint32_t& id) {
    uint64_t value = 0;
    if (args.size() <= at || !parse_unsigned(args[at], value) || value == 0 ||
        value > 0xFFFF'FFFFu) {
        report(command, "a device id is needed (devices shows them)");
        return false;
    }
    id = static_cast<uint32_t>(value);
    return true;
}

}  // namespace

void run_devices(const Arguments& args) {
    const bool flat = args.size() >= 2 && args[1] == "-l";
    if (args.size() > 2 || (args.size() == 2 && !flat)) {
        report("devices", "usage: devices [-l]");
        return;
    }
    if (flat) {
        sys::print(" id  name        class                 state        driver\n");
        sys::DeviceInfo d;
        for (size_t i = 0; sys::device_info(i, d) == sys::Status::kOk; ++i) {
            sys::print("%3u  %-10s  %-20s  %-11s  %s\n", d.m_id, field(d.m_name),
                       sys::device_class_name(d.m_class), sys::device_state_name(d.m_state),
                       field(d.m_driver));
        }
        return;
    }
    // Depth first from the root, children in id order, through an explicit stack.
    const size_t count = load_tree();
    size_t top = 0;
    for (size_t i = count; i-- > 0;) {
        if (tree_parents[i] == 0) {
            walk_ids[top] = tree_ids[i];
            walk_depths[top] = 0;
            ++top;
        }
    }
    while (top > 0) {
        --top;
        const uint32_t id = walk_ids[top];
        const uint8_t depth = walk_depths[top];
        sys::DeviceInfo d;
        if (sys::device_by_id(id, d) != sys::Status::kOk) {
            continue;
        }
        const size_t pad = 2u * depth < kSpaces.size() ? 2u * depth : kSpaces.size();
        sys::print("%s[%2u] %s  %s  (%s)\n", kSpaces.substr(0, pad), d.m_id, field(d.m_name),
                   field(d.m_description), owner(d));
        for (size_t i = count; i-- > 0;) {
            if (tree_parents[i] == id && top < kMaxDevices) {
                walk_ids[top] = tree_ids[i];
                walk_depths[top] = static_cast<uint8_t>(depth + 1);
                ++top;
            }
        }
    }
}

void run_devinfo(const Arguments& args) {
    uint32_t id = 0;
    if (!parse_id(args, 1, "devinfo", id)) {
        return;
    }
    sys::DeviceInfo d;
    if (const sys::Status status = sys::device_by_id(id, d); status != sys::Status::kOk) {
        report("devinfo", args[1], status);
        return;
    }
    sys::print("device %u: %s, %s\n", d.m_id, field(d.m_name), field(d.m_description));
    sys::print("  bus %s, class %s, state %s", sys::device_bus_name(d.m_bus),
               sys::device_class_name(d.m_class), sys::device_state_name(d.m_state));
    if (d.m_driver[0] != '\0') {
        sys::print(", driver %s", field(d.m_driver));
    }
    sys::print("\n");
    if (d.m_status[0] != '\0') {
        sys::print("  status: %s\n", field(d.m_status));
    }
    if (d.m_bus == sys::DeviceBus::kPci) {
        sys::print("  PCI %02X:%02X.%u [%04X:%04X], ", d.m_pci_bus, d.m_pci_device,
                   d.m_pci_function, d.m_vendor, d.m_device);
        sys::print("class %02X:%02X:%02X, revision %02X\n", d.m_class_code, d.m_subclass,
                   d.m_prog_if, d.m_revision);
    }
    if (d.m_interrupt_mode != sys::InterruptMode::kNone) {
        sys::print("  interrupt: %s", sys::interrupt_mode_name(d.m_interrupt_mode));
        if (d.m_irq < 16) {
            sys::print(", IRQ %u", d.m_irq);
        }
        sys::print(", vector 0x%02X, %u so far\n", d.m_vector, d.m_interrupts);
    }
    if (d.m_resource_count > 0) {
        sys::print("  resources: ");
        print_resources(d);
        sys::print("\n");
    }
    sys::DeviceInfo parent;
    if (d.m_parent != 0 && sys::device_by_id(d.m_parent, parent) == sys::Status::kOk) {
        sys::print("  parent: %u (%s)\n", parent.m_id, field(parent.m_name));
    }
    if (d.m_can_detach) {
        sys::print("  devctl detach %u lets its driver go\n", d.m_id);
    } else if (d.m_can_attach) {
        sys::print("  devctl attach %u offers it to the drivers again\n", d.m_id);
    }
}

void run_devctl(const Arguments& args) {
    const bool detach = args.size() >= 2 && args[1] == "detach";
    const bool attach = args.size() >= 2 && args[1] == "attach";
    uint32_t id = 0;
    if ((!detach && !attach) || args.size() != 3) {
        report("devctl", "usage: devctl attach|detach <device id>");
        return;
    }
    if (!parse_id(args, 2, "devctl", id)) {
        return;
    }
    const sys::Status status = detach ? sys::device_detach(id) : sys::device_attach(id);
    sys::DeviceInfo d;
    const bool known = sys::device_by_id(id, d) == sys::Status::kOk;
    if (status != sys::Status::kOk) {
        report("devctl", args[2], status);
        if (known && d.m_status[0] != '\0') {
            sys::print("  %s: %s\n", field(d.m_name), field(d.m_status));
        }
        return;
    }
    if (known) {
        sys::print("%s %s: %s (%s)\n", field(d.m_name), detach ? "detached" : "attached",
                   field(d.m_status), sys::device_state_name(d.m_state));
    }
}

void run_lspci(const Arguments& args) {
    const bool verbose = args.size() == 2 && args[1] == "-v";
    if (args.size() > 2 || (args.size() == 2 && !verbose)) {
        report("lspci", "usage: lspci [-v]");
        return;
    }
    sys::DeviceInfo d;
    size_t shown = 0;
    for (size_t i = 0; sys::device_info(i, d) == sys::Status::kOk; ++i) {
        if (d.m_bus != sys::DeviceBus::kPci) {
            continue;
        }
        ++shown;
        sys::print("%02X:%02X.%u [%04X:%04X] %02X%02X: ", d.m_pci_bus, d.m_pci_device,
                   d.m_pci_function, d.m_vendor, d.m_device, d.m_class_code, d.m_subclass);
        sys::print("%s (%s)\n", field(d.m_description), owner(d));
        if (!verbose) {
            continue;
        }
        sys::print("        %s\n", field(d.m_status));
        if (d.m_interrupt_mode != sys::InterruptMode::kNone) {
            sys::print("        interrupt: %s, vector 0x%02X, %u so far\n",
                       sys::interrupt_mode_name(d.m_interrupt_mode), d.m_vector, d.m_interrupts);
        }
        if (d.m_resource_count > 0) {
            sys::print("        ");
            print_resources(d);
            sys::print("\n");
        }
    }
    if (shown == 0) {
        sys::print("no PCI functions\n");
    }
}

void run_acpi(const Arguments& /*args*/) {
    sys::HardwareSummary h;
    static_cast<void>(sys::hardware_summary(h));
    if ((h.m_flags & sys::kHardwareAcpi) == 0) {
        sys::print("no ACPI tables\n");
        return;
    }
    sys::print("ACPI %s through the %s, OEM \"%s\", %u tables:\n",
               h.m_acpi_revision >= 2 ? "2.0 or later" : "1.0",
               (h.m_flags & sys::kHardwareXsdt) != 0 ? "XSDT" : "RSDT",
               field(h.m_acpi_oem), h.m_acpi_tables);
    sys::AcpiTableInfo t;
    for (size_t i = 0; sys::acpi_table_info(i, t) == sys::Status::kOk; ++i) {
        sys::print("  %s  0x%08X  %6u bytes  rev %u  %s %s%s\n", field(t.m_signature),
                   t.m_address, t.m_length, t.m_revision, field(t.m_oem_id),
                   field(t.m_oem_table_id), t.m_checksum_ok ? "" : "  BAD CHECKSUM");
    }
    sys::print("power: %s", (h.m_flags & sys::kHardwareAcpiMode) != 0 ? "ACPI mode"
                                                                     : "not in ACPI mode");
    sys::print(", sleep states");
    for (uint8_t s = 0; s <= 5; ++s) {
        if (((h.m_sleep_states >> s) & 1) != 0) {
            sys::print(" S%u", s);
        }
    }
    sys::print("%s%s\n", (h.m_flags & sys::kHardwareSoftOff) != 0 ? "; shutdown uses S5" : "",
               (h.m_flags & sys::kHardwareResetRegister) != 0 ? "; reboot uses the reset register"
                                                              : "");
    if ((h.m_flags & sys::kHardwarePowerButton) != 0) {
        sys::print("power button: SCI on IRQ %u, %u press(es), %u SCI(s)\n", h.m_sci_irq,
                   h.m_power_button_presses, h.m_sci_count);
    }
    if ((h.m_flags & sys::kHardwarePmTimer) != 0) {
        sys::print("PM timer: port 0x%X, %s-bit, count %u\n", h.m_pm_timer_port,
                   (h.m_flags & sys::kHardwarePmTimer32) != 0 ? "32" : "24", h.m_pm_timer);
    }
}

void run_interrupts(const Arguments& /*args*/) {
    sys::print("line  use        handled  unhandled  spurious  devices\n");
    const size_t count = load_tree();
    for (uint8_t line = 0; line < 16; ++line) {
        sys::IrqLineInfo l;
        if (sys::irq_line_info(line, l) != sys::Status::kOk) {
            continue;
        }
        const lib::StringView use = l.m_exclusive    ? lib::StringView{"own"}
                                    : l.m_shared > 0 ? lib::StringView{"shared"}
                                                     : lib::StringView{"-"};
        sys::print("%4u  %-6s%s  %8u  %9u  %8u ", line, use, l.m_masked ? "  " : " *",
                   l.m_handled, l.m_unhandled, l.m_spurious);
        for (size_t i = 0; i < count; ++i) {
            sys::DeviceInfo d;
            if (sys::device_by_id(tree_ids[i], d) == sys::Status::kOk && d.m_irq == line &&
                d.m_interrupt_mode != sys::InterruptMode::kNone) {
                sys::print(" %s", field(d.m_name));
            }
        }
        sys::print("\n");
    }
    sys::print("(* the line is open at the PIC)\n");
    sys::HardwareSummary h;
    static_cast<void>(sys::hardware_summary(h));
    if ((h.m_flags & sys::kHardwareLocalApic) == 0) {
        sys::print("MSI: unavailable (no local APIC in use)\n");
        return;
    }
    sys::print("MSI: %u of %u vectors in use, %u delivered; local APIC %u, %u spurious\n",
               h.m_msi_vectors_used, h.m_msi_vectors_total, h.m_msi_interrupts, h.m_lapic_id,
               h.m_lapic_spurious);
    sys::MsiVectorInfo v;
    for (size_t i = 0; sys::msi_vector_info(i, v) == sys::Status::kOk; ++i) {
        sys::print("  vector 0x%02X  %-10s  %u\n", v.m_vector, field(v.m_owner), v.m_count);
    }
}

void run_drivers(const Arguments& /*args*/) {
    const size_t count = load_tree();
    sys::DriverInfo driver;
    for (size_t i = 0; sys::driver_info(i, driver) == sys::Status::kOk; ++i) {
        size_t bound = 0;
        for (size_t j = 0; j < count; ++j) {
            sys::DeviceInfo d;
            if (sys::device_by_id(tree_ids[j], d) == sys::Status::kOk &&
                d.m_bus == sys::DeviceBus::kPci && d.m_state == sys::DeviceState::kBound &&
                lib::StringView{d.m_driver} == lib::StringView{driver.m_name}) {
                ++bound;
            }
        }
        sys::print("%-12s %u device(s)  %s\n", field(driver.m_name), bound,
                   field(driver.m_description));
    }
}


}  // namespace valk::shell
