#pragma once

// The device manager's own interface between its files (kernel/devices/). Not
// for other modules: they use include/devices/manager.hpp.
//
//   registry.cpp        the records, their lock, reading them
//   pci_devices.cpp     PCI records, the PciDevice given to drivers, binding,
//                       the "devices" thread, attach and detach
//   discovery.cpp       the ACPI-described devices and the block devices
//   system_drivers.cpp  the chipset, IDE and display drivers, and the driver table

#include <stddef.h>
#include <stdint.h>

#include "devices/manager.hpp"
#include "drivers/block_device.hpp"
#include "drivers/driver.hpp"
#include "lib/string_view.hpp"

namespace valk::dev {

struct Record {
    DeviceInfo m_info;
    int32_t m_pci = -1;  // the pci:: table index, PCI functions only
    drivers::Driver* m_driver = nullptr;
    // Block devices (Bus::kStorage, ROADMAP 11.7): the storage registry id
    // whose counters the record shows live (0 once it is unregistered), and
    // the PCI record whose interrupt serves it (kNoDevice: none, or polled).
    uint32_t m_storage = 0;
    DeviceId m_interrupt_of = kNoDevice;
};

// Copies `text` into `out`, cut to its size and NUL-terminated.
template <size_t N>
constexpr void copy_text(lib::StringView text, char (&out)[N]) {
    const size_t n = text.size() < N - 1 ? text.size() : N - 1;
    for (size_t i = 0; i < n; ++i) {
        out[i] = text[i];
    }
    for (size_t i = n; i < N; ++i) {
        out[i] = '\0';
    }
}

// Appends a resource to `info`; nothing if its list is full.
void add_resource(DeviceInfo& info, ResourceKind kind, uint64_t start, uint64_t size);

// A new record from `info` (its id is assigned). kNoDevice if the table is full.
// Not in interrupt context.
[[nodiscard]] DeviceId add_record(const DeviceInfo& info, int32_t pci_index = -1);

// The record with `id`, or null. Changes to it are made with interrupts off.
[[nodiscard]] Record* record(DeviceId id);
[[nodiscard]] size_t record_count();
// Precondition: index < record_count().
[[nodiscard]] Record& record_at(size_t index);

// The bus nodes init() made.
[[nodiscard]] DeviceId platform_node();
[[nodiscard]] DeviceId acpi_node();
[[nodiscard]] DeviceId pci_node();

// The manager's sleeping lock: around binding, start(), attach() and detach().
void lock();
void unlock();

class Locked {
public:
    Locked() { lock(); }
    ~Locked() { unlock(); }
    Locked(const Locked&) = delete;
    Locked& operator=(const Locked&) = delete;
};

// The record of PCI table entry `index`, or kNoDevice (pci_devices.cpp).
[[nodiscard]] DeviceId pci_record(size_t index);

// The record of the PCI function whose driver registered `disk` with
// PciDevice::add_disk() (ROADMAP 11.7), or kNoDevice (pci_devices.cpp).
[[nodiscard]] DeviceId controller_of(const drivers::block::BlockDevice* disk);

// The driver table (system_drivers.cpp), in the order drivers are offered devices.
[[nodiscard]] size_t driver_count();
// Precondition: index < driver_count().
[[nodiscard]] drivers::Driver& driver_at(size_t index);

// Why a PCI function of this class has no driver yet ("no AHCI driver yet").
[[nodiscard]] lib::StringView no_driver_text(uint8_t class_code, uint8_t subclass,
                                             uint8_t prog_if);

}  // namespace valk::dev
