// The hardware services of include/sys/hardware.hpp (ROADMAP 10.8): copies of
// what the device registry, ACPI, the APIC and MSI modules, the IRQ module and
// PCI know.

#include <stddef.h>
#include <stdint.h>

#include "acpi/acpi.hpp"
#include "acpi/power.hpp"
#include "devices/manager.hpp"
#include "drivers/driver.hpp"
#include "fs/mounts.hpp"
#include "interrupts/apic.hpp"
#include "interrupts/irq.hpp"
#include "interrupts/msi.hpp"
#include "interrupts/vectors.hpp"
#include "pci/pci.hpp"
#include "storage/partitions.hpp"
#include "sys/hardware.hpp"
#include "sys/types.hpp"

namespace valk::sys {

namespace {

// The service types carry the kernel's values unchanged.
static_assert(static_cast<uint8_t>(DeviceBus::kStorage) ==
              static_cast<uint8_t>(dev::Bus::kStorage));
static_assert(static_cast<uint8_t>(DeviceBus::kPci) == static_cast<uint8_t>(dev::Bus::kPci));
static_assert(static_cast<uint8_t>(DeviceState::kAbsent) ==
              static_cast<uint8_t>(dev::State::kAbsent));
static_assert(static_cast<uint8_t>(DeviceState::kUnused) ==
              static_cast<uint8_t>(dev::State::kUnused));
static_assert(static_cast<uint8_t>(DeviceState::kDetached) ==
              static_cast<uint8_t>(dev::State::kDetached));
static_assert(static_cast<uint8_t>(DeviceClass::kOther) ==
              static_cast<uint8_t>(drivers::DeviceClass::kOther));
static_assert(static_cast<uint8_t>(DeviceClass::kSerialBus) ==
              static_cast<uint8_t>(drivers::DeviceClass::kSerialBus));
static_assert(static_cast<uint8_t>(ResourceKind::kBusRange) ==
              static_cast<uint8_t>(dev::ResourceKind::kBusRange));
static_assert(static_cast<uint8_t>(InterruptMode::kPolled) ==
              static_cast<uint8_t>(dev::InterruptMode::kPolled));
static_assert(kMaxDeviceResources == dev::kMaxResources && kMaxDeviceName == dev::kMaxName &&
              kMaxDeviceDescription == dev::kMaxDescription &&
              kMaxDeviceDriver == dev::kMaxDriverName && kMaxDeviceStatus == dev::kMaxStatusText);

template <size_t N>
void copy_chars(const char (&from)[N], char (&to)[N]) {
    for (size_t i = 0; i < N; ++i) {
        to[i] = from[i];
    }
}

void convert(const dev::DeviceInfo& in, DeviceInfo& out) {
    out = DeviceInfo{};
    out.m_id = in.m_id;
    out.m_parent = in.m_parent;
    out.m_bus = static_cast<DeviceBus>(in.m_bus);
    out.m_class = static_cast<DeviceClass>(in.m_class);
    out.m_state = static_cast<DeviceState>(in.m_state);
    out.m_can_detach = in.m_can_detach;
    out.m_can_attach = in.m_can_attach;
    copy_chars(in.m_name, out.m_name);
    copy_chars(in.m_description, out.m_description);
    copy_chars(in.m_driver, out.m_driver);
    copy_chars(in.m_status, out.m_status);
    out.m_vendor = in.m_vendor;
    out.m_device = in.m_device;
    out.m_class_code = in.m_class_code;
    out.m_subclass = in.m_subclass;
    out.m_prog_if = in.m_prog_if;
    out.m_revision = in.m_revision;
    out.m_pci_bus = in.m_pci_bus;
    out.m_pci_device = in.m_pci_device;
    out.m_pci_function = in.m_pci_function;
    out.m_interrupt_mode = static_cast<InterruptMode>(in.m_interrupt_mode);
    out.m_irq = in.m_irq;
    out.m_vector = in.m_vector;
    out.m_interrupts = in.m_interrupts;
    out.m_resource_count = in.m_resource_count;
    for (size_t i = 0; i < in.m_resource_count && i < kMaxDeviceResources; ++i) {
        out.m_resources[i] = DeviceResource{static_cast<ResourceKind>(in.m_resources[i].m_kind),
                                            in.m_resources[i].m_start, in.m_resources[i].m_size};
    }
}

// After an attach or a detach (ROADMAP 11.10): a storage driver may have
// registered disks (their partitions scanned, their FAT32 volumes mounted, as
// at boot) or let them go (their records shown absent). For other devices it
// finds nothing to do.
void storage_changed() {
    if (storage::scan_all() != 0) {
        static_cast<void>(fs::mount_all());
    }
    dev::sync_storage_devices();
}

[[nodiscard]] Status from_dev(dev::Status status) {
    switch (status) {
    case dev::Status::kOk:
        return Status::kOk;
    case dev::Status::kNotFound:
    case dev::Status::kNoDriver:
        return Status::kNotFound;
    case dev::Status::kNotSupported:
        return Status::kUnsupported;
    case dev::Status::kNotBound:
    case dev::Status::kAlreadyBound:
        return Status::kInvalidArgument;
    case dev::Status::kFull:
        return Status::kNoMemory;
    case dev::Status::kDriverError:
        return Status::kIoError;
    }
    return Status::kIoError;
}

}  // namespace

size_t device_count() {
    return dev::count();
}

Status device_info(size_t index, DeviceInfo& out) {
    if (dev::count() == 0) {
        return Status::kNotReady;
    }
    dev::DeviceInfo info;
    if (!dev::info(index, info)) {
        return Status::kNotFound;
    }
    convert(info, out);
    return Status::kOk;
}

Status device_by_id(uint32_t id, DeviceInfo& out) {
    dev::DeviceInfo info;
    if (!dev::find(id, info)) {
        return Status::kNotFound;
    }
    convert(info, out);
    return Status::kOk;
}

Status device_detach(uint32_t id) {
    const dev::Status status = dev::detach(id);
    if (status == dev::Status::kOk) {
        storage_changed();
    }
    return from_dev(status);
}

Status device_attach(uint32_t id) {
    const dev::Status status = dev::attach(id);
    if (status == dev::Status::kOk) {
        storage_changed();
    }
    return from_dev(status);
}

Status hardware_summary(HardwareSummary& out) {
    out = HardwareSummary{};
    const acpi::Summary acpi_summary = acpi::summary();
    if (acpi_summary.m_present) {
        out.m_flags |= kHardwareAcpi;
        out.m_flags |= acpi_summary.m_xsdt ? kHardwareXsdt : 0;
        out.m_acpi_revision = acpi_summary.m_revision;
        copy_chars(acpi_summary.m_oem_id, out.m_acpi_oem);
        out.m_acpi_tables = static_cast<uint32_t>(acpi_summary.m_table_count);
    }
    if (const acpi::Madt* madt = acpi::madt(); madt != nullptr) {
        out.m_cpus = madt->m_cpu_entries;
        out.m_cpus_enabled = static_cast<uint32_t>(madt->enabled_cpus());
        out.m_io_apics = madt->m_io_apic_count;
    } else {
        out.m_cpus = 1;
        out.m_cpus_enabled = 1;
    }
    const apic::Info lapic = apic::info();
    if (lapic.m_enabled) {
        out.m_flags |= kHardwareLocalApic;
        out.m_flags |= lapic.m_x2apic ? kHardwareX2Apic : 0;
    }
    out.m_lapic_id = lapic.m_id;
    out.m_lapic_base = lapic.m_base;
    out.m_lapic_spurious = lapic.m_spurious;
    const msi::Stats msi_stats = msi::stats();
    out.m_msi_vectors_used = static_cast<uint32_t>(msi_stats.m_allocated);
    out.m_msi_vectors_total = lapic.m_enabled ? static_cast<uint32_t>(msi::kVectorCount) : 0;
    out.m_msi_interrupts = msi_stats.m_delivered;

    const pci::Stats pci_stats = pci::stats();
    out.m_pci_functions = pci_stats.m_functions;
    out.m_pci_buses = pci_stats.m_buses;
    out.m_pci_bridges = pci_stats.m_bridges;
    if (pci::access() == pci::Access::kEcam) {
        out.m_flags |= kHardwareEcam;
        out.m_ecam_base = pci::ecam_window().m_base.value();
    }

    const acpi::power::Info power = acpi::power::info();
    out.m_flags |= power.m_acpi_mode ? kHardwareAcpiMode : 0;
    out.m_flags |= power.m_available && power.m_sleep_states[5] ? kHardwareSoftOff : 0;
    out.m_flags |= power.m_power_button ? kHardwarePowerButton : 0;
    out.m_flags |= power.m_reset_register ? kHardwareResetRegister : 0;
    for (uint8_t state = 0; state <= 5; ++state) {
        out.m_sleep_states |= power.m_sleep_states[state] ? static_cast<uint8_t>(1u << state) : 0;
    }
    out.m_sci_irq = power.m_sci_handled ? power.m_sci_irq : 0xFF;
    out.m_sci_count = power.m_sci_count;
    out.m_power_button_presses = power.m_power_button_presses;
    if (power.m_pm_timer != 0) {
        out.m_flags |= kHardwarePmTimer;
        out.m_flags |= power.m_pm_timer_32bit ? kHardwarePmTimer32 : 0;
        out.m_pm_timer_port = power.m_pm_timer;
        out.m_pm_timer = acpi::power::pm_timer();
    }

    const acpi::HpetInfo hpet = acpi::hpet();
    if (hpet.m_present) {
        out.m_flags |= kHardwareHpet;
        out.m_hpet_base = hpet.m_address;
        out.m_hpet_period_fs = hpet.m_period_fs;
        out.m_hpet_timers = hpet.m_timers;
    }

    const dev::Stats devices = dev::stats();
    out.m_devices = static_cast<uint32_t>(devices.m_devices);
    out.m_bound = static_cast<uint32_t>(devices.m_bound);
    out.m_no_driver = static_cast<uint32_t>(devices.m_no_driver);
    out.m_failed = static_cast<uint32_t>(devices.m_failed);
    out.m_drivers = static_cast<uint32_t>(devices.m_drivers);
    return Status::kOk;
}

Status acpi_table_info(size_t index, AcpiTableInfo& out) {
    acpi::TableInfo info;
    if (!acpi::table_info(index, info)) {
        return Status::kNotFound;
    }
    out = AcpiTableInfo{};
    copy_chars(info.m_signature, out.m_signature);
    copy_chars(info.m_oem_id, out.m_oem_id);
    copy_chars(info.m_oem_table_id, out.m_oem_table_id);
    out.m_revision = info.m_revision;
    out.m_length = info.m_length;
    out.m_address = info.m_address;
    out.m_checksum_ok = info.m_checksum_ok;
    return Status::kOk;
}

Status irq_line_info(uint8_t line, IrqLineInfo& out) {
    if (line >= intr::kIrqCount) {
        return Status::kInvalidArgument;
    }
    const irq::LineUse use = irq::line_use(line);
    const irq::Stats stats = irq::stats(line);
    out = IrqLineInfo{line, use.m_exclusive, use.m_shared, use.m_masked, stats.m_handled,
                      stats.m_unhandled, stats.m_spurious};
    return Status::kOk;
}

Status msi_vector_info(size_t index, MsiVectorInfo& out) {
    msi::VectorInfo info;
    if (!msi::vector_info(index, info)) {
        return Status::kNotFound;
    }
    out = MsiVectorInfo{};
    out.m_vector = info.m_vector;
    copy_chars(info.m_owner, out.m_owner);
    out.m_count = info.m_count;
    return Status::kOk;
}

Status driver_info(size_t index, DriverInfo& out) {
    lib::StringView name;
    lib::StringView description;
    if (!dev::driver_info(index, name, description)) {
        return Status::kNotFound;
    }
    out = DriverInfo{};
    copy_string(name, out.m_name);
    copy_string(description, out.m_description);
    return Status::kOk;
}

}  // namespace valk::sys
