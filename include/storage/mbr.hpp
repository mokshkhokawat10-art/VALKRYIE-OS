#pragma once

// MBR partition tables (ROADMAP 9.3, ARCHITECTURE.md §7): the classic PC
// layout in a disk's first sector, parsed without any I/O so that the rules
// are checked at compile time (kernel/storage/mbr_checks.cpp). The partition
// registry (storage/partitions.hpp) reads the sector and registers what the
// parser accepts.
//
// Sector 0: boot code (bytes 0-439), a 32-bit disk signature (440), two
// reserved bytes, four 16-byte entries (446-509) and the boot signature
// 0x55 0xAA (510-511). An entry: a status byte (0x80 bootable, 0x00 not), the
// CHS address of the first sector (ignored), the type, the CHS address of the
// last sector (ignored), then the first sector and the sector count as 32-bit
// little-endian LBA values, in the device's own sectors.
//
// - No boot signature: no partition table (kNone).
// - A status byte other than 0x00 and 0x80: the sector is something else
//   with the same signature, such as a FAT volume boot record (kNotPartitioned).
// - An entry of type 0xEE: a protective MBR in front of a GPT, which is not
//   parsed (kGptProtective; GPT is not supported).
// - Otherwise an MBR table. A non-empty entry is accepted when it has at
//   least one sector, starts after sector 0, ends inside the device, and
//   overlaps no earlier accepted entry. Extended partitions (0x05, 0x0F,
//   0x85) are recognized and accepted as containers; the logical partitions
//   in them (the EBR chain) are not read.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::storage::mbr {

inline constexpr size_t kSectorBytes = 512;  // the part of sector 0 the table occupies
inline constexpr size_t kBootCodeBytes = 440;
inline constexpr size_t kDiskSignatureOffset = 440;
inline constexpr size_t kTableOffset = 446;
inline constexpr size_t kEntryBytes = 16;
inline constexpr size_t kEntries = 4;
inline constexpr size_t kBootSignatureOffset = 510;
inline constexpr uint8_t kBootSignature0 = 0x55;
inline constexpr uint8_t kBootSignature1 = 0xAA;

inline constexpr uint8_t kStatusInactive = 0x00;
inline constexpr uint8_t kStatusBootable = 0x80;

inline constexpr uint8_t kTypeEmpty = 0x00;
inline constexpr uint8_t kTypeExtendedChs = 0x05;
inline constexpr uint8_t kTypeFat32Lba = 0x0C;
inline constexpr uint8_t kTypeExtendedLba = 0x0F;
inline constexpr uint8_t kTypeLinux = 0x83;
inline constexpr uint8_t kTypeLinuxExtended = 0x85;
inline constexpr uint8_t kTypeGptProtective = 0xEE;

// Offsets within an entry.
inline constexpr size_t kEntryStatus = 0;
inline constexpr size_t kEntryType = 4;
inline constexpr size_t kEntryStart = 8;
inline constexpr size_t kEntryCount = 12;

[[nodiscard]] constexpr bool is_extended(uint8_t type) {
    return type == kTypeExtendedChs || type == kTypeExtendedLba || type == kTypeLinuxExtended;
}

// A short name for a partition type byte; "unknown" for the rest.
[[nodiscard]] constexpr lib::StringView type_name(uint8_t type) {
    switch (type) {
    case 0x00:
        return "empty";
    case 0x01:
        return "FAT12";
    case 0x04:
        return "FAT16 (<32 MiB)";
    case 0x05:
        return "extended (CHS)";
    case 0x06:
        return "FAT16";
    case 0x07:
        return "NTFS/exFAT";
    case 0x0B:
        return "FAT32 (CHS)";
    case 0x0C:
        return "FAT32 (LBA)";
    case 0x0E:
        return "FAT16 (LBA)";
    case 0x0F:
        return "extended (LBA)";
    case 0x82:
        return "Linux swap";
    case 0x83:
        return "Linux";
    case 0x85:
        return "Linux extended";
    case 0x8E:
        return "Linux LVM";
    case 0xA5:
        return "FreeBSD";
    case 0xEE:
        return "GPT protective";
    case 0xEF:
        return "EFI system";
    case 0xFD:
        return "Linux RAID";
    default:
        return "unknown";
    }
}

enum class TableKind : uint8_t {
    kNone,            // no boot signature: no partition table
    kMbr,             // an MBR partition table (it may have no entries)
    kNotPartitioned,  // the signature, but status bytes that no table has
    kGptProtective,   // a protective MBR: a GPT disk, not parsed
};

[[nodiscard]] constexpr lib::StringView table_kind_name(TableKind kind) {
    switch (kind) {
    case TableKind::kNone:
        return "no partition table";
    case TableKind::kMbr:
        return "MBR";
    case TableKind::kNotPartitioned:
        return "boot record, not a partition table";
    case TableKind::kGptProtective:
        return "GPT (protective MBR; not supported)";
    }
    return "unknown";
}

enum class EntryCheck : uint8_t {
    kAccepted,
    kEmpty,        // type 0: an unused entry
    kZeroSectors,  // a sector count of 0
    kCoversMbr,    // starts at sector 0, the table's own sector
    kPastEnd,      // does not end inside the device
    kOverlaps,     // overlaps an earlier accepted entry
    kGpt,          // an entry of a protective MBR
};

[[nodiscard]] constexpr lib::StringView entry_check_name(EntryCheck check) {
    switch (check) {
    case EntryCheck::kAccepted:
        return "accepted";
    case EntryCheck::kEmpty:
        return "empty";
    case EntryCheck::kZeroSectors:
        return "rejected: no sectors";
    case EntryCheck::kCoversMbr:
        return "rejected: starts at sector 0 (the MBR)";
    case EntryCheck::kPastEnd:
        return "rejected: ends past the device";
    case EntryCheck::kOverlaps:
        return "rejected: overlaps an earlier partition";
    case EntryCheck::kGpt:
        return "GPT protective entry";
    }
    return "unknown";
}

struct Entry {
    uint8_t m_slot = 0;  // 1-4: the entry's place in the table, as in ata0p1
    uint8_t m_status = kStatusInactive;
    uint8_t m_type = kTypeEmpty;
    uint32_t m_start = 0;  // first sector, in the device's sectors
    uint32_t m_count = 0;  // sectors
    EntryCheck m_check = EntryCheck::kEmpty;

    [[nodiscard]] constexpr bool bootable() const { return m_status == kStatusBootable; }
    [[nodiscard]] constexpr bool extended() const { return is_extended(m_type); }
    // One past the last sector.
    [[nodiscard]] constexpr uint64_t end() const { return uint64_t{m_start} + m_count; }
};

struct Table {
    TableKind m_kind = TableKind::kNone;
    uint32_t m_disk_signature = 0;
    Entry m_entries[kEntries];
    uint32_t m_used = 0;      // non-empty entries
    uint32_t m_accepted = 0;  // of them, accepted (partitions and extended containers)
};

[[nodiscard]] constexpr uint32_t read_le32(lib::Span<const uint8_t> bytes, size_t offset) {
    return uint32_t{bytes[offset]} | (uint32_t{bytes[offset + 1]} << 8) |
           (uint32_t{bytes[offset + 2]} << 16) | (uint32_t{bytes[offset + 3]} << 24);
}

// Parses `sector`, at least the first kSectorBytes bytes of a device's
// sector 0 (shorter: kNone), for a device of `device_sectors` sectors.
[[nodiscard]] constexpr Table parse(lib::Span<const uint8_t> sector, uint64_t device_sectors) {
    Table table;
    for (size_t i = 0; i < kEntries; ++i) {
        table.m_entries[i].m_slot = static_cast<uint8_t>(i + 1);
    }
    if (sector.size() < kSectorBytes || sector[kBootSignatureOffset] != kBootSignature0 ||
        sector[kBootSignatureOffset + 1] != kBootSignature1) {
        return table;
    }
    // Status bytes first: a boot record with the signature is not a table.
    for (size_t i = 0; i < kEntries; ++i) {
        const uint8_t status = sector[kTableOffset + i * kEntryBytes + kEntryStatus];
        if (status != kStatusInactive && status != kStatusBootable) {
            table.m_kind = TableKind::kNotPartitioned;
            return table;
        }
    }
    table.m_kind = TableKind::kMbr;
    table.m_disk_signature = read_le32(sector, kDiskSignatureOffset);
    for (size_t i = 0; i < kEntries; ++i) {
        const size_t base = kTableOffset + i * kEntryBytes;
        Entry& entry = table.m_entries[i];
        entry.m_status = sector[base + kEntryStatus];
        entry.m_type = sector[base + kEntryType];
        entry.m_start = read_le32(sector, base + kEntryStart);
        entry.m_count = read_le32(sector, base + kEntryCount);
        if (entry.m_type != kTypeEmpty) {
            ++table.m_used;
            if (entry.m_type == kTypeGptProtective) {
                table.m_kind = TableKind::kGptProtective;
            }
        }
    }
    for (size_t i = 0; i < kEntries; ++i) {
        Entry& entry = table.m_entries[i];
        if (entry.m_type == kTypeEmpty) {
            entry.m_check = EntryCheck::kEmpty;
        } else if (table.m_kind == TableKind::kGptProtective) {
            entry.m_check = EntryCheck::kGpt;
        } else if (entry.m_count == 0) {
            entry.m_check = EntryCheck::kZeroSectors;
        } else if (entry.m_start == 0) {
            entry.m_check = EntryCheck::kCoversMbr;
        } else if (entry.m_start >= device_sectors ||
                   entry.m_count > device_sectors - entry.m_start) {
            entry.m_check = EntryCheck::kPastEnd;
        } else {
            entry.m_check = EntryCheck::kAccepted;
            for (size_t j = 0; j < i; ++j) {
                const Entry& other = table.m_entries[j];
                if (other.m_check == EntryCheck::kAccepted && entry.m_start < other.end() &&
                    other.m_start < entry.end()) {
                    entry.m_check = EntryCheck::kOverlaps;
                    break;
                }
            }
            if (entry.m_check == EntryCheck::kAccepted) {
                ++table.m_accepted;
            }
        }
    }
    return table;
}

// ---- Writing tables (the compile-time checks and the demonstration) ---------------

constexpr void write_le32(lib::Span<uint8_t> bytes, size_t offset, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) {
        bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

// Writes entry `slot` (1-4) into `sector` (at least kSectorBytes bytes). The
// CHS fields get the "use the LBA values" pattern FE FF FF.
constexpr void write_entry(lib::Span<uint8_t> sector, size_t slot, uint8_t status, uint8_t type,
                           uint32_t start, uint32_t count) {
    const size_t base = kTableOffset + (slot - 1) * kEntryBytes;
    sector[base + kEntryStatus] = status;
    sector[base + 1] = 0xFE;
    sector[base + 2] = 0xFF;
    sector[base + 3] = 0xFF;
    sector[base + kEntryType] = type;
    sector[base + 5] = 0xFE;
    sector[base + 6] = 0xFF;
    sector[base + 7] = 0xFF;
    write_le32(sector, base + kEntryStart, start);
    write_le32(sector, base + kEntryCount, count);
}

// The disk signature and the boot signature.
constexpr void write_signatures(lib::Span<uint8_t> sector, uint32_t disk_signature) {
    write_le32(sector, kDiskSignatureOffset, disk_signature);
    sector[kBootSignatureOffset] = kBootSignature0;
    sector[kBootSignatureOffset + 1] = kBootSignature1;
}

}  // namespace valk::storage::mbr
