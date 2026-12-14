// The partition registry (ROADMAP 9.3, storage/partitions.hpp).

#include "storage/partitions.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "drivers/block_device.hpp"
#include "drivers/partition.hpp"
#include "lib/new.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "storage/io.hpp"
#include "storage/mbr.hpp"
#include "storage/registry.hpp"

namespace valk::storage {

namespace {

namespace block = drivers::block;

constexpr size_t kNoSlot = kMaxPartitionDevices;

struct DeviceSlot {
    block::Partition m_device;
    bool m_used = false;
};

// A scanned disk. m_complete: filled in, and listed; set and cleared with
// interrupts off, so a listing never copies a record a scan is writing.
struct DiskRecord {
    bool m_used = false;
    bool m_complete = false;
    DiskScan m_scan;
    PartitionInfo m_entries[mbr::kEntries];
    size_t m_device_slot[mbr::kEntries] = {kNoSlot, kNoSlot, kNoSlot, kNoSlot};
};

struct Partitions {
    DiskRecord m_disks[kMaxScannedDisks];
    DeviceSlot m_devices[kMaxPartitionDevices];
    bool m_busy = false;  // a scan or a removal runs
    // Sector 0 of the disk being scanned (used only while m_busy).
    alignas(64) uint8_t m_sector[block::kMaxSectorSize] = {};
};

constinit Partitions partitions;

// One scan or removal at a time: they share the sector buffer and the slots.
class Exclusive {
public:
    Exclusive() {
        const arch::InterruptGuard guard;
        if (!partitions.m_busy) {
            partitions.m_busy = true;
            m_owned = true;
        }
    }
    ~Exclusive() {
        if (m_owned) {
            const arch::InterruptGuard guard;
            partitions.m_busy = false;
        }
    }
    Exclusive(const Exclusive&) = delete;
    Exclusive& operator=(const Exclusive&) = delete;

    [[nodiscard]] bool owned() const { return m_owned; }

private:
    bool m_owned = false;
};

DiskRecord* find_record(DeviceId disk) {
    for (DiskRecord& record : partitions.m_disks) {
        if (record.m_used && record.m_scan.m_disk == disk) {
            return &record;
        }
    }
    return nullptr;
}

// Whether `record` is listed: complete, and its disk still registered (ids
// are never reused). With interrupts off.
bool visible(const DiskRecord& record) {
    DeviceEntry entry;
    return record.m_used && record.m_complete &&
           storage::lookup(record.m_scan.m_disk, entry) == Status::kOk;
}

// The visible record `index` in disk id order. With interrupts off.
const DiskRecord* visible_at(size_t index) {
    for (const DiskRecord& record : partitions.m_disks) {
        if (!visible(record)) {
            continue;
        }
        size_t before = 0;
        for (const DiskRecord& other : partitions.m_disks) {
            if (visible(other) && other.m_scan.m_disk < record.m_scan.m_disk) {
                ++before;
            }
        }
        if (before == index) {
            return &record;
        }
    }
    return nullptr;
}

// Unregisters the record's partitions and frees it: all or nothing. kOk or
// kBusy. Under Exclusive.
Status remove_record(DiskRecord& record) {
    const arch::InterruptGuard guard;
    for (size_t i = 0; i < mbr::kEntries; ++i) {
        DeviceEntry entry;
        const PartitionInfo& info = record.m_entries[i];
        if (info.m_state == PartitionState::kRegistered &&
            storage::lookup(info.m_id, entry) == Status::kOk && entry.m_users != 0) {
            return Status::kBusy;
        }
    }
    record.m_complete = false;
    for (size_t i = 0; i < mbr::kEntries; ++i) {
        PartitionInfo& info = record.m_entries[i];
        if (info.m_state != PartitionState::kRegistered) {
            continue;
        }
        // Interrupts stay off from the check above: nothing opened it since.
        const Status status = storage::unregister_device(info.m_id);
        VALK_ASSERT(status == Status::kOk, "partitions: a free partition did not unregister");
        partitions.m_devices[record.m_device_slot[i]].m_used = false;
        record.m_device_slot[i] = kNoSlot;
        storage::close(record.m_scan.m_disk);  // the partition's hold on its disk
        info.m_state = PartitionState::kEmpty;
    }
    record.m_used = false;
    return Status::kOk;
}

// A free record, or one whose disk has gone (such a disk had no partitions
// registered: they keep it registered). Under Exclusive.
DiskRecord* free_record() {
    for (DiskRecord& record : partitions.m_disks) {
        if (!record.m_used) {
            return &record;
        }
    }
    for (DiskRecord& record : partitions.m_disks) {
        DeviceEntry entry;
        if (storage::lookup(record.m_scan.m_disk, entry) != Status::kOk) {
            const arch::InterruptGuard guard;
            record.m_complete = false;
            record.m_used = false;
            return &record;
        }
    }
    return nullptr;
}

// Registers the accepted primary entry in `info` as a partition device.
void register_partition(block::BlockDevice& disk, DeviceId disk_id, PartitionInfo& info,
                        size_t& slot_out) {
    size_t slot = kNoSlot;
    for (size_t i = 0; i < kMaxPartitionDevices; ++i) {
        if (!partitions.m_devices[i].m_used) {
            slot = i;
            break;
        }
    }
    if (slot == kNoSlot) {
        info.m_state = PartitionState::kNotRegistered;
        info.m_status = Status::kFull;
        return;
    }
    // The partition keeps its disk open while it is registered.
    block::BlockDevice* parent = nullptr;
    if (storage::open(disk_id, parent) != Status::kOk) {
        info.m_state = PartitionState::kNotRegistered;
        info.m_status = Status::kNotFound;
        return;
    }
    VALK_ASSERT(parent == &disk, "partitions: the disk changed during its scan");
    // A fresh object: the slot may have served an earlier partition.
    block::Partition* const partition =
        new (&partitions.m_devices[slot].m_device) block::Partition{};
    partition->attach(*parent, info.m_entry.m_start, info.m_entry.m_count, false,
                      mbr::type_name(info.m_entry.m_type));
    DeviceName name;
    name.format("%sp%u", info.m_disk_name.view(), info.m_entry.m_slot);
    DeviceId id = kNoDevice;
    block::Status device_status = block::Status::kOk;
    const Status status = storage::register_device(*partition, name.view(), id, device_status);
    if (status != Status::kOk) {
        storage::close(disk_id);
        info.m_state = PartitionState::kNotRegistered;
        info.m_status = status;
        return;
    }
    partitions.m_devices[slot].m_used = true;
    slot_out = slot;
    info.m_state = PartitionState::kRegistered;
    info.m_id = id;
    info.m_name = name;
}

void log_scan(const DiskRecord& record) {
    const DiskScan& scan = record.m_scan;
    if (!scan.m_read.ok()) {
        log::warn("partitions: %s: reading sector 0 failed: %s (%s)", scan.m_name.view(),
                  io::status_name(scan.m_read.m_status),
                  drivers::block::status_name(scan.m_read.m_device));
        return;
    }
    if (scan.m_kind != mbr::TableKind::kMbr) {
        log::info("partitions: %s: %s", scan.m_name.view(), mbr::table_kind_name(scan.m_kind));
        return;
    }
    log::info("partitions: %s: MBR, disk signature 0x%08X, %u entries, %u partitions registered",
              scan.m_name.view(), scan.m_disk_signature, scan.m_entries, scan.m_registered);
    const uint32_t shift = block::sector_shift(scan.m_sector_size);
    for (const PartitionInfo& info : record.m_entries) {
        const mbr::Entry& entry = info.m_entry;
        if (info.m_state == PartitionState::kEmpty) {
            continue;
        }
        log::print("partitions: %s entry %u: type 0x%02X %s%s, sectors %u-%u (%u KiB): ",
                   scan.m_name.view(), entry.m_slot, entry.m_type, mbr::type_name(entry.m_type),
                   entry.bootable() ? ", bootable" : "", entry.m_start,
                   entry.end() - (entry.m_count != 0 ? 1 : 0),
                   (uint64_t{entry.m_count} << shift) >> 10);
        switch (info.m_state) {
        case PartitionState::kRegistered:
            log::print("%s (device %u)\n", info.m_name.view(), info.m_id);
            break;
        case PartitionState::kRejected:
            log::print("%s\n", mbr::entry_check_name(entry.m_check));
            break;
        case PartitionState::kNotRegistered:
            log::print("not registered: %s\n", status_name(info.m_status));
            break;
        case PartitionState::kExtended:
        case PartitionState::kEmpty:
            log::print("%s\n", partition_state_name(info.m_state));
            break;
        }
    }
}

// scan() with the disk open and Exclusive held.
Status scan_open(DeviceId disk, block::BlockDevice& device, DiskScan& out) {
    if (device.info().m_kind == block::Kind::kPartition) {
        return Status::kInvalidArgument;
    }
    if (DiskRecord* const earlier = find_record(disk); earlier != nullptr) {
        if (remove_record(*earlier) != Status::kOk) {
            return Status::kBusy;
        }
    }
    DiskRecord* const record = free_record();
    if (record == nullptr) {
        return Status::kFull;
    }
    record->m_used = true;
    record->m_complete = false;
    for (size_t i = 0; i < mbr::kEntries; ++i) {
        record->m_entries[i] = PartitionInfo{};
        record->m_device_slot[i] = kNoSlot;
    }

    const lib::Span<uint8_t> sector{partitions.m_sector, device.sector_size()};
    out.m_read = io::read_sectors(disk, 0, 1, sector);
    if (out.m_read.ok()) {
        const mbr::Table table = mbr::parse(
            lib::Span<const uint8_t>{partitions.m_sector, mbr::kSectorBytes}, out.m_sector_count);
        out.m_kind = table.m_kind;
        out.m_disk_signature = table.m_disk_signature;
        out.m_entries = table.m_used;
        // A GPT's protective entry is listed (rejected); other non-tables list nothing.
        const bool listed = table.m_kind == mbr::TableKind::kMbr ||
                            table.m_kind == mbr::TableKind::kGptProtective;
        for (size_t i = 0; i < mbr::kEntries; ++i) {
            PartitionInfo& info = record->m_entries[i];
            info.m_disk = disk;
            info.m_disk_name = out.m_name;
            info.m_entry = table.m_entries[i];
            if (!listed || info.m_entry.m_type == mbr::kTypeEmpty) {
                info.m_state = PartitionState::kEmpty;
            } else if (info.m_entry.m_check != mbr::EntryCheck::kAccepted) {
                info.m_state = PartitionState::kRejected;
            } else if (info.m_entry.extended()) {
                info.m_state = PartitionState::kExtended;
            } else {
                register_partition(device, disk, info, record->m_device_slot[i]);
                if (info.m_state == PartitionState::kRegistered) {
                    ++out.m_registered;
                }
            }
        }
    }
    {
        const arch::InterruptGuard guard;
        record->m_scan = out;
        record->m_complete = true;
    }
    log_scan(*record);
    return out.m_read.ok() ? Status::kOk : Status::kIoError;
}

}  // namespace

Status scan(DeviceId disk, DiskScan& out) {
    out = DiskScan{};
    out.m_disk = disk;
    if (!storage::ready()) {
        return Status::kNotFound;
    }
    const Exclusive exclusive;
    if (!exclusive.owned()) {
        return Status::kBusy;
    }
    DeviceEntry entry;
    block::BlockDevice* device = nullptr;
    if (storage::lookup(disk, entry) != Status::kOk ||
        storage::open(disk, device) != Status::kOk) {
        return Status::kNotFound;
    }
    out.m_name = entry.m_name;
    out.m_sector_count = device->sector_count();
    out.m_sector_size = device->sector_size();
    const Status status = scan_open(disk, *device, out);
    storage::close(disk);
    return status;
}

size_t scan_all() {
    if (!storage::ready()) {
        return 0;
    }
    DeviceId disks[kMaxDevices] = {};
    size_t count = 0;
    {
        // Interrupts off: no device goes while its entry is looked at.
        const arch::InterruptGuard guard;
        DeviceEntry entry;
        for (size_t i = 0; storage::device_at(i, entry) && count < kMaxDevices; ++i) {
            if (entry.m_device->info().m_kind != block::Kind::kPartition &&
                find_record(entry.m_id) == nullptr) {
                disks[count++] = entry.m_id;
            }
        }
    }
    size_t scanned = 0;
    for (size_t i = 0; i < count; ++i) {
        DiskScan result;
        const Status status = scan(disks[i], result);
        if (status == Status::kOk || status == Status::kIoError) {
            ++scanned;
        } else {
            log::warn("partitions: device %u not scanned: %s", disks[i], status_name(status));
        }
    }
    return scanned;
}

Status remove_partitions(DeviceId disk) {
    const Exclusive exclusive;
    if (!exclusive.owned()) {
        return Status::kBusy;
    }
    DiskRecord* const record = find_record(disk);
    return record != nullptr ? remove_record(*record) : Status::kOk;
}

size_t scanned_disk_count() {
    const arch::InterruptGuard guard;
    size_t count = 0;
    for (const DiskRecord& record : partitions.m_disks) {
        if (visible(record)) {
            ++count;
        }
    }
    return count;
}

bool scanned_disk_at(size_t index, DiskScan& out) {
    const arch::InterruptGuard guard;
    const DiskRecord* const record = visible_at(index);
    if (record == nullptr) {
        return false;
    }
    out = record->m_scan;
    return true;
}

bool find_scan(DeviceId disk, DiskScan& out) {
    const arch::InterruptGuard guard;
    for (const DiskRecord& record : partitions.m_disks) {
        if (visible(record) && record.m_scan.m_disk == disk) {
            out = record.m_scan;
            return true;
        }
    }
    return false;
}

bool partition_entry(size_t index, uint32_t slot, PartitionInfo& out) {
    if (slot < 1 || slot > mbr::kEntries) {
        return false;
    }
    const arch::InterruptGuard guard;
    const DiskRecord* const record = visible_at(index);
    if (record == nullptr) {
        return false;
    }
    out = record->m_entries[slot - 1];
    return true;
}

bool partition_of(DeviceId id, PartitionInfo& out) {
    const arch::InterruptGuard guard;
    for (const DiskRecord& record : partitions.m_disks) {
        if (!visible(record)) {
            continue;
        }
        for (const PartitionInfo& info : record.m_entries) {
            if (info.m_state == PartitionState::kRegistered && info.m_id == id) {
                out = info;
                return true;
            }
        }
    }
    return false;
}

}  // namespace valk::storage
