#pragma once

// The hardware driver framework (ROADMAP 10.7, ARCHITECTURE.md §7): the
// contract between a driver and the device manager (include/devices/manager.hpp,
// kernel/devices/).
//
// A driver is an object with a name, the class of device it serves and a match
// table. The device manager finds the devices (PCI enumeration, ROADMAP 10.2;
// the platform and ACPI devices kmain set up), offers each unbound one to the
// drivers whose table matches it, in the order of the driver table
// (kernel/devices/drivers.cpp), and records who took it. A driver never looks
// for its hardware itself and never touches what it was not given:
//
//   attach(device)   at boot, interrupts off: check the device, map what it
//                    needs, request its interrupt. kOk binds it; anything else
//                    leaves it unbound, and the manager releases whatever the
//                    driver took (interrupt, DMA buffers)
//   start(device)    once interrupts are on, in the manager's "devices" thread:
//                    work that waits for the device (a self-test). Optional
//   detach(device)   management (shell `devctl detach`, the Hardware window):
//                    let go of the device. Optional; kUnsupportedOperation if
//                    the driver cannot
//
// Everything a driver needs from the kernel comes through the PciDevice it is
// given: configuration space and the capability list, its BARs mapped (memory
// BARs as MMIO windows: the direct map below 4 GiB, an uncached mapping above,
// ROADMAP 11.1), bus mastering, its interrupt (MSI-X, MSI or shared INTx,
// ROADMAP 10.4), DMA buffers (physically contiguous, below 4 GiB, zeroed),
// sleeping, waiting for the device's completions (ROADMAP 11.6), its disks in
// the block device registry (11.7), and a status line the device manager
// shows. So a driver depends on this header, the block layer and the HAL only
// (dependencies point downward, ARCHITECTURE.md §1). The VirtIO block and AHCI
// drivers of ROADMAP 11 are built this way: a match table (1AF4:1001/1042, class
// 01:06:01), MSI-X, MSI or INTx, BAR windows for their registers, DMA buffers for
// their rings, command lists and bounce buffers, and add_disk() for each disk;
// the USB, audio and network drivers of later phases plug in the same way.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/mmio.hpp"
#include "drivers/block_device.hpp"
#include "drivers/net_device.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers {

// What a device is for, on every bus alike.
enum class DeviceClass : uint8_t {
    kUnknown,
    kSystem,               // the machine, chipset functions
    kBridge,
    kProcessor,
    kInterruptController,
    kTimer,
    kPower,                // ACPI fixed hardware
    kStorage,
    kNetwork,
    kDisplay,
    kMultimedia,           // audio and video
    kInput,
    kSerial,               // serial ports
    kSerialBus,            // USB, SMBus, FireWire
    kMemory,
    kOther,
};

[[nodiscard]] constexpr lib::StringView device_class_name(DeviceClass device_class) {
    switch (device_class) {
    case DeviceClass::kUnknown:
        return "unknown";
    case DeviceClass::kSystem:
        return "system";
    case DeviceClass::kBridge:
        return "bridge";
    case DeviceClass::kProcessor:
        return "processor";
    case DeviceClass::kInterruptController:
        return "interrupt controller";
    case DeviceClass::kTimer:
        return "timer";
    case DeviceClass::kPower:
        return "power management";
    case DeviceClass::kStorage:
        return "storage";
    case DeviceClass::kNetwork:
        return "network";
    case DeviceClass::kDisplay:
        return "display";
    case DeviceClass::kMultimedia:
        return "multimedia";
    case DeviceClass::kInput:
        return "input";
    case DeviceClass::kSerial:
        return "serial port";
    case DeviceClass::kSerialBus:
        return "serial bus";
    case DeviceClass::kMemory:
        return "memory";
    case DeviceClass::kOther:
        return "other";
    }
    return "unknown";
}

// The class of a PCI class code (PCI Code and ID Assignment 1.11).
[[nodiscard]] constexpr DeviceClass pci_device_class(uint8_t class_code, uint8_t subclass) {
    switch (class_code) {
    case 0x01:
        return DeviceClass::kStorage;
    case 0x02:
        return DeviceClass::kNetwork;
    case 0x03:
        return DeviceClass::kDisplay;
    case 0x04:
        return DeviceClass::kMultimedia;
    case 0x05:
        return DeviceClass::kMemory;
    case 0x06:
        return subclass == 0x00 ? DeviceClass::kSystem : DeviceClass::kBridge;
    case 0x07:
        return DeviceClass::kSerial;
    case 0x08:
        return subclass == 0x00   ? DeviceClass::kInterruptController
               : subclass == 0x02 ? DeviceClass::kTimer
                                  : DeviceClass::kSystem;
    case 0x09:
        return DeviceClass::kInput;
    case 0x0B:
        return DeviceClass::kProcessor;
    case 0x0C:
        return DeviceClass::kSerialBus;
    case 0x0D:
        return DeviceClass::kNetwork;
    default:
        return DeviceClass::kOther;
    }
}

enum class Status : uint8_t {
    kOk,
    kNotSupported,           // a variant the driver does not handle: the device stays unbound
    kNoResources,            // a BAR missing, unassigned or unreachable; no DMA memory
    kNoInterrupt,            // no interrupt could be given
    kDeviceError,            // the device did not behave as it must (a check or self-test)
    kTimeout,
    kUnsupportedOperation,   // detach() of a driver that cannot let go
    kBusy,
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNotSupported:
        return "not supported";
    case Status::kNoResources:
        return "resources unavailable";
    case Status::kNoInterrupt:
        return "no interrupt";
    case Status::kDeviceError:
        return "device error";
    case Status::kTimeout:
        return "timed out";
    case Status::kUnsupportedOperation:
        return "operation not supported";
    case Status::kBusy:
        return "busy";
    }
    return "unknown status";
}

// ---- PCI devices ---------------------------------------------------------------------------

inline constexpr uint16_t kAny = 0xFFFF;

// A match-table entry: every field kAny or equal to the function's.
struct PciMatch {
    uint16_t m_vendor = kAny;
    uint16_t m_device = kAny;
    uint16_t m_class = kAny;
    uint16_t m_subclass = kAny;
    uint16_t m_prog_if = kAny;
};

struct PciIdentity {
    uint16_t m_vendor = 0;
    uint16_t m_device = 0;
    uint16_t m_subsystem_vendor = 0;
    uint16_t m_subsystem = 0;
    uint8_t m_class = 0;
    uint8_t m_subclass = 0;
    uint8_t m_prog_if = 0;
    uint8_t m_revision = 0;
    uint8_t m_bus = 0;
    uint8_t m_device_number = 0;
    uint8_t m_function = 0;
};

[[nodiscard]] constexpr bool matches(const PciMatch& match, const PciIdentity& id) {
    const auto field = [](uint16_t want, uint16_t have) { return want == kAny || want == have; };
    return field(match.m_vendor, id.m_vendor) && field(match.m_device, id.m_device) &&
           field(match.m_class, id.m_class) && field(match.m_subclass, id.m_subclass) &&
           field(match.m_prog_if, id.m_prog_if);
}

[[nodiscard]] constexpr bool matches_any(lib::Span<const PciMatch> table, const PciIdentity& id) {
    for (const PciMatch& entry : table) {
        if (matches(entry, id)) {
            return true;
        }
    }
    return false;
}

enum class BarType : uint8_t {
    kNone,
    kIo,
    kMemory,
};

// A BAR as the driver uses it: an MMIO window for a memory BAR, a port range
// for an I/O BAR. m_bus_address is what the device sees (on a PC, physical).
struct BarMapping {
    BarType m_type = BarType::kNone;
    bool m_prefetchable = false;
    uint64_t m_bus_address = 0;
    uint64_t m_size = 0;
    arch::MmioWindow m_mmio;  // kMemory
    uint16_t m_io_base = 0;   // kIo
};

enum class InterruptKind : uint8_t {
    kNone,
    kIntx,  // the shared, level-triggered pin
    kMsi,
    kMsiX,
};

[[nodiscard]] constexpr lib::StringView interrupt_kind_name(InterruptKind kind) {
    switch (kind) {
    case InterruptKind::kNone:
        return "none";
    case InterruptKind::kIntx:
        return "INTx";
    case InterruptKind::kMsi:
        return "MSI";
    case InterruptKind::kMsiX:
        return "MSI-X";
    }
    return "unknown";
}

// A capability of the function's list, as the enumeration found it (ROADMAP
// 10.2): its ID and its offset in configuration space. VirtIO finds its
// vendor-specific structures this way (ROADMAP 11.2).
struct PciCapability {
    uint8_t m_id = 0;
    uint8_t m_offset = 0;
};

inline constexpr uint8_t kCapabilityVendorSpecific = 0x09;

// Called in interrupt context (interrupts off, no blocking, no allocation, no
// log): it must clear its device's interrupt condition before it returns.
using InterruptHandler = void (*)(void* context);

// What PciDevice::wait_until() waits for: true once it holds. Called with
// interrupts off; must not block. ROADMAP 11.6.
using WaitCondition = bool (*)(void* context);

// Memory the device reaches by DMA: physically contiguous, below 4 GiB, zeroed
// when allocated, mapped for the CPU through the direct map.
struct DmaBuffer {
    uint64_t m_bus_address = 0;
    lib::Span<uint8_t> m_bytes;
};

// What the device manager gives a driver of one PCI function.
class PciDevice {
public:
    [[nodiscard]] virtual const PciIdentity& identity() const = 0;
    // The device's name in the registry ("00:04.0"), for the driver's log lines.
    [[nodiscard]] virtual lib::StringView name() const = 0;

    // Configuration space (aligned accesses inside it; others read all ones).
    [[nodiscard]] virtual uint8_t read8(uint16_t offset) const = 0;
    [[nodiscard]] virtual uint16_t read16(uint16_t offset) const = 0;
    [[nodiscard]] virtual uint32_t read32(uint16_t offset) const = 0;
    virtual void write8(uint16_t offset, uint8_t value) = 0;
    virtual void write16(uint16_t offset, uint16_t value) = 0;
    virtual void write32(uint16_t offset, uint32_t value) = 0;

    // The capability list, in list order, as the enumeration found it.
    [[nodiscard]] virtual lib::Span<const PciCapability> capabilities() const = 0;

    // BAR `index` (0-5), mapped, with the function's memory or I/O decoding
    // turned on for it: a memory BAR through the direct map below 4 GiB, or
    // mapped uncached above it (mm::map_mmio(), ROADMAP 11.1). kNoResources if
    // it is absent, unassigned (base 0), or cannot be mapped.
    [[nodiscard]] virtual Status map_bar(uint8_t index, BarMapping& out) = 0;
    // The function's bus-master bit: needed for DMA (and set by MSI and MSI-X).
    virtual void set_bus_master(bool enabled) = 0;

    // The function's interrupt for `handler`: the best of MSI-X, MSI and INTx
    // from `best` down that works; `granted` says which. One per device.
    [[nodiscard]] virtual Status request_interrupt(InterruptHandler handler, void* context,
                                                   InterruptKind best, InterruptKind& granted) = 0;
    virtual void release_interrupt() = 0;
    // The CPU vector of the granted interrupt (MSI's, or 32 + the INTx line).
    [[nodiscard]] virtual uint8_t interrupt_vector() const = 0;

    // DMA memory: at least `bytes`, in whole pages; at most kMaxDmaBuffers at
    // once (16 since ROADMAP 11.8: an AHCI controller takes two per port).
    static constexpr size_t kMaxDmaBuffers = 16;
    [[nodiscard]] virtual Status allocate_dma(size_t bytes, DmaBuffer& out) = 0;
    virtual void free_dma(DmaBuffer& buffer) = 0;

    // Sleeps the calling thread (start() and detach() only: attach() runs
    // before the scheduler, with interrupts off).
    virtual void sleep_ms(uint32_t ms) = 0;

    // ---- Waiting for the device (ROADMAP 11.6) ----------------------------------------------
    //
    // True as soon as done(context) holds, false once `timeout_ms` passed
    // without it. In a thread, once the scheduler runs and with interrupts on,
    // the caller sleeps between checks and wake_waiters() ends the sleep; it
    // also looks again every so often, so a lost interrupt costs time, not the
    // request. Its process cannot end it meanwhile (sched::TerminationHold): a
    // request the driver handed the device is always seen through. Otherwise (at
    // boot: attach(), the partition scan and the mounts that follow, with
    // interrupts off) it polls done(), which may look at the device itself, with
    // the time measured on the PIT's counter.
    [[nodiscard]] virtual bool wait_until(WaitCondition done, void* context,
                                          uint32_t timeout_ms) = 0;
    // Wakes the threads in wait_until() for this device. Any context: the
    // interrupt handler calls it.
    virtual void wake_waiters() = 0;

    // ---- Disks (ROADMAP 11.7, 11.10) --------------------------------------------------------
    //
    // Registers `disk` with the block device registry, which runs its init():
    // named after its kind (vblk0, sata0), or as it was called before when the
    // driver registers it again after a detach. The device registry shows it
    // under this device; the boot (or the attach() that follows) scans its
    // partitions and mounts its FAT32 volumes. `name` gets its name. kDeviceError
    // if its init() fails, kNoResources if the registry is full. At most
    // kMaxDisks per device.
    static constexpr size_t kMaxDisks = 8;
    [[nodiscard]] virtual Status add_disk(block::BlockDevice& disk, lib::StringView& name) = 0;
    // Unregisters every disk add_disk() registered, with their partitions.
    // kBusy, and nothing changed, while one of them or a partition is in use
    // (a mounted volume, a device open for I/O). Normal kernel code.
    [[nodiscard]] virtual Status remove_disks() = 0;

    // ---- Network interfaces (ROADMAP 12.2) ---------------------------------------------------
    //
    // Registers `device` with the network stack (include/net/net.hpp), which
    // names it eth0, eth1, ... (the same name again when the driver registers
    // the same object after a detach) and configures it (DHCP, or the kernel
    // command line's address). `name` gets its name. kNoResources if the stack
    // has no free interface. At most kMaxNetifs per device.
    static constexpr size_t kMaxNetifs = 2;
    [[nodiscard]] virtual Status add_netif(net::NetDevice& device, lib::StringView& name) = 0;
    // Unregisters every interface add_netif() registered: the stack stops using
    // the device before this returns. Normal kernel code.
    virtual void remove_netifs() = 0;

    // The driver's one-line account of the device, which the device manager
    // shows ("MSI vector 0x40, self-test passed"). Cut to its length limit.
    virtual void set_status(lib::StringView text) = 0;
    // A line for the kernel log about the device ("dev: 00:04.0: <text>"):
    // what the driver found (features, ports, capacity). Not in interrupt
    // context. ROADMAP 11.5.
    virtual void log_line(lib::StringView text) = 0;

protected:
    ~PciDevice() = default;
};

// A driver. Instances are static (constinit); the device manager's table
// lists them.
class Driver {
public:
    constexpr Driver(lib::StringView name, lib::StringView description, DeviceClass serves,
                     lib::Span<const PciMatch> pci_matches)
        : m_name(name), m_description(description), m_class(serves), m_pci_matches(pci_matches) {}

    Driver(const Driver&) = delete;
    Driver& operator=(const Driver&) = delete;

    [[nodiscard]] constexpr lib::StringView name() const { return m_name; }
    [[nodiscard]] constexpr lib::StringView description() const { return m_description; }
    [[nodiscard]] constexpr DeviceClass serves() const { return m_class; }
    [[nodiscard]] constexpr lib::Span<const PciMatch> pci_matches() const { return m_pci_matches; }

    // Above. attach() may refuse with kNotSupported, and the next driver in the
    // table that matches gets its turn.
    [[nodiscard]] virtual Status attach(PciDevice& device) = 0;
    [[nodiscard]] virtual Status start(PciDevice& device) {
        static_cast<void>(device);
        return Status::kOk;
    }
    [[nodiscard]] virtual bool has_start() const { return false; }
    [[nodiscard]] virtual Status detach(PciDevice& device) {
        static_cast<void>(device);
        return Status::kUnsupportedOperation;
    }
    [[nodiscard]] virtual bool can_detach() const { return false; }

protected:
    ~Driver() = default;

private:
    lib::StringView m_name;
    lib::StringView m_description;
    DeviceClass m_class;
    lib::Span<const PciMatch> m_pci_matches;
};

}  // namespace valk::drivers
