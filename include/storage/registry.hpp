#pragma once

// The block device registry (ROADMAP 9.1, ARCHITECTURE.md §7): the one list
// of the kernel's block devices. Drivers bring a device; the registry
// initializes it, gives it an id and a name, and hands it to users.
//
// - Ids are 1, 2, 3, ... in registration order and are never reused during a
//   boot, so an id held after its device went finds nothing instead of another
//   device. Names come from the device's kind and a per-kind counter, also
//   never reused: ram0, ram1, ata0 (drivers/block_device.hpp, kind_prefix()).
//   A device may instead be registered under a name of its own (ROADMAP 9.3:
//   partitions are ata0p1, ata0p2, ...); no two registered devices share a
//   name, and such a name comes back if its device is registered again.
// - A device whose init() fails is not registered and uses no id; the caller
//   learns the device's status.
// - The same device object cannot be registered twice.
// - I/O goes through open() and close(): an open device cannot be unregistered
//   (kBusy), so a user's device pointer stays valid until it closes.
//
// A fixed table of kMaxDevices slots: nothing is allocated. The table is
// guarded with interrupts off (one CPU, ARCHITECTURE.md §2); a device's
// init() runs with interrupts as the caller had them, since a hardware probe
// may wait.

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"

namespace valk::storage {

using DeviceId = uint32_t;
inline constexpr DeviceId kNoDevice = 0;

// 16 since ROADMAP 9.3 (8 before): partitions are devices too. 32 since 11.10:
// VirtIO and SATA disks and their partitions join the ATA and RAM disks.
inline constexpr size_t kMaxDevices = 32;
// "vblk" and a counter below 10^11: enough for any boot.
inline constexpr size_t kMaxNameLength = 15;
using DeviceName = lib::FixedString<kMaxNameLength>;

enum class Status : uint8_t {
    kOk,
    kFull,               // kMaxDevices are registered
    kAlreadyRegistered,  // this device object is registered (or being registered)
    kInitFailed,         // the device's init() failed; see its status
    kNotFound,           // no registered device has this id or name
    kBusy,               // the device is open
    kNoMemory,           // ram_disks.hpp: the heap is exhausted
    kInvalidArgument,    // ram_disks.hpp: a size or sector size the disk cannot have
    kTooManyRamDisks,    // ram_disks.hpp: kMaxRamDisks exist
    kNameTaken,          // another registered device has this name (ROADMAP 9.3)
    kIoError,            // partitions.hpp: reading the partition table failed (9.3)
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kFull:
        return "device table full";
    case Status::kAlreadyRegistered:
        return "device already registered";
    case Status::kInitFailed:
        return "device initialization failed";
    case Status::kNotFound:
        return "no such device";
    case Status::kBusy:
        return "device is open";
    case Status::kNoMemory:
        return "out of memory";
    case Status::kInvalidArgument:
        return "invalid argument";
    case Status::kTooManyRamDisks:
        return "too many RAM disks";
    case Status::kNameTaken:
        return "device name in use";
    case Status::kIoError:
        return "device I/O failed";
    }
    return "unknown status";
}

// What the registry knows about a device: a copy, safe to keep. m_device stays
// valid only while the device is registered; to use it, open() it.
struct DeviceEntry {
    DeviceId m_id = kNoDevice;
    DeviceName m_name;
    drivers::block::BlockDevice* m_device = nullptr;
    uint32_t m_users = 0;  // open() calls without their close()
};

struct Stats {
    uint64_t m_registered = 0;    // registrations that succeeded
    uint64_t m_unregistered = 0;
    uint64_t m_init_failures = 0;
    uint64_t m_refused = 0;       // full table or a duplicate
    uint64_t m_devices = 0;       // registered now
};

// Empties the table. Once, from kmain, before any driver registers a device.
void init();

[[nodiscard]] bool ready();

// Initializes `device` (BlockDevice::init()) and registers it under a new id,
// returned in `id`. kInitFailed if init() fails, with its status in
// `device_status` (kOk otherwise); kAlreadyRegistered; kFull.
[[nodiscard]] Status register_device(drivers::block::BlockDevice& device, DeviceId& id,
                                     drivers::block::Status& device_status);

// The same under the name `name` instead of one from the device's kind: 1 to
// kMaxNameLength lowercase letters and digits (kInvalidArgument otherwise),
// used by no registered device (kNameTaken). ROADMAP 9.3.
[[nodiscard]] Status register_device(drivers::block::BlockDevice& device, lib::StringView name,
                                     DeviceId& id, drivers::block::Status& device_status);

// Removes a device from the registry (a driver whose device went, or the
// owner of a RAM disk). kNotFound, or kBusy while it is open. The device
// object itself belongs to its driver.
[[nodiscard]] Status unregister_device(DeviceId id);

// The entry for `id`, or for the name `name`. kNotFound if there is none.
[[nodiscard]] Status lookup(DeviceId id, DeviceEntry& out);
[[nodiscard]] Status lookup(lib::StringView name, DeviceEntry& out);

// The registered devices in id order: entry `index`, false past the last.
[[nodiscard]] size_t device_count();
[[nodiscard]] bool device_at(size_t index, DeviceEntry& out);

// The device `id` for I/O. Each open() that returns kOk needs one close().
[[nodiscard]] Status open(DeviceId id, drivers::block::BlockDevice*& device);
void close(DeviceId id);

[[nodiscard]] Stats stats();

}  // namespace valk::storage
