// The hardware system calls (ROADMAP 10.9, syscall/abi.hpp): device_info and
// hardware_info. Read-only copies of the hardware services' answers
// (sys/hardware.hpp), converted to the ABI's fixed records and copied to the
// caller with vmm::copy_to_user() alone.

#include <stddef.h>
#include <stdint.h>

#include "calls.hpp"
#include "lib/span.hpp"
#include "memory/address.hpp"
#include "memory/user_access.hpp"
#include "memory/vmm.hpp"
#include "process/process_manager.hpp"
#include "sys/hardware.hpp"
#include "sys/types.hpp"
#include "syscall/abi.hpp"

namespace valk::syscall::calls {

namespace {

static_assert(static_cast<uint8_t>(DeviceState::kAbsent) ==
              static_cast<uint8_t>(sys::DeviceState::kAbsent));
static_assert(static_cast<uint8_t>(DeviceBus::kStorage) ==
              static_cast<uint8_t>(sys::DeviceBus::kStorage));
static_assert(kDeviceClassCount == static_cast<uint8_t>(sys::DeviceClass::kOther) + 1);
static_assert(kMaxDeviceResources == sys::kMaxDeviceResources);
static_assert(kHardwareEcam == sys::kHardwareEcam && kHardwareAcpi == sys::kHardwareAcpi &&
              kHardwarePowerButton == sys::kHardwarePowerButton);

template <size_t N, size_t M>
void copy_chars(const char (&from)[N], char (&to)[M]) {
    static_assert(M >= N, "the record's field holds the service's");
    for (size_t i = 0; i < N; ++i) {
        to[i] = from[i];
    }
}

[[nodiscard]] int64_t copy_out(uint64_t address, uint64_t size, const void* record,
                               size_t record_size) {
    if (size < record_size) {
        return kErrorInvalidArgument;
    }
    const lib::Span<const uint8_t> bytes{static_cast<const uint8_t*>(record), record_size};
    if (vmm::copy_to_user(proc::current_address_space(),
                          mm::VirtAddr{static_cast<uintptr_t>(address)},
                          bytes) != vmm::Status::kOk) {
        return kErrorBadAddress;
    }
    return static_cast<int64_t>(record_size);
}

}  // namespace

int64_t device_info(const Arguments& args) {
    sys::DeviceInfo info;
    const sys::Status status = sys::device_info(static_cast<size_t>(args[0]), info);
    if (status == sys::Status::kNotFound) {
        return 0;  // past the last
    }
    if (status != sys::Status::kOk) {
        return error_of(status);
    }
    DeviceRecord record{};
    record.m_id = info.m_id;
    record.m_parent = info.m_parent;
    record.m_bus = static_cast<uint8_t>(info.m_bus);
    record.m_class = static_cast<uint8_t>(info.m_class);
    record.m_state = static_cast<uint8_t>(info.m_state);
    record.m_flags = static_cast<uint8_t>((info.m_can_detach ? kDeviceCanDetach : 0) |
                                          (info.m_can_attach ? kDeviceCanAttach : 0));
    record.m_vendor = info.m_vendor;
    record.m_device = info.m_device;
    record.m_class_code = info.m_class_code;
    record.m_subclass = info.m_subclass;
    record.m_prog_if = info.m_prog_if;
    record.m_revision = info.m_revision;
    record.m_pci_bus = info.m_pci_bus;
    record.m_pci_device = info.m_pci_device;
    record.m_pci_function = info.m_pci_function;
    record.m_interrupt_mode = static_cast<uint8_t>(info.m_interrupt_mode);
    record.m_irq = info.m_irq;
    record.m_vector = info.m_vector;
    record.m_resource_count = info.m_resource_count;
    record.m_interrupts = info.m_interrupts;
    copy_chars(info.m_name, record.m_name);
    copy_chars(info.m_description, record.m_description);
    copy_chars(info.m_driver, record.m_driver);
    copy_chars(info.m_status, record.m_status);
    for (size_t i = 0; i < info.m_resource_count && i < kMaxDeviceResources; ++i) {
        record.m_resources[i].m_kind = static_cast<uint8_t>(info.m_resources[i].m_kind);
        record.m_resources[i].m_start = info.m_resources[i].m_start;
        record.m_resources[i].m_size = info.m_resources[i].m_size;
    }
    return copy_out(args[1], args[2], &record, sizeof(record));
}

int64_t hardware_info(const Arguments& args) {
    sys::HardwareSummary s;
    if (const sys::Status status = sys::hardware_summary(s); status != sys::Status::kOk) {
        return error_of(status);
    }
    HardwareRecord record{};
    record.m_flags = s.m_flags;
    record.m_devices = s.m_devices;
    record.m_bound = s.m_bound;
    record.m_no_driver = s.m_no_driver;
    record.m_failed = s.m_failed;
    record.m_drivers = s.m_drivers;
    record.m_cpus = s.m_cpus;
    record.m_cpus_enabled = s.m_cpus_enabled;
    record.m_lapic_id = s.m_lapic_id;
    record.m_io_apics = s.m_io_apics;
    record.m_msi_vectors_used = s.m_msi_vectors_used;
    record.m_msi_vectors_total = s.m_msi_vectors_total;
    record.m_pci_functions = s.m_pci_functions;
    record.m_pci_buses = s.m_pci_buses;
    record.m_pci_bridges = s.m_pci_bridges;
    record.m_acpi_tables = s.m_acpi_tables;
    record.m_hpet_period_fs = s.m_hpet_period_fs;
    record.m_pm_timer = s.m_pm_timer;
    record.m_acpi_revision = s.m_acpi_revision;
    record.m_sleep_states = s.m_sleep_states;
    record.m_sci_irq = s.m_sci_irq;
    record.m_hpet_timers = s.m_hpet_timers;
    record.m_pm_timer_port = s.m_pm_timer_port;
    copy_chars(s.m_acpi_oem, record.m_acpi_oem);
    record.m_lapic_base = s.m_lapic_base;
    record.m_ecam_base = s.m_ecam_base;
    record.m_hpet_base = s.m_hpet_base;
    record.m_msi_interrupts = s.m_msi_interrupts;
    record.m_lapic_spurious = s.m_lapic_spurious;
    record.m_sci_count = s.m_sci_count;
    record.m_power_button_presses = s.m_power_button_presses;
    return copy_out(args[0], args[1], &record, sizeof(record));
}

}  // namespace valk::syscall::calls
