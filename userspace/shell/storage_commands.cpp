// The shell's block device commands: lsblk lists the registered block devices,
// readsec shows the start of one sector (ROADMAP 9.2); disks, diskinfo,
// partitions and readsector show disks, their partitions and parts of sectors
// through the storage I/O layer (9.3). Read-only, through the system service
// API (sys/storage.hpp): no command writes to a disk.

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/console.hpp"
#include "sys/storage.hpp"
#include "sys/types.hpp"

namespace valk::shell {

namespace {

// readsec shows at most this much of a sector: 16 rows of 16 bytes.
constexpr size_t kMaxShownBytes = 256;
constexpr size_t kDefaultShownBytes = 128;
constexpr size_t kBytesPerRow = 16;

// A size in the largest unit that keeps it at least 1: "32 MiB", padded to a
// table column or not.
void print_size(uint64_t bytes, bool padded = true) {
    uint64_t value = bytes >> 10;
    lib::StringView unit = "KiB";
    if (bytes >= (uint64_t{1} << 30)) {
        value = bytes >> 30;
        unit = "GiB";
    } else if (bytes >= (uint64_t{1} << 20)) {
        value = bytes >> 20;
        unit = "MiB";
    }
    if (padded) {
        sys::print("%4u %s", value, unit);
    } else {
        sys::print("%u %s", value, unit);
    }
}

char printable(uint8_t byte) {
    return (byte >= 0x20 && byte < 0x7F) ? static_cast<char>(byte) : '.';
}

// A device argument that failed. kNotFound's own name speaks of files, so an
// unknown device is reported as "no such device".
void report_device(lib::StringView command, lib::StringView name, sys::Status status) {
    if (status != sys::Status::kNotFound) {
        report(command, name, status);
        return;
    }
    sys::set_color(sys::Color::kLightRed);
    sys::print("%s: %s: no such device\n", command, name);
    sys::set_color(sys::Color::kLightGray);
}

}  // namespace

void run_lsblk(const Arguments& /*args*/) {
    const size_t count = sys::block_device_count();
    if (count == 0) {
        sys::print("No block devices. Attach a disk to QEMU's primary IDE channel "
                   "(make run-disk).\n");
        return;
    }
    sys::print("NAME     ID  KIND             SECTORS  SECTOR      SIZE  MODE  MODEL\n");
    for (size_t i = 0; i < count; ++i) {
        sys::BlockDeviceInfo info;
        if (const sys::Status status = sys::block_device_info(i, info);
            status != sys::Status::kOk) {
            report("lsblk", "device", status);
            return;
        }
        sys::print("%-7s %3u  %-14s %9u  %6u  ", lib::StringView{info.m_name}, info.m_id,
                   lib::StringView{info.m_kind}, info.m_sector_count, info.m_sector_size);
        print_size(info.m_sector_count * info.m_sector_size);
        sys::print("  %s  %s\n", lib::StringView{info.m_read_only ? "ro" : "rw"},
                   lib::StringView{info.m_model});
    }
}

void run_readsec(const Arguments& args) {
    uint64_t lba = 0;
    uint64_t shown = kDefaultShownBytes;
    if (args.size() < 3 || args.size() > 4 || !parse_unsigned(args[2], lba) ||
        (args.size() == 4 && !parse_unsigned(args[3], shown))) {
        report("readsec", "usage: readsec <device> <sector> [bytes]");
        return;
    }
    if (shown == 0 || shown > kMaxShownBytes) {
        report("readsec", "bytes: 1 to 256");
        return;
    }
    uint8_t bytes[kMaxShownBytes] = {};
    uint32_t sector_size = 0;
    const lib::Span<uint8_t> out{bytes, static_cast<size_t>(shown)};
    if (const sys::Status status = sys::read_block(args[1], lba, out, sector_size);
        status != sys::Status::kOk) {
        report_device("readsec", args[1], status);
        return;
    }
    sys::print("%s sector %u (%u bytes), the first %u:\n", args[1], lba, sector_size, shown);
    for (size_t row = 0; row < out.size(); row += kBytesPerRow) {
        sys::print("%04X  ", row);
        char text[kBytesPerRow + 1] = {};
        for (size_t i = 0; i < kBytesPerRow; ++i) {
            if (row + i < out.size()) {
                sys::print("%02X ", bytes[row + i]);
                text[i] = printable(bytes[row + i]);
            } else {
                sys::print("   ");
                text[i] = ' ';
            }
        }
        sys::print(" %s\n", lib::StringView{text, kBytesPerRow});
    }
}

}  // namespace valk::shell

// ---- ROADMAP 9.3: disks, partitions and the storage I/O layer ---------------------

namespace valk::shell {

namespace {

void print_mode(const sys::BlockDeviceInfo& device) {
    sys::print("%s", lib::StringView{device.m_read_only ? "ro" : "rw"});
}

uint64_t size_bytes(const sys::BlockDeviceInfo& device) {
    return device.m_sector_count * device.m_sector_size;
}

// One `disks` row.
void print_disk_row(const sys::DiskInfo& info) {
    const sys::BlockDeviceInfo& device = info.m_device;
    if (info.m_partition) {
        sys::print(" %-7s", lib::StringView{device.m_name});
    } else {
        sys::print("%-8s", lib::StringView{device.m_name});
    }
    sys::print(" %3u  %-13s %9u  ", device.m_id, lib::StringView{device.m_kind},
               device.m_sector_count);
    print_size(size_bytes(device));
    sys::print("  ");
    print_mode(device);
    if (info.m_partition) {
        sys::print("  #%u 0x%02X %s%s\n", info.m_slot, info.m_type, lib::StringView{device.m_model},
                   lib::StringView{info.m_bootable ? ", boot" : ""});
    } else if (!info.m_scanned) {
        sys::print("  not scanned\n");
    } else if (lib::StringView{info.m_table} == "MBR") {
        sys::print("  MBR, %u partitions\n", info.m_partitions);
    } else {
        sys::print("  %s\n", lib::StringView{info.m_table});
    }
}

}  // namespace

void run_disks(const Arguments& /*args*/) {
    const size_t count = sys::block_device_count();
    if (count == 0) {
        sys::print("No disks. Attach one to QEMU's primary IDE channel (make run-part-disk).\n");
        return;
    }
    sys::print("NAME      ID  TYPE            SECTORS      SIZE  MODE  CONTENTS\n");
    // Each whole disk, then its partitions.
    for (size_t i = 0; i < count; ++i) {
        sys::DiskInfo disk;
        if (const sys::Status status = sys::disk_info_at(i, disk); status != sys::Status::kOk) {
            report("disks", "device", status);
            return;
        }
        if (disk.m_partition) {
            continue;
        }
        print_disk_row(disk);
        for (size_t j = 0; j < count; ++j) {
            sys::DiskInfo partition;
            if (sys::disk_info_at(j, partition) == sys::Status::kOk && partition.m_partition &&
                lib::StringView{partition.m_disk} == lib::StringView{disk.m_device.m_name}) {
                print_disk_row(partition);
            }
        }
    }
}

void run_diskinfo(const Arguments& args) {
    if (args.size() != 2) {
        report("diskinfo", "usage: diskinfo <device>");
        return;
    }
    sys::DiskInfo info;
    if (const sys::Status status = sys::disk_info(args[1], info); status != sys::Status::kOk) {
        report_device("diskinfo", args[1], status);
        return;
    }
    const sys::BlockDeviceInfo& device = info.m_device;
    sys::print("%s: %s, device %u\n", lib::StringView{device.m_name},
               lib::StringView{device.m_kind}, device.m_id);
    sys::print("  model       %s\n", lib::StringView{device.m_model});
    // Each line fits the 80-column terminal.
    sys::print("  geometry    %u sectors of %u bytes (", device.m_sector_count,
               device.m_sector_size);
    print_size(size_bytes(device), false);
    sys::print(")\n");
    sys::print("  mode        %s, write cache flush: %s\n",
               lib::StringView{device.m_read_only ? "read-only" : "read-write"},
               lib::StringView{device.m_flush ? "yes" : "no"});
    sys::print("  transfers   %s, completion by %s\n",
               lib::StringView{device.m_dma ? "DMA" : "the CPU (PIO or memory copy)"},
               lib::StringView{device.m_interrupts ? "interrupt" : "polling"});
    // ROADMAP 11.6: the request queue of a DMA disk.
    if (sys::QueueInfo queue; sys::queue_info(args[1], queue) == sys::Status::kOk) {
        sys::print("  queue       %u slots of %u KiB, %u in flight, at most %u%s\n", queue.m_slots,
                   queue.m_chunk_bytes >> 10, queue.m_in_flight, queue.m_max_in_flight,
                   lib::StringView{queue.m_offline ? "; OFFLINE" : ""});
        sys::print("  requests    %u done: %u by interrupt, %u polled; %u failed, %u timeouts, "
                   "%u resets\n",
                   queue.m_completed, queue.m_by_interrupt, queue.m_by_polling, queue.m_failed,
                   queue.m_timeouts, queue.m_recoveries);
    }
    if (info.m_partition) {
        sys::print("  on disk     %s, sectors %u-%u: MBR entry %u, type 0x%02X%s\n",
                   lib::StringView{info.m_disk}, info.m_disk_start,
                   info.m_disk_start + device.m_sector_count - 1, info.m_slot, info.m_type,
                   lib::StringView{info.m_bootable ? ", bootable" : ""});
    } else if (!info.m_scanned) {
        sys::print("  table       not scanned\n");
    } else if (lib::StringView{info.m_table} == "MBR") {
        sys::print("  table       MBR, disk signature 0x%08X, %u entries, %u partitions\n",
                   info.m_disk_signature, info.m_table_entries, info.m_partitions);
    } else {
        sys::print("  table       %s\n", lib::StringView{info.m_table});
    }
    sys::print("  block layer %u reads, %u writes, %u refused, %u errors\n", device.m_reads,
               device.m_writes, device.m_refused, device.m_errors);
    sys::print("  I/O calls   %u reads (%u bytes), %u writes (%u bytes), %u flushes\n",
               info.m_io_reads, info.m_bytes_read, info.m_io_writes, info.m_bytes_written,
               info.m_io_flushes);
    sys::print("  I/O detail  %u requests, %u partial-sector writes, %u refused, %u failed\n",
               info.m_requests, info.m_partial_writes, info.m_io_refused, info.m_io_errors);
    sys::print("  disk lock   %s: %u taken, %u waits, %u takeovers (%u timeouts for %s)\n",
               lib::StringView{info.m_disk}, info.m_lock_acquired, info.m_lock_waits,
               info.m_lock_takeovers, info.m_lock_timeouts, lib::StringView{device.m_name});
    if (info.m_last_error[0] == '\0') {
        sys::print("  last error  none\n");
    } else if (lib::StringView{info.m_last_device_error} == "ok") {
        // Refused or timed out before a request reached the device: no
        // failing sector (io::Result::m_lba is set for device errors only).
        sys::print("  last error  %s (not sent to the device), at %u ms\n",
                   lib::StringView{info.m_last_error}, info.m_last_error_ms);
    } else {
        sys::print("  last error  %s (device: %s), sector %u, at %u ms\n",
                   lib::StringView{info.m_last_error}, lib::StringView{info.m_last_device_error},
                   info.m_last_error_sector, info.m_last_error_ms);
    }
}

void run_partitions(const Arguments& /*args*/) {
    const size_t count = sys::partition_table_count();
    if (count == 0) {
        sys::print("No disk has been scanned for partitions.\n");
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        sys::PartitionTableInfo table;
        if (const sys::Status status = sys::partition_table(i, table);
            status != sys::Status::kOk) {
            report("partitions", "disk", status);
            return;
        }
        if (table.m_read_error[0] != '\0') {
            sys::print("%s: %s: %s\n", lib::StringView{table.m_disk},
                       lib::StringView{table.m_table}, lib::StringView{table.m_read_error});
            continue;
        }
        if (lib::StringView{table.m_table} != "MBR") {
            sys::print("%s: %s\n", lib::StringView{table.m_disk}, lib::StringView{table.m_table});
            continue;
        }
        sys::print("%s: MBR, disk signature 0x%08X, %u sectors of %u bytes\n",
                   lib::StringView{table.m_disk}, table.m_disk_signature, table.m_sector_count,
                   table.m_sector_size);
        sys::print("  # B TYPE                   START  SECTORS      SIZE  DEVICE\n");
        for (uint32_t slot = 1; slot <= 4; ++slot) {
            sys::PartitionEntryInfo entry;
            if (sys::partition_entry(i, slot, entry) != sys::Status::kOk || !entry.m_used) {
                continue;
            }
            sys::print("  %u %s 0x%02X %-15s %8u %8u  ", entry.m_slot,
                       lib::StringView{entry.m_bootable ? "*" : " "}, entry.m_type,
                       lib::StringView{entry.m_type_name}, entry.m_start, entry.m_count);
            print_size(entry.m_count * table.m_sector_size);
            if (entry.m_id != 0) {
                sys::print("  %s\n", lib::StringView{entry.m_name});
            } else {
                sys::print("  %s\n", lib::StringView{entry.m_state});
            }
        }
    }
}

void run_readsector(const Arguments& args) {
    uint64_t lba = 0;
    uint64_t shown = kDefaultShownBytes;
    uint64_t offset = 0;
    if (args.size() < 3 || args.size() > 5 || !parse_unsigned(args[2], lba) ||
        (args.size() >= 4 && !parse_unsigned(args[3], shown)) ||
        (args.size() == 5 && !parse_unsigned(args[4], offset))) {
        report("readsector", "usage: readsector <device> <sector> [bytes] [offset]");
        return;
    }
    if (shown == 0 || shown > kMaxShownBytes) {
        report("readsector", "bytes: 1 to 256");
        return;
    }
    if (offset > 0xFFFF) {
        report("readsector", "offset: past the sector");
        return;
    }
    uint8_t bytes[kMaxShownBytes] = {};
    const lib::Span<uint8_t> out{bytes, static_cast<size_t>(shown)};
    sys::SectorRead read;
    const sys::Status status =
        sys::read_sector(args[1], lba, static_cast<uint32_t>(offset), out, read);
    if (status == sys::Status::kNotFound || status == sys::Status::kNotReady) {
        report_device("readsector", args[1], status);
        return;
    }
    if (status != sys::Status::kOk) {
        sys::print("readsector: %s sector %u: %s", args[1], lba, lib::StringView{read.m_error});
        if (read.m_device_error[0] != '\0') {
            sys::print(" (device: %s)", lib::StringView{read.m_device_error});
        }
        sys::print("; %s has %u sectors of %u bytes\n", args[1], read.m_sector_count,
                   read.m_sector_size);
        return;
    }
    sys::print("%s sector %u", args[1], lba);
    if (lib::StringView{read.m_disk} != args[1]) {
        sys::print(" (%s sector %u)", lib::StringView{read.m_disk}, read.m_disk_sector);
    }
    sys::print(", bytes %u-%u of %u:\n", offset, offset + shown - 1, read.m_sector_size);
    for (size_t row = 0; row < out.size(); row += kBytesPerRow) {
        sys::print("%04X  ", offset + row);
        char text[kBytesPerRow + 1] = {};
        for (size_t i = 0; i < kBytesPerRow; ++i) {
            if (row + i < out.size()) {
                sys::print("%02X ", bytes[row + i]);
                text[i] = printable(bytes[row + i]);
            } else {
                sys::print("   ");
                text[i] = ' ';
            }
        }
        sys::print(" %s\n", lib::StringView{text, kBytesPerRow});
    }
}

}  // namespace valk::shell
