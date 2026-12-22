#pragma once

// The partition registry (ROADMAP 9.3, ARCHITECTURE.md §7): finds the MBR
// partitions of a disk (storage/mbr.hpp) and registers each primary one as a
// block device of its own, a drivers::block::Partition named after the disk
// and the entry's slot: ata0p1 to ata0p4. A partition is read and written
// like any device, through the storage I/O manager (storage/io.hpp) with its
// id, in sectors and bytes relative to its start; a request past its end is
// refused (kOutOfRange), and its disk's lock covers it.
//
// - scan() reads a disk's sector 0, parses it and registers every accepted
//   primary partition. Extended partitions are recorded but not registered,
//   and the logical partitions in them are not read. A partition table that
//   is not MBR (GPT, a volume boot record) registers nothing. Scanning a disk
//   again first removes its partitions (kBusy while one is in use).
// - Whole disks only: a partition is never scanned.
// - A disk with registered partitions stays open (registry.hpp): its
//   unregistration, and destroy_ram_disk(), answer kBusy until
//   remove_partitions() has unregistered them.
// - scan_all(), from kmain after the ATA probe, scans every disk then
//   registered.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "storage/io.hpp"
#include "storage/mbr.hpp"
#include "storage/registry.hpp"

namespace valk::storage {

// Disks whose scan is remembered, and partition devices in all (8 each before
// ROADMAP 11.10).
inline constexpr size_t kMaxScannedDisks = 16;
inline constexpr size_t kMaxPartitionDevices = 16;

enum class PartitionState : uint8_t {
    kEmpty,          // an unused table entry
    kRegistered,     // a block device: m_id, m_name
    kExtended,       // an extended partition: recorded, its logical partitions not read
    kRejected,       // m_entry.m_check says why
    kNotRegistered,  // accepted, but its registration failed: m_status says why
};

[[nodiscard]] constexpr lib::StringView partition_state_name(PartitionState state) {
    switch (state) {
    case PartitionState::kEmpty:
        return "empty";
    case PartitionState::kRegistered:
        return "registered";
    case PartitionState::kExtended:
        return "extended (logicals not read)";
    case PartitionState::kRejected:
        return "rejected";
    case PartitionState::kNotRegistered:
        return "not registered";
    }
    return "unknown";
}

// One entry of a scanned disk's table.
struct PartitionInfo {
    DeviceId m_disk = kNoDevice;
    DeviceName m_disk_name;
    mbr::Entry m_entry;  // slot, status, type, start, sector count, check
    PartitionState m_state = PartitionState::kEmpty;
    DeviceId m_id = kNoDevice;  // kRegistered: the partition's device
    DeviceName m_name;          // kRegistered: its name
    Status m_status = Status::kOk;  // kNotRegistered: the registry's answer
};

// What scanning one disk found.
struct DiskScan {
    DeviceId m_disk = kNoDevice;
    DeviceName m_name;
    uint64_t m_sector_count = 0;
    uint32_t m_sector_size = 0;
    io::Result m_read;  // reading sector 0
    mbr::TableKind m_kind = mbr::TableKind::kNone;
    uint32_t m_disk_signature = 0;
    uint32_t m_entries = 0;     // non-empty table entries
    uint32_t m_registered = 0;  // partitions registered as devices
};

// Scans disk `disk`. kOk when sector 0 was read, whatever it held (out.m_kind);
// kNotFound (no such device), kInvalidArgument (a partition), kBusy (another
// scan runs, or a partition of the earlier scan is in use), kFull (kMaxScannedDisks
// remembered), kIoError (reading sector 0 failed: out.m_read). Not in
// interrupt context.
[[nodiscard]] Status scan(DeviceId disk, DiskScan& out);

// Scans every registered disk not scanned yet, logging what it finds.
// Returns how many it scanned.
size_t scan_all();

// Unregisters the partitions of `disk` and forgets its scan. kOk (also when
// it was never scanned), or kBusy (a partition is open; nothing changes).
[[nodiscard]] Status remove_partitions(DeviceId disk);

// The remembered scans, in the order they were made.
[[nodiscard]] size_t scanned_disk_count();
[[nodiscard]] bool scanned_disk_at(size_t index, DiskScan& out);
[[nodiscard]] bool find_scan(DeviceId disk, DiskScan& out);

// Entry `slot` (1-4) of the table of scanned disk `index`.
[[nodiscard]] bool partition_entry(size_t index, uint32_t slot, PartitionInfo& out);

// The entry behind a registered partition device.
[[nodiscard]] bool partition_of(DeviceId id, PartitionInfo& out);

}  // namespace valk::storage
