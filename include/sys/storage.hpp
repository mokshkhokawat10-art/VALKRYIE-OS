#pragma once

// Block device services (ROADMAP 9.2, ARCHITECTURE.md §9): what the shell may
// see of the block device registry (§7): the list of devices and reads of
// single sectors; since ROADMAP 9.3 also disks, their partitions and partial
// sector reads through the storage I/O manager. Nothing writes to a device
// through this API.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/types.hpp"

namespace valk::sys {

inline constexpr size_t kMaxBlockDeviceName = 15;
inline constexpr size_t kMaxBlockKind = 23;
inline constexpr size_t kMaxBlockModel = 40;

struct BlockDeviceInfo {
    uint32_t m_id = 0;
    char m_name[kMaxBlockDeviceName + 1] = {};  // "ata0", "ram0"
    char m_kind[kMaxBlockKind + 1] = {};        // "ATA/IDE (PIO)", "RAM disk"
    char m_model[kMaxBlockModel + 1] = {};
    uint32_t m_sector_size = 0;
    uint64_t m_sector_count = 0;
    bool m_read_only = false;
    bool m_flush = false;       // a write cache that a flush empties
    bool m_dma = false;         // transfers by DMA (ROADMAP 11: VirtIO, AHCI)
    bool m_interrupts = false;  // completions by interrupt, not polling
    uint64_t m_reads = 0;  // requests served since the device came up
    uint64_t m_writes = 0;
    uint64_t m_refused = 0;
    uint64_t m_errors = 0;
};

// The registered block devices, and device `index` of them in id order.
// kNotFound past the last; kNotReady before the registry exists.
[[nodiscard]] size_t block_device_count();
[[nodiscard]] Status block_device_info(size_t index, BlockDeviceInfo& out);

// Copies the first out.size() bytes of sector `lba` of the device named
// `name` into `out`, and its sector size into `sector_size`. kNotFound (no
// such device), kInvalidArgument (`lba` past the end, or `out` longer than a
// sector), kIoError (the device failed, or stayed busy), kNotReady. Through
// the storage I/O manager since ROADMAP 9.3.
[[nodiscard]] Status read_block(lib::StringView name, uint64_t lba, lib::Span<uint8_t> out,
                                uint32_t& sector_size);

// ---- Disks and partitions (ROADMAP 9.3) ---------------------------------------------
//
// The storage I/O manager's view (storage/io.hpp) and the partition registry's
// (storage/partitions.hpp): whole disks, the partitions found on them, and
// reads of part of a sector. Reads only, like the rest of this API.

inline constexpr size_t kMaxStorageText = 39;

struct DiskInfo {
    BlockDeviceInfo m_device;
    // The physical device under it: itself, or a partition's disk, and where
    // the partition starts on that disk.
    char m_disk[kMaxBlockDeviceName + 1] = {};
    uint64_t m_disk_start = 0;
    // A partition: its MBR entry (the type's name is m_device.m_model).
    bool m_partition = false;
    bool m_bootable = false;
    uint8_t m_slot = 0;
    uint8_t m_type = 0;
    // A whole disk: its partition table, once scanned.
    bool m_scanned = false;
    char m_table[kMaxStorageText + 1] = {};  // "MBR", "no partition table", ...
    uint32_t m_disk_signature = 0;
    uint32_t m_table_entries = 0;  // non-empty entries
    uint32_t m_partitions = 0;     // of them, registered as devices
    // The storage I/O manager's counters for this device.
    uint64_t m_io_reads = 0;
    uint64_t m_io_writes = 0;
    uint64_t m_io_flushes = 0;
    uint64_t m_bytes_read = 0;
    uint64_t m_bytes_written = 0;
    uint64_t m_requests = 0;        // block requests issued for it
    uint64_t m_partial_writes = 0;  // partial sectors written by read-modify-write
    uint64_t m_io_refused = 0;
    uint64_t m_io_errors = 0;
    uint64_t m_lock_timeouts = 0;
    // Its disk's lock.
    uint64_t m_lock_acquired = 0;
    uint64_t m_lock_waits = 0;
    uint64_t m_lock_takeovers = 0;
    // The last call that failed: m_last_error empty if none did.
    char m_last_error[kMaxStorageText + 1] = {};
    char m_last_device_error[kMaxStorageText + 1] = {};
    uint64_t m_last_error_sector = 0;
    uint64_t m_last_error_ms = 0;
};
static_assert(sizeof(DiskInfo) <= 512, "a shell keeps one on its stack");

// Device `index` in id order, or the device named `name`: kNotFound, kNotReady.
[[nodiscard]] Status disk_info_at(size_t index, DiskInfo& out);
[[nodiscard]] Status disk_info(lib::StringView name, DiskInfo& out);

// The request queue of a DMA disk (ROADMAP 11.6: the VirtIO block and AHCI
// drivers; a partition shows its disk's): slots, requests in flight, how
// completions were found, failures and resets.
struct QueueInfo {
    uint32_t m_slots = 0;
    uint32_t m_chunk_bytes = 0;  // each slot's bounce buffer
    uint32_t m_in_flight = 0;
    uint32_t m_max_in_flight = 0;
    uint64_t m_submitted = 0;
    uint64_t m_completed = 0;
    uint64_t m_by_interrupt = 0;
    uint64_t m_by_polling = 0;
    uint64_t m_failed = 0;
    uint64_t m_timeouts = 0;
    uint64_t m_recoveries = 0;
    uint64_t m_bogus = 0;
    bool m_offline = false;
};

// kNotFound (no such device), kUnsupported (it has no request queue: a RAM or
// ATA PIO disk), kNotReady.
[[nodiscard]] Status queue_info(lib::StringView name, QueueInfo& out);

// A scanned disk's partition table.
struct PartitionTableInfo {
    char m_disk[kMaxBlockDeviceName + 1] = {};
    uint32_t m_disk_id = 0;
    uint32_t m_sector_size = 0;
    uint64_t m_sector_count = 0;
    char m_table[kMaxStorageText + 1] = {};       // "MBR", "no partition table", ...
    char m_read_error[kMaxStorageText + 1] = {};  // reading sector 0 failed: why
    uint32_t m_disk_signature = 0;
    uint32_t m_entries = 0;
    uint32_t m_registered = 0;
};

// One entry of it.
struct PartitionEntryInfo {
    uint32_t m_slot = 0;  // 1-4
    bool m_used = false;  // a non-empty entry
    bool m_bootable = false;
    bool m_extended = false;
    uint8_t m_type = 0;
    char m_type_name[24] = {};
    uint64_t m_start = 0;  // in the disk's sectors
    uint64_t m_count = 0;
    uint32_t m_id = 0;  // the registered partition device, or 0
    char m_name[kMaxBlockDeviceName + 1] = {};
    char m_state[kMaxStorageText + 1] = {};  // "registered", "rejected: ...", ...
};

// The scanned disks, in id order, and entry `slot` (1-4) of disk `index`'s
// table. kNotFound past the last.
[[nodiscard]] size_t partition_table_count();
[[nodiscard]] Status partition_table(size_t index, PartitionTableInfo& out);
[[nodiscard]] Status partition_entry(size_t index, uint32_t slot, PartitionEntryInfo& out);

// What read_sector() did.
struct SectorRead {
    uint32_t m_sector_size = 0;
    uint64_t m_sector_count = 0;  // of the device read
    char m_disk[kMaxBlockDeviceName + 1] = {};
    uint64_t m_disk_sector = 0;  // the sector read, on the physical disk
    char m_error[kMaxStorageText + 1] = {};         // the I/O manager's refusal or failure
    char m_device_error[kMaxStorageText + 1] = {};  // the device's status, after a failure
};

// Reads out.size() bytes from byte `offset` of sector `lba` of the device
// named `name` (a partition's sectors count from its start) through the
// storage I/O manager. kNotFound (no such device), kInvalidArgument
// (`offset` + out.size() past the sector, an empty `out`, or `lba` past the
// end: out.m_error says which), kIoError (the device failed), kNotReady.
[[nodiscard]] Status read_sector(lib::StringView name, uint64_t lba, uint32_t offset,
                                 lib::Span<uint8_t> out, SectorRead& info);

}  // namespace valk::sys
