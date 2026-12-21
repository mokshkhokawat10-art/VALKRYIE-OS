#pragma once

// Hardware information and device management services (ROADMAP 10.8-10.10):
// the device registry, ACPI, the interrupt controllers and PCI as plain data,
// for the shell and the desktop applications (userspace/). Like the rest of
// include/sys/, copies in and out, never a pointer into the kernel. Ring-3
// programs get the same through system calls 22 and 23 (syscall/abi.hpp).

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "sys/types.hpp"

namespace valk::sys {

inline constexpr size_t kMaxDeviceName = 15;
inline constexpr size_t kMaxDeviceDescription = 47;
inline constexpr size_t kMaxDeviceDriver = 15;
inline constexpr size_t kMaxDeviceStatus = 63;
inline constexpr size_t kMaxDeviceResources = 6;

// The same values as the kernel's (dev::Bus, dev::State, drivers::DeviceClass,
// dev::ResourceKind, dev::InterruptMode); kernel/services/hardware_service.cpp
// checks that they agree.
enum class DeviceBus : uint8_t { kRoot, kPlatform, kAcpi, kPci, kStorage };
enum class DeviceState : uint8_t {
    kBound,
    kNoDriver,
    kUnsupported,
    kFailed,
    kDetached,
    kUnused,
    kAbsent,
};
enum class DeviceClass : uint8_t {
    kUnknown,
    kSystem,
    kBridge,
    kProcessor,
    kInterruptController,
    kTimer,
    kPower,
    kStorage,
    kNetwork,
    kDisplay,
    kMultimedia,
    kInput,
    kSerial,
    kSerialBus,
    kMemory,
    kOther,
};
enum class ResourceKind : uint8_t { kNone, kIoPorts, kMemory, kIrq, kMsiVector, kBusRange };
enum class InterruptMode : uint8_t { kNone, kIrq, kIntx, kMsi, kMsiX, kPolled };

[[nodiscard]] constexpr lib::StringView device_bus_name(DeviceBus bus) {
    constexpr lib::StringView kNames[] = {"root", "platform", "ACPI", "PCI", "storage"};
    const auto i = static_cast<size_t>(bus);
    return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : lib::StringView{"?"};
}

[[nodiscard]] constexpr lib::StringView device_state_name(DeviceState state) {
    constexpr lib::StringView kNames[] = {"bound",    "no driver", "unsupported", "failed",
                                          "detached", "not used",  "absent"};
    const auto i = static_cast<size_t>(state);
    return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : lib::StringView{"?"};
}

[[nodiscard]] constexpr lib::StringView device_class_name(DeviceClass device_class) {
    constexpr lib::StringView kNames[] = {
        "unknown", "system",  "bridge",  "processor",  "interrupt controller", "timer",
        "power",   "storage", "network", "display",    "multimedia",           "input",
        "serial",  "serial bus", "memory", "other",
    };
    const auto i = static_cast<size_t>(device_class);
    return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : lib::StringView{"?"};
}

[[nodiscard]] constexpr lib::StringView resource_kind_name(ResourceKind kind) {
    constexpr lib::StringView kNames[] = {"none", "I/O", "memory", "IRQ", "vector", "buses"};
    const auto i = static_cast<size_t>(kind);
    return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : lib::StringView{"?"};
}

[[nodiscard]] constexpr lib::StringView interrupt_mode_name(InterruptMode mode) {
    constexpr lib::StringView kNames[] = {"none", "IRQ", "INTx", "MSI", "MSI-X", "polled"};
    const auto i = static_cast<size_t>(mode);
    return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : lib::StringView{"?"};
}

struct DeviceResource {
    ResourceKind m_kind = ResourceKind::kNone;
    uint64_t m_start = 0;
    uint64_t m_size = 0;
};

struct DeviceInfo {
    uint32_t m_id = 0;
    uint32_t m_parent = 0;  // 0 for the root
    DeviceBus m_bus = DeviceBus::kRoot;
    DeviceClass m_class = DeviceClass::kUnknown;
    DeviceState m_state = DeviceState::kNoDriver;
    bool m_can_detach = false;
    bool m_can_attach = false;
    char m_name[kMaxDeviceName + 1] = {};
    char m_description[kMaxDeviceDescription + 1] = {};
    char m_driver[kMaxDeviceDriver + 1] = {};
    char m_status[kMaxDeviceStatus + 1] = {};
    uint16_t m_vendor = 0;  // PCI functions
    uint16_t m_device = 0;
    uint8_t m_class_code = 0;
    uint8_t m_subclass = 0;
    uint8_t m_prog_if = 0;
    uint8_t m_revision = 0;
    uint8_t m_pci_bus = 0;
    uint8_t m_pci_device = 0;
    uint8_t m_pci_function = 0;
    InterruptMode m_interrupt_mode = InterruptMode::kNone;
    uint8_t m_irq = 0xFF;
    uint8_t m_vector = 0;
    uint64_t m_interrupts = 0;
    DeviceResource m_resources[kMaxDeviceResources];
    uint8_t m_resource_count = 0;
};

// The registry in id order: device `index`. kNotFound past the last;
// kNotReady before the registry exists.
[[nodiscard]] size_t device_count();
[[nodiscard]] Status device_info(size_t index, DeviceInfo& out);
[[nodiscard]] Status device_by_id(uint32_t id, DeviceInfo& out);

// Management (ROADMAP 10.8): the driver of PCI device `id` lets it go, or the
// drivers are offered it again. kNotFound; kUnsupported if the device is not a
// PCI function or its driver cannot detach; kInvalidArgument if it is already
// (un)bound; kNotFound also when no driver matches it; kIoError when the driver
// refused (the device's status line says why). Normal threads only; may sleep.
[[nodiscard]] Status device_detach(uint32_t id);
[[nodiscard]] Status device_attach(uint32_t id);

// ---- The machine as a whole ---------------------------------------------------------------

inline constexpr uint32_t kHardwareAcpi = 1u << 0;          // tables found
inline constexpr uint32_t kHardwareXsdt = 1u << 1;          // through the XSDT
inline constexpr uint32_t kHardwareLocalApic = 1u << 2;     // switched on (MSI)
inline constexpr uint32_t kHardwareX2Apic = 1u << 3;
inline constexpr uint32_t kHardwareAcpiMode = 1u << 4;      // SCI_EN set
inline constexpr uint32_t kHardwareSoftOff = 1u << 5;       // \_S5 found
inline constexpr uint32_t kHardwarePowerButton = 1u << 6;   // the fixed power button is on
inline constexpr uint32_t kHardwareResetRegister = 1u << 7;
inline constexpr uint32_t kHardwareHpet = 1u << 8;
inline constexpr uint32_t kHardwarePmTimer32 = 1u << 9;
inline constexpr uint32_t kHardwarePmTimer = 1u << 10;
inline constexpr uint32_t kHardwareEcam = 1u << 11;         // PCI through ECAM

struct HardwareSummary {
    uint32_t m_flags = 0;  // kHardware...
    // ACPI.
    uint8_t m_acpi_revision = 0;  // the RSDP's: 0 for 1.0, 2 for 2.0 and later
    char m_acpi_oem[7] = {};
    uint32_t m_acpi_tables = 0;
    // Processors and interrupts.
    uint32_t m_cpus = 0;          // in the MADT (1 without one)
    uint32_t m_cpus_enabled = 0;
    uint32_t m_lapic_id = 0;
    uint64_t m_lapic_base = 0;
    uint32_t m_io_apics = 0;
    uint32_t m_msi_vectors_used = 0;
    uint32_t m_msi_vectors_total = 0;
    uint64_t m_msi_interrupts = 0;
    uint64_t m_lapic_spurious = 0;
    // PCI.
    uint32_t m_pci_functions = 0;
    uint32_t m_pci_buses = 0;
    uint32_t m_pci_bridges = 0;
    uint64_t m_ecam_base = 0;
    // Power.
    uint8_t m_sleep_states = 0;   // bit n: \_Sn found
    uint8_t m_sci_irq = 0xFF;
    uint16_t m_pm_timer_port = 0;
    uint32_t m_pm_timer = 0;      // its count when read
    uint64_t m_sci_count = 0;
    uint64_t m_power_button_presses = 0;
    // HPET.
    uint64_t m_hpet_base = 0;
    uint32_t m_hpet_period_fs = 0;
    uint8_t m_hpet_timers = 0;
    // The registry.
    uint32_t m_devices = 0;
    uint32_t m_bound = 0;
    uint32_t m_no_driver = 0;
    uint32_t m_failed = 0;
    uint32_t m_drivers = 0;
};

[[nodiscard]] Status hardware_summary(HardwareSummary& out);

struct AcpiTableInfo {
    char m_signature[5] = {};
    char m_oem_id[7] = {};
    char m_oem_table_id[9] = {};
    uint8_t m_revision = 0;
    uint32_t m_length = 0;
    uint64_t m_address = 0;
    bool m_checksum_ok = false;
};

// ACPI table `index`, in the root table's order, then the DSDT. kNotFound past the last.
[[nodiscard]] Status acpi_table_info(size_t index, AcpiTableInfo& out);

struct IrqLineInfo {
    uint8_t m_line = 0;
    bool m_exclusive = false;  // one handler
    uint8_t m_shared = 0;      // shared handlers
    bool m_masked = true;
    uint64_t m_handled = 0;
    uint64_t m_unhandled = 0;
    uint64_t m_spurious = 0;
};

// PIC line `line` (0-15). kInvalidArgument above.
[[nodiscard]] Status irq_line_info(uint8_t line, IrqLineInfo& out);

struct MsiVectorInfo {
    uint8_t m_vector = 0;
    char m_owner[16] = {};
    uint64_t m_count = 0;
};

// The `index`th MSI vector in use. kNotFound past the last.
[[nodiscard]] Status msi_vector_info(size_t index, MsiVectorInfo& out);

// The driver table: driver `index`. kNotFound past the last.
struct DriverInfo {
    char m_name[kMaxDeviceDriver + 1] = {};
    char m_description[kMaxDeviceDescription + 1] = {};
};

[[nodiscard]] Status driver_info(size_t index, DriverInfo& out);

}  // namespace valk::sys
