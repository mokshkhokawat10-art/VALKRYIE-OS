// The block device services of include/sys/storage.hpp (ROADMAP 9.2, 9.3): the
// registry's devices, disks and their partitions, and reads, copied out as
// plain data. Reads go through the storage I/O manager (storage/io.hpp).

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "lib/fixed_string.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "storage/io.hpp"
#include "storage/mbr.hpp"
#include "storage/partitions.hpp"
#include "storage/registry.hpp"
#include "sys/storage.hpp"
#include "sys/types.hpp"

namespace valk::sys {

namespace block = drivers::block;
namespace io = storage::io;
namespace mbr = storage::mbr;

namespace {

// An I/O manager answer as a service status: refusals are invalid arguments.
Status status_of(io::Status status) {
    switch (status) {
    case io::Status::kOk:
        return Status::kOk;
    case io::Status::kNotReady:
        return Status::kNotReady;
    case io::Status::kNotFound:
        return Status::kNotFound;
    case io::Status::kDeviceError:
    case io::Status::kLockTimeout:
        return Status::kIoError;
    case io::Status::kZeroLength:
    case io::Status::kTooLarge:
    case io::Status::kOutOfRange:
    case io::Status::kBadBufferSize:
    case io::Status::kBadBuffer:
    case io::Status::kReadOnly:
        return Status::kInvalidArgument;
    }
    return Status::kIoError;
}

// The device `id` as the I/O manager sees it.
Status lookup_device(storage::DeviceId id, io::DeviceInfo& out) {
    const io::Status status = io::device_info(id, out);
    return status == io::Status::kNotReady ? Status::kNotReady
           : status == io::Status::kOk     ? Status::kOk
                                           : Status::kNotFound;
}

void fill_device(const io::DeviceInfo& info, BlockDeviceInfo& out) {
    out = BlockDeviceInfo{};
    out.m_id = info.m_id;
    copy_string(info.m_name.view(), out.m_name);
    copy_string(block::kind_name(info.m_kind), out.m_kind);
    copy_string(info.m_model, out.m_model);
    out.m_sector_size = info.m_geometry.m_sector_size;
    out.m_sector_count = info.m_geometry.m_sector_count;
    out.m_read_only = (info.m_capabilities & block::kCapabilityWrite) == 0;
    out.m_flush = (info.m_capabilities & block::kCapabilityFlush) != 0;
    out.m_dma = (info.m_capabilities & block::kCapabilityDma) != 0;
    out.m_interrupts = (info.m_capabilities & block::kCapabilityInterrupts) != 0;
    out.m_reads = info.m_block.m_reads;
    out.m_writes = info.m_block.m_writes;
    out.m_refused = info.m_block.m_refused;
    out.m_errors = info.m_block.m_errors;
}

lib::StringView table_text(const storage::DiskScan& scan) {
    return scan.m_read.ok() ? mbr::table_kind_name(scan.m_kind) : "sector 0 unreadable";
}

Status fill_disk(storage::DeviceId id, DiskInfo& out) {
    io::DeviceInfo info;
    if (const Status status = lookup_device(id, info); status != Status::kOk) {
        return status;
    }
    out = DiskInfo{};
    fill_device(info, out.m_device);
    copy_string(info.m_disk_name.view(), out.m_disk);
    out.m_disk_start = info.m_disk_start;
    if (info.is_partition()) {
        out.m_partition = true;
        storage::PartitionInfo partition;
        if (storage::partition_of(id, partition)) {
            out.m_bootable = partition.m_entry.bootable();
            out.m_slot = partition.m_entry.m_slot;
            out.m_type = partition.m_entry.m_type;
        }
    } else if (storage::DiskScan scan; storage::find_scan(id, scan)) {
        out.m_scanned = true;
        copy_string(table_text(scan), out.m_table);
        out.m_disk_signature = scan.m_disk_signature;
        out.m_table_entries = scan.m_entries;
        out.m_partitions = scan.m_registered;
    }
    const io::Counters& counters = info.m_counters;
    out.m_io_reads = counters.m_reads;
    out.m_io_writes = counters.m_writes;
    out.m_io_flushes = counters.m_flushes;
    out.m_bytes_read = counters.m_bytes_read;
    out.m_bytes_written = counters.m_bytes_written;
    out.m_requests = counters.m_requests;
    out.m_partial_writes = counters.m_partial_writes;
    out.m_io_refused = counters.m_refused;
    out.m_io_errors = counters.m_errors;
    out.m_lock_timeouts = counters.m_lock_timeouts;
    out.m_lock_acquired = info.m_lock.m_acquired;
    out.m_lock_waits = info.m_lock.m_waits;
    out.m_lock_takeovers = info.m_lock.m_takeovers;
    if (!info.m_last_error.ok()) {
        copy_string(io::status_name(info.m_last_error.m_status), out.m_last_error);
        copy_string(block::status_name(info.m_last_error.m_device), out.m_last_device_error);
        out.m_last_error_sector = info.m_last_error.m_lba;
        out.m_last_error_ms = info.m_last_error_ms;
    }
    return Status::kOk;
}

}  // namespace

size_t block_device_count() {
    return storage::ready() ? storage::device_count() : 0;
}

Status block_device_info(size_t index, BlockDeviceInfo& out) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::DeviceEntry entry;
    if (!storage::device_at(index, entry)) {
        return Status::kNotFound;
    }
    io::DeviceInfo info;
    if (const Status status = lookup_device(entry.m_id, info); status != Status::kOk) {
        return status;
    }
    fill_device(info, out);
    return Status::kOk;
}

Status read_block(lib::StringView name, uint64_t lba, lib::Span<uint8_t> out,
                  uint32_t& sector_size) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::DeviceId id = storage::kNoDevice;
    io::DeviceInfo info;
    if (io::find(name, id) != io::Status::kOk) {
        return Status::kNotFound;
    }
    if (const Status status = lookup_device(id, info); status != Status::kOk) {
        return status;
    }
    sector_size = info.m_geometry.m_sector_size;
    if (lba >= info.m_geometry.m_sector_count || out.size() > sector_size) {
        return Status::kInvalidArgument;
    }
    if (out.empty()) {
        return Status::kOk;
    }
    return status_of(io::read_bytes(id, lba << block::sector_shift(sector_size), out).m_status);
}

Status disk_info_at(size_t index, DiskInfo& out) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::DeviceEntry entry;
    if (!storage::device_at(index, entry)) {
        return Status::kNotFound;
    }
    return fill_disk(entry.m_id, out);
}

Status disk_info(lib::StringView name, DiskInfo& out) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::DeviceId id = storage::kNoDevice;
    if (io::find(name, id) != io::Status::kOk) {
        return Status::kNotFound;
    }
    return fill_disk(id, out);
}

Status queue_info(lib::StringView name, QueueInfo& out) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::DeviceEntry entry;
    if (storage::lookup(name, entry) != storage::Status::kOk) {
        return Status::kNotFound;
    }
    // Opened, so that the device cannot be unregistered while it is asked.
    block::BlockDevice* device = nullptr;
    if (storage::open(entry.m_id, device) != storage::Status::kOk) {
        return Status::kNotFound;
    }
    block::QueueStats s;
    const bool queued = device->queue_stats(s);
    storage::close(entry.m_id);
    if (!queued) {
        return Status::kUnsupported;
    }
    out = QueueInfo{};
    out.m_slots = s.m_slots;
    out.m_chunk_bytes = s.m_chunk_bytes;
    out.m_in_flight = s.m_in_flight;
    out.m_max_in_flight = s.m_max_in_flight;
    out.m_submitted = s.m_submitted;
    out.m_completed = s.m_completed;
    out.m_by_interrupt = s.m_by_interrupt;
    out.m_by_polling = s.m_by_polling;
    out.m_failed = s.m_failed;
    out.m_timeouts = s.m_timeouts;
    out.m_recoveries = s.m_recoveries;
    out.m_bogus = s.m_bogus;
    out.m_offline = s.m_offline;
    return Status::kOk;
}

size_t partition_table_count() {
    return storage::ready() ? storage::scanned_disk_count() : 0;
}

Status partition_table(size_t index, PartitionTableInfo& out) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::DiskScan scan;
    if (!storage::scanned_disk_at(index, scan)) {
        return Status::kNotFound;
    }
    out = PartitionTableInfo{};
    copy_string(scan.m_name.view(), out.m_disk);
    out.m_disk_id = scan.m_disk;
    out.m_sector_size = scan.m_sector_size;
    out.m_sector_count = scan.m_sector_count;
    copy_string(table_text(scan), out.m_table);
    if (!scan.m_read.ok()) {
        copy_string(io::status_name(scan.m_read.m_status), out.m_read_error);
    }
    out.m_disk_signature = scan.m_disk_signature;
    out.m_entries = scan.m_entries;
    out.m_registered = scan.m_registered;
    return Status::kOk;
}

Status partition_entry(size_t index, uint32_t slot, PartitionEntryInfo& out) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::PartitionInfo info;
    if (!storage::partition_entry(index, slot, info)) {
        return Status::kNotFound;
    }
    const mbr::Entry& entry = info.m_entry;
    out = PartitionEntryInfo{};
    out.m_slot = entry.m_slot;
    out.m_used = info.m_state != storage::PartitionState::kEmpty;
    out.m_bootable = entry.bootable();
    out.m_extended = entry.extended();
    out.m_type = entry.m_type;
    copy_string(mbr::type_name(entry.m_type), out.m_type_name);
    out.m_start = entry.m_start;
    out.m_count = entry.m_count;
    out.m_id = info.m_id;
    copy_string(info.m_name.view(), out.m_name);
    lib::FixedString<kMaxStorageText> state;
    switch (info.m_state) {
    case storage::PartitionState::kRejected:
        state.append(mbr::entry_check_name(entry.m_check));
        break;
    case storage::PartitionState::kNotRegistered:
        state.format("not registered: %s", storage::status_name(info.m_status));
        break;
    case storage::PartitionState::kEmpty:
    case storage::PartitionState::kRegistered:
    case storage::PartitionState::kExtended:
        state.append(storage::partition_state_name(info.m_state));
        break;
    }
    copy_string(state.view(), out.m_state);
    return Status::kOk;
}

Status read_sector(lib::StringView name, uint64_t lba, uint32_t offset, lib::Span<uint8_t> out,
                   SectorRead& info) {
    info = SectorRead{};
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    storage::DeviceId id = storage::kNoDevice;
    io::DeviceInfo device;
    if (io::find(name, id) != io::Status::kOk) {
        return Status::kNotFound;
    }
    if (const Status status = lookup_device(id, device); status != Status::kOk) {
        return status;
    }
    const uint32_t size = device.m_geometry.m_sector_size;
    info.m_sector_size = size;
    info.m_sector_count = device.m_geometry.m_sector_count;
    copy_string(device.m_disk_name.view(), info.m_disk);
    if (out.empty() || offset >= size || out.size() > size - offset) {
        copy_string("bytes outside the sector", info.m_error);
        return Status::kInvalidArgument;
    }
    // Below 2^48 the byte offset cannot overflow; the I/O manager checks the rest.
    if (lba >= block::kMaxSectorCount) {
        copy_string("sector number too large", info.m_error);
        return Status::kInvalidArgument;
    }
    info.m_disk_sector = device.m_disk_start + lba;
    const io::Result result =
        io::read_bytes(id, (lba << block::sector_shift(size)) + offset, out);
    if (!result.ok()) {
        copy_string(io::status_name(result.m_status), info.m_error);
        if (result.m_status == io::Status::kDeviceError) {
            copy_string(block::status_name(result.m_device), info.m_device_error);
        }
    }
    return status_of(result.m_status);
}

}  // namespace valk::sys
