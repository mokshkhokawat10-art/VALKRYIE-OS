#pragma once

// The central device registry and its management interface (ROADMAP 10.8,
// ARCHITECTURE.md §7): every device the kernel knows, on every bus, in one
// tree, with the driver that handles it and its state.
//
//   dev::init()                    kmain, once: the root and the bus nodes
//   dev::add_platform(...)         kmain, for each device it set up itself
//   dev::add_acpi_devices()        processors, APICs, HPET, ACPI fixed hardware
//   dev::add_pci_functions()       one record per PCI function, under its bridge
//   dev::bind_drivers()            the driver table offered every PCI function
//   dev::sync_storage_devices()    the block devices, under their controller
//                                  (after the drivers registered their disks
//                                  and the partitions were scanned; again after
//                                  each attach or detach)
//   dev::start_late_thread()       the "devices" thread runs the drivers' start()
//
//   dev::count(), dev::info(i, out)      the registry, as copies
//   dev::detach(id), dev::attach(id)     management: a driver lets go, or binds again
//
// Records are never removed: a device that goes away changes state. Ids are
// stable from boot to shutdown (1 is the root). Readers get copies taken with
// interrupts off; management operations are serialized by a sleeping lock, and
// a driver's attach(), start() and detach() run under it.

#include <stddef.h>
#include <stdint.h>

#include "drivers/driver.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::dev {

using DeviceId = uint32_t;
inline constexpr DeviceId kNoDevice = 0;
inline constexpr DeviceId kRootDevice = 1;

inline constexpr size_t kMaxDevices = 96;
inline constexpr size_t kMaxResources = 6;
inline constexpr size_t kMaxName = 15;
inline constexpr size_t kMaxDescription = 47;
inline constexpr size_t kMaxDriverName = 15;
inline constexpr size_t kMaxStatusText = 63;

enum class Bus : uint8_t {
    kRoot,      // the machine
    kPlatform,  // legacy (ISA) devices at fixed ports
    kAcpi,      // described by ACPI tables
    kPci,
    kStorage,   // block devices (ROADMAP 9.1)
};

[[nodiscard]] lib::StringView bus_name(Bus bus);

enum class State : uint8_t {
    kBound,        // a driver handles it
    kNoDriver,     // no driver matches it
    kUnsupported,  // a driver matched, but not this variant (m_status says why)
    kFailed,       // its driver's attach() or start() failed (m_status says why)
    kDetached,     // its driver let it go (management); attach() binds it again
    kUnused,       // present and described, but not used by the kernel
    kAbsent,       // looked for at its fixed place and not found
};

[[nodiscard]] lib::StringView state_name(State state);

enum class ResourceKind : uint8_t {
    kNone,
    kIoPorts,
    kMemory,
    kIrq,        // a PIC line
    kMsiVector,
    kBusRange,   // PCI buses behind a bridge
};

[[nodiscard]] lib::StringView resource_kind_name(ResourceKind kind);

struct Resource {
    ResourceKind m_kind = ResourceKind::kNone;
    uint64_t m_start = 0;
    uint64_t m_size = 0;  // ports, bytes, buses; 1 for an IRQ or a vector
};

// How a device's interrupts arrive.
enum class InterruptMode : uint8_t {
    kNone,
    kIrq,     // its own PIC line (a platform device)
    kIntx,    // a PCI pin on a shared PIC line
    kMsi,
    kMsiX,
    kPolled,  // it has a line, and its driver polls instead
};

[[nodiscard]] lib::StringView interrupt_mode_name(InterruptMode mode);

struct DeviceInfo {
    DeviceId m_id = kNoDevice;
    DeviceId m_parent = kNoDevice;
    Bus m_bus = Bus::kRoot;
    drivers::DeviceClass m_class = drivers::DeviceClass::kUnknown;
    State m_state = State::kNoDriver;
    bool m_can_detach = false;   // bound, and its driver supports detach()
    bool m_can_attach = false;   // unbound, and a driver matches it
    char m_name[kMaxName + 1] = {};                // "00:01.1", "ps2kbd", "ata0"
    char m_description[kMaxDescription + 1] = {};  // "Intel PIIX3 IDE controller"
    char m_driver[kMaxDriverName + 1] = {};        // "ata", "edu"; empty if none
    char m_status[kMaxStatusText + 1] = {};        // the driver's account, or why not
    // PCI functions only.
    uint16_t m_vendor = 0;
    uint16_t m_device = 0;
    uint8_t m_class_code = 0;
    uint8_t m_subclass = 0;
    uint8_t m_prog_if = 0;
    uint8_t m_revision = 0;
    uint8_t m_pci_bus = 0;
    uint8_t m_pci_device = 0;
    uint8_t m_pci_function = 0;
    // Its interrupt: the PIC line or the vector, and how many have arrived.
    InterruptMode m_interrupt_mode = InterruptMode::kNone;
    uint8_t m_irq = 0xFF;
    uint8_t m_vector = 0;
    uint64_t m_interrupts = 0;
    Resource m_resources[kMaxResources];
    uint8_t m_resource_count = 0;
};

enum class Status : uint8_t {
    kOk,
    kNotFound,      // no device with that id
    kFull,          // kMaxDevices records
    kNotBound,      // detach() of a device without a driver
    kAlreadyBound,  // attach() of a bound device
    kNoDriver,      // attach(): no driver matches it
    kNotSupported,  // its driver cannot detach, or the device is not a PCI function
    kDriverError,   // the driver refused (the record's status says why)
};

[[nodiscard]] lib::StringView status_name(Status status);

// ---- Building the registry (kmain) ------------------------------------------------------------

// The root ("system") and the bus nodes ("platform", "acpi", "pci"). Once.
void init();

// A device kmain set up itself: a legacy device at its fixed ports, with the
// built-in driver that drives it.
struct PlatformDevice {
    lib::StringView m_name;
    lib::StringView m_description;
    drivers::DeviceClass m_class = drivers::DeviceClass::kOther;
    lib::StringView m_driver;  // empty: none
    State m_state = State::kBound;
    lib::StringView m_status;
    InterruptMode m_interrupt_mode = InterruptMode::kNone;
    uint8_t m_irq = 0xFF;      // its PIC line, if any
    lib::Span<const Resource> m_resources;
    DeviceId m_parent = kNoDevice;  // kNoDevice: the platform node
};

[[nodiscard]] Status add_platform(const PlatformDevice& device, DeviceId& id);

// Changes a device's state and status line later (the PS/2 mouse when the
// desktop starts it). The driver name is kept unless `driver` is not empty.
[[nodiscard]] Status set_state(DeviceId id, State state, lib::StringView status,
                               lib::StringView driver = {});

// Changes how a platform device's interrupts arrive (its PIC line `irq`).
[[nodiscard]] Status set_interrupt(DeviceId id, InterruptMode mode, uint8_t irq);

// The devices ACPI describes: the processors and the APICs of the MADT, the
// HPET, the ACPI fixed hardware (ROADMAP 10.5, 10.6). After acpi::init().
void add_acpi_devices();

// One record per PCI function, with its BARs, interrupt and bus range. After
// pci::enumerate().
void add_pci_functions();

// The block devices of the storage registry (ROADMAP 9.1-9.3, 11.7): ATA disks
// under the IDE controller (if PCI has one), the disks of a PCI driver (VirtIO,
// AHCI) under its function, partitions under their disk. A device registered
// since the last call gets its record (or its old one back, by name); the
// record of one that was unregistered becomes kAbsent. The status line of a
// registered one shows its counters, and its interrupt is its controller's.
// Normal kernel code.
void sync_storage_devices();

// Offers every PCI function the drivers of the driver table that match it, in
// table order, until one attaches. Interrupts off, at boot. Logs each binding.
void bind_drivers();

// Starts the "devices" thread, which runs start() of every bound driver that
// has one, once the scheduler runs, then ends. False without memory; true and
// no thread when no driver needs it.
[[nodiscard]] bool start_late_thread();

// ---- Reading it -----------------------------------------------------------------------------

[[nodiscard]] size_t count();
// The `index`th record, in id order. False past the last.
[[nodiscard]] bool info(size_t index, DeviceInfo& out);
[[nodiscard]] bool find(DeviceId id, DeviceInfo& out);

struct Stats {
    size_t m_devices = 0;
    size_t m_bound = 0;
    size_t m_no_driver = 0;
    size_t m_failed = 0;        // kFailed and kUnsupported
    size_t m_pci_functions = 0;
    size_t m_drivers = 0;       // in the driver table
};

[[nodiscard]] Stats stats();

// The PCI function whose memory BAR contains physical `address` (the boot
// framebuffer's display controller), or kNoDevice. After add_pci_functions().
[[nodiscard]] DeviceId find_by_memory(uint64_t address);

// The driver table: name and description of driver `index`. False past the last.
[[nodiscard]] bool driver_info(size_t index, lib::StringView& name, lib::StringView& description);

// ---- Managing it ----------------------------------------------------------------------------

// The driver of PCI device `id` lets go of it (Driver::detach()); the device's
// interrupt and DMA memory are released whatever the driver left. Normal kernel
// code; may sleep.
[[nodiscard]] Status detach(DeviceId id);

// Offers PCI device `id`, unbound, to the drivers again, and runs start() of the
// one that takes it. Normal kernel code with interrupts on; may sleep.
[[nodiscard]] Status attach(DeviceId id);

}  // namespace valk::dev
