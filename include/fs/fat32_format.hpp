#pragma once

// The FAT32 on-disk format (ROADMAP 9.4, ARCHITECTURE.md §8), after
// Microsoft's "FAT: General Overview of On-Disk Format" (version 1.03): the
// boot sector and its BIOS Parameter Block, the FSInfo sector, FAT entries,
// directory entries, long file names (LFN) and short 8.3 names. Pure logic,
// constexpr, no I/O: the file system (fs/fat32.hpp) reads the sectors, this
// header says what they mean, and filesystem/fat32/format_checks.cpp checks
// the rules at compile time.
//
// Little-endian fields are read and written byte by byte: no casts of disk
// bytes to structures.

#include <stddef.h>
#include <stdint.h>

#include "drivers/rtc.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::fs::fat32 {

// ---- Little-endian fields -------------------------------------------------------------

[[nodiscard]] constexpr uint16_t load16(lib::Span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint16_t>(bytes[offset] | (bytes[offset + 1] << 8));
}

[[nodiscard]] constexpr uint32_t load32(lib::Span<const uint8_t> bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) | (static_cast<uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<uint32_t>(bytes[offset + 3]) << 24);
}

constexpr void store16(lib::Span<uint8_t> bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8);
}

constexpr void store32(lib::Span<uint8_t> bytes, size_t offset, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) {
        bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

// ---- FAT entries ----------------------------------------------------------------------

// A FAT32 entry is 28 bits; the top 4 are reserved and kept on writes.
inline constexpr uint32_t kEntryMask = 0x0FFF'FFFF;
inline constexpr uint32_t kFreeCluster = 0;
inline constexpr uint32_t kFirstDataCluster = 2;
inline constexpr uint32_t kBadCluster = 0x0FFF'FFF7;
inline constexpr uint32_t kEndOfChainMin = 0x0FFF'FFF8;
inline constexpr uint32_t kEndOfChain = 0x0FFF'FFFF;  // what this driver writes
// Values 0x0FFFFFF0-0x0FFFFFF6 are reserved: never a cluster number.
inline constexpr uint32_t kReservedMin = 0x0FFF'FFF0;
// FAT32 has at least this many clusters; fewer make the volume FAT12 or
// FAT16, whatever its BPB says (the cluster count alone decides the type).
inline constexpr uint32_t kMinClusters = 65525;
// Cluster numbers run from 2 to at most 0x0FFFFFEF, below the reserved values.
inline constexpr uint32_t kMaxClusters = kReservedMin - kFirstDataCluster;

// What a FAT entry's value means in a cluster chain of a volume with
// `cluster_count` data clusters (numbered 2 to cluster_count + 1).
enum class Link : uint8_t {
    kNext,        // another cluster of the chain
    kEnd,         // end of chain (0x0FFFFFF8-0x0FFFFFFF)
    kFree,        // 0: a free cluster cannot be in a chain
    kBad,         // 0x0FFFFFF7: a bad cluster cannot be in a chain
    kReserved,    // 1, or 0x0FFFFFF0-0x0FFFFFF6
    kOutOfRange,  // a cluster number past the volume's last cluster
};

[[nodiscard]] constexpr bool is_data_cluster(uint32_t cluster, uint32_t cluster_count) {
    return cluster >= kFirstDataCluster && cluster - kFirstDataCluster < cluster_count;
}

[[nodiscard]] constexpr Link classify(uint32_t value, uint32_t cluster_count) {
    value &= kEntryMask;
    if (value >= kEndOfChainMin) {
        return Link::kEnd;
    }
    if (value == kBadCluster) {
        return Link::kBad;
    }
    if (value == kFreeCluster) {
        return Link::kFree;
    }
    if (value == 1 || value >= kReservedMin) {
        return Link::kReserved;
    }
    return is_data_cluster(value, cluster_count) ? Link::kNext : Link::kOutOfRange;
}

[[nodiscard]] constexpr lib::StringView link_name(Link link) {
    switch (link) {
    case Link::kNext:
        return "next cluster";
    case Link::kEnd:
        return "end of chain";
    case Link::kFree:
        return "free cluster inside a chain";
    case Link::kBad:
        return "bad cluster inside a chain";
    case Link::kReserved:
        return "reserved value inside a chain";
    case Link::kOutOfRange:
        return "cluster number past the volume";
    }
    return "unknown";
}

// ---- Boot sector and BIOS Parameter Block -------------------------------------------

inline constexpr size_t kBootSectorBytes = 512;  // what the parser reads of sector 0
// Byte offsets in the boot sector.
inline constexpr size_t kOffJump = 0;
inline constexpr size_t kOffBytesPerSector = 11;
inline constexpr size_t kOffSectorsPerCluster = 13;
inline constexpr size_t kOffReservedSectors = 14;
inline constexpr size_t kOffFatCount = 16;
inline constexpr size_t kOffRootEntryCount = 17;
inline constexpr size_t kOffTotalSectors16 = 19;
inline constexpr size_t kOffMedia = 21;
inline constexpr size_t kOffFatSize16 = 22;
inline constexpr size_t kOffHiddenSectors = 28;
inline constexpr size_t kOffTotalSectors32 = 32;
inline constexpr size_t kOffFatSize32 = 36;
inline constexpr size_t kOffExtFlags = 40;
inline constexpr size_t kOffVersion = 42;
inline constexpr size_t kOffRootCluster = 44;
inline constexpr size_t kOffFsInfoSector = 48;
inline constexpr size_t kOffBackupBootSector = 50;
inline constexpr size_t kOffBootSignature = 66;  // 0x29: the next three fields are valid
inline constexpr size_t kOffVolumeId = 67;
inline constexpr size_t kOffVolumeLabel = 71;
inline constexpr size_t kOffSignature = 510;     // 0x55 0xAA

inline constexpr uint8_t kExtendedBootSignature = 0x29;
inline constexpr size_t kLabelBytes = 11;
// ExtFlags: bit 7 set = only the FAT in bits 0-3 is active (no mirroring).
inline constexpr uint16_t kExtFlagsNoMirroring = 0x0080;
inline constexpr uint16_t kExtFlagsActiveFatMask = 0x000F;

enum class BootCheck : uint8_t {
    kOk,
    kTooShort,             // fewer than 512 bytes
    kNoSignature,          // no 0x55 0xAA at 510
    kNoJump,               // no x86 jump at byte 0: not a boot sector
    kBadSectorSize,        // not 512, 1024, 2048 or 4096
    kBadClusterSize,       // sectors per cluster not a power of two up to 128,
                           // or a cluster above 64 KiB
    kNoReservedSectors,
    kNoFats,
    kNotFat32Layout,       // a FAT12/16 BPB: root entries, 16-bit FAT size, no 32-bit FAT size
    kBadTotalSectors,      // none, or not enough for the FATs and one cluster
    kTooFewClusters,       // FAT12 or FAT16 by its cluster count
    kTooManyClusters,
    kFatTooSmall,          // the FAT has no entry for every cluster
    kBadRootCluster,
    kBadFsInfoSector,      // 0, or outside the reserved area
    kBadVersion,           // a FAT32 version other than 0.0
    kBadActiveFat,         // mirroring off, and the active FAT does not exist
    // Against the device (fat32::probe(), not the parser):
    kSectorSizeMismatch,   // the BPB's bytes per sector are not the device's
    kLargerThanDevice,     // the volume's sectors run past the device's end
};

[[nodiscard]] constexpr lib::StringView boot_check_name(BootCheck check) {
    switch (check) {
    case BootCheck::kOk:
        return "ok";
    case BootCheck::kTooShort:
        return "sector too short";
    case BootCheck::kNoSignature:
        return "no boot signature";
    case BootCheck::kNoJump:
        return "no jump instruction (not a boot sector)";
    case BootCheck::kBadSectorSize:
        return "unsupported bytes per sector";
    case BootCheck::kBadClusterSize:
        return "invalid sectors per cluster";
    case BootCheck::kNoReservedSectors:
        return "no reserved sectors";
    case BootCheck::kNoFats:
        return "no FAT";
    case BootCheck::kNotFat32Layout:
        return "FAT12/16 BPB, not FAT32";
    case BootCheck::kBadTotalSectors:
        return "invalid total sector count";
    case BootCheck::kTooFewClusters:
        return "too few clusters for FAT32 (FAT12/16)";
    case BootCheck::kTooManyClusters:
        return "too many clusters";
    case BootCheck::kFatTooSmall:
        return "FAT smaller than the cluster count";
    case BootCheck::kBadRootCluster:
        return "invalid root cluster";
    case BootCheck::kBadFsInfoSector:
        return "invalid FSInfo sector";
    case BootCheck::kBadVersion:
        return "unsupported FAT32 version";
    case BootCheck::kBadActiveFat:
        return "invalid active FAT";
    case BootCheck::kSectorSizeMismatch:
        return "sector size differs from the device's";
    case BootCheck::kLargerThanDevice:
        return "volume larger than its device";
    }
    return "unknown";
}

// The BPB's fields and what follows from them.
struct BootSector {
    uint32_t m_bytes_per_sector = 0;
    uint32_t m_sectors_per_cluster = 0;
    uint32_t m_reserved_sectors = 0;
    uint32_t m_fat_count = 0;
    uint32_t m_fat_sectors = 0;      // per FAT
    uint32_t m_total_sectors = 0;
    uint32_t m_hidden_sectors = 0;   // where the volume starts on its disk, per the BPB
    uint8_t m_media = 0;
    uint16_t m_ext_flags = 0;
    uint16_t m_version = 0;
    uint32_t m_root_cluster = 0;
    uint32_t m_fsinfo_sector = 0;
    uint32_t m_backup_boot_sector = 0;
    bool m_has_volume_id = false;    // extended boot signature 0x29
    uint32_t m_volume_id = 0;
    char m_label[kLabelBytes] = {};  // space-padded
    // Derived.
    uint32_t m_first_fat_sector = 0;    // = m_reserved_sectors
    uint32_t m_first_data_sector = 0;   // after the reserved area and the FATs
    uint32_t m_data_sectors = 0;
    uint32_t m_cluster_count = 0;       // data clusters, numbered 2 to m_cluster_count + 1
    uint32_t m_sector_shift = 0;        // log2(bytes per sector)
    uint32_t m_cluster_sector_shift = 0;  // log2(sectors per cluster)
    uint32_t m_cluster_shift = 0;       // log2(bytes per cluster)
    bool m_mirrored = true;             // every FAT is written; the first is read
    uint32_t m_active_fat = 0;          // without mirroring: the one FAT used

    [[nodiscard]] constexpr uint32_t cluster_bytes() const { return 1u << m_cluster_shift; }
    // The label without its padding.
    [[nodiscard]] constexpr lib::StringView label() const {
        size_t length = kLabelBytes;
        while (length > 0 && m_label[length - 1] == ' ') {
            --length;
        }
        return lib::StringView{m_label, length};
    }
};

[[nodiscard]] constexpr bool is_power_of_two(uint32_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

[[nodiscard]] constexpr uint32_t log2_of(uint32_t power_of_two) {
    uint32_t shift = 0;
    while ((1u << shift) < power_of_two) {
        ++shift;
    }
    return shift;
}

// Parses and checks a boot sector. Only the first 512 bytes are read; a
// larger sector's remainder is ignored. On kOk `out` holds every field.
[[nodiscard]] constexpr BootCheck parse_boot_sector(lib::Span<const uint8_t> sector,
                                                     BootSector& out) {
    if (sector.size() < kBootSectorBytes) {
        return BootCheck::kTooShort;
    }
    if (sector[kOffSignature] != 0x55 || sector[kOffSignature + 1] != 0xAA) {
        return BootCheck::kNoSignature;
    }
    // A short jump (EB xx 90) or a near jump (E9 xx xx).
    if (!((sector[kOffJump] == 0xEB && sector[kOffJump + 2] == 0x90) || sector[kOffJump] == 0xE9)) {
        return BootCheck::kNoJump;
    }
    BootSector boot;
    boot.m_bytes_per_sector = load16(sector, kOffBytesPerSector);
    if (boot.m_bytes_per_sector < 512 || boot.m_bytes_per_sector > 4096 ||
        !is_power_of_two(boot.m_bytes_per_sector)) {
        return BootCheck::kBadSectorSize;
    }
    boot.m_sectors_per_cluster = sector[kOffSectorsPerCluster];
    if (!is_power_of_two(boot.m_sectors_per_cluster) || boot.m_sectors_per_cluster > 128 ||
        boot.m_sectors_per_cluster * boot.m_bytes_per_sector > 64 * 1024) {
        return BootCheck::kBadClusterSize;
    }
    boot.m_reserved_sectors = load16(sector, kOffReservedSectors);
    if (boot.m_reserved_sectors == 0) {
        return BootCheck::kNoReservedSectors;
    }
    boot.m_fat_count = sector[kOffFatCount];
    if (boot.m_fat_count == 0) {
        return BootCheck::kNoFats;
    }
    const uint32_t total16 = load16(sector, kOffTotalSectors16);
    const uint32_t total32 = load32(sector, kOffTotalSectors32);
    boot.m_fat_sectors = load32(sector, kOffFatSize32);
    if (load16(sector, kOffRootEntryCount) != 0 || load16(sector, kOffFatSize16) != 0 ||
        boot.m_fat_sectors == 0) {
        return BootCheck::kNotFat32Layout;
    }
    boot.m_total_sectors = total32 != 0 ? total32 : total16;
    boot.m_media = sector[kOffMedia];
    boot.m_hidden_sectors = load32(sector, kOffHiddenSectors);
    boot.m_ext_flags = load16(sector, kOffExtFlags);
    boot.m_version = load16(sector, kOffVersion);
    boot.m_root_cluster = load32(sector, kOffRootCluster);
    boot.m_fsinfo_sector = load16(sector, kOffFsInfoSector);
    boot.m_backup_boot_sector = load16(sector, kOffBackupBootSector);
    boot.m_has_volume_id = sector[kOffBootSignature] == kExtendedBootSignature;
    if (boot.m_has_volume_id) {
        boot.m_volume_id = load32(sector, kOffVolumeId);
        for (size_t i = 0; i < kLabelBytes; ++i) {
            const uint8_t c = sector[kOffVolumeLabel + i];
            boot.m_label[i] = c >= 0x20 && c < 0x7F ? static_cast<char>(c) : ' ';
        }
    } else {
        for (char& c : boot.m_label) {
            c = ' ';
        }
    }
    if (boot.m_version != 0) {
        return BootCheck::kBadVersion;
    }

    boot.m_sector_shift = log2_of(boot.m_bytes_per_sector);
    boot.m_cluster_sector_shift = log2_of(boot.m_sectors_per_cluster);
    boot.m_cluster_shift = boot.m_sector_shift + boot.m_cluster_sector_shift;
    boot.m_first_fat_sector = boot.m_reserved_sectors;
    const uint64_t metadata =
        uint64_t{boot.m_reserved_sectors} + uint64_t{boot.m_fat_count} * boot.m_fat_sectors;
    if (boot.m_total_sectors == 0 ||
        metadata + boot.m_sectors_per_cluster > boot.m_total_sectors) {
        return BootCheck::kBadTotalSectors;
    }
    boot.m_first_data_sector = static_cast<uint32_t>(metadata);
    boot.m_data_sectors = boot.m_total_sectors - boot.m_first_data_sector;
    boot.m_cluster_count = boot.m_data_sectors >> boot.m_cluster_sector_shift;
    if (boot.m_cluster_count < kMinClusters) {
        return BootCheck::kTooFewClusters;
    }
    if (boot.m_cluster_count > kMaxClusters) {
        return BootCheck::kTooManyClusters;
    }
    // Entries 0 and 1 are reserved; every cluster needs its own 4-byte entry.
    const uint64_t fat_entries = (uint64_t{boot.m_fat_sectors} << boot.m_sector_shift) >> 2;
    if (fat_entries < uint64_t{boot.m_cluster_count} + kFirstDataCluster) {
        return BootCheck::kFatTooSmall;
    }
    if (!is_data_cluster(boot.m_root_cluster, boot.m_cluster_count)) {
        return BootCheck::kBadRootCluster;
    }
    if (boot.m_fsinfo_sector == 0 || boot.m_fsinfo_sector >= boot.m_reserved_sectors) {
        return BootCheck::kBadFsInfoSector;
    }
    boot.m_mirrored = (boot.m_ext_flags & kExtFlagsNoMirroring) == 0;
    boot.m_active_fat = boot.m_mirrored ? 0 : (boot.m_ext_flags & kExtFlagsActiveFatMask);
    if (boot.m_active_fat >= boot.m_fat_count) {
        return BootCheck::kBadActiveFat;
    }
    out = boot;
    return BootCheck::kOk;
}

// Where cluster `cluster`'s entry lies in a FAT: the sector within the FAT
// and the byte within that sector.
struct FatPosition {
    uint32_t m_sector = 0;
    uint32_t m_offset = 0;
};

[[nodiscard]] constexpr FatPosition fat_position(const BootSector& boot, uint32_t cluster) {
    const uint64_t byte = uint64_t{cluster} << 2;
    return FatPosition{static_cast<uint32_t>(byte >> boot.m_sector_shift),
                       static_cast<uint32_t>(byte & (boot.m_bytes_per_sector - 1))};
}

// The volume sector where data cluster `cluster` begins. Precondition:
// is_data_cluster().
[[nodiscard]] constexpr uint64_t cluster_sector(const BootSector& boot, uint32_t cluster) {
    return uint64_t{boot.m_first_data_sector} +
           (uint64_t{cluster - kFirstDataCluster} << boot.m_cluster_sector_shift);
}

// ---- FSInfo -----------------------------------------------------------------------

inline constexpr size_t kOffFsInfoLead = 0;
inline constexpr size_t kOffFsInfoStruct = 484;
inline constexpr size_t kOffFsInfoFree = 488;
inline constexpr size_t kOffFsInfoNext = 492;
inline constexpr size_t kOffFsInfoTrail = 508;
inline constexpr uint32_t kFsInfoLead = 0x4161'5252;    // "RRaA"
inline constexpr uint32_t kFsInfoStruct = 0x6141'7272;  // "rrAa"
inline constexpr uint32_t kFsInfoTrail = 0xAA55'0000;
inline constexpr uint32_t kFsInfoUnknown = 0xFFFF'FFFF;  // "not known" for both hints

struct FsInfo {
    bool m_valid = false;  // all three signatures present
    uint32_t m_free_count = kFsInfoUnknown;
    uint32_t m_next_free = kFsInfoUnknown;
};

[[nodiscard]] constexpr FsInfo parse_fsinfo(lib::Span<const uint8_t> sector) {
    FsInfo info;
    if (sector.size() < kBootSectorBytes || load32(sector, kOffFsInfoLead) != kFsInfoLead ||
        load32(sector, kOffFsInfoStruct) != kFsInfoStruct ||
        load32(sector, kOffFsInfoTrail) != kFsInfoTrail) {
        return info;
    }
    info.m_valid = true;
    info.m_free_count = load32(sector, kOffFsInfoFree);
    info.m_next_free = load32(sector, kOffFsInfoNext);
    return info;
}

// ---- Directory entries ------------------------------------------------------------

inline constexpr size_t kEntryBytes = 32;
inline constexpr size_t kShortNameBytes = 11;  // 8 + 3, space-padded, no dot

inline constexpr size_t kOffName = 0;
inline constexpr size_t kOffAttributes = 11;
inline constexpr size_t kOffCaseFlags = 12;  // "NTRes": Windows NT's lowercase bits
inline constexpr size_t kOffCreateTenths = 13;
inline constexpr size_t kOffCreateTime = 14;
inline constexpr size_t kOffCreateDate = 16;
inline constexpr size_t kOffAccessDate = 18;
inline constexpr size_t kOffClusterHigh = 20;
inline constexpr size_t kOffWriteTime = 22;
inline constexpr size_t kOffWriteDate = 24;
inline constexpr size_t kOffClusterLow = 26;
inline constexpr size_t kOffFileSize = 28;

inline constexpr uint8_t kAttrReadOnly = 0x01;
inline constexpr uint8_t kAttrHidden = 0x02;
inline constexpr uint8_t kAttrSystem = 0x04;
inline constexpr uint8_t kAttrVolumeId = 0x08;
inline constexpr uint8_t kAttrDirectory = 0x10;
inline constexpr uint8_t kAttrArchive = 0x20;
inline constexpr uint8_t kAttrLongName = 0x0F;      // RO | hidden | system | volume ID
inline constexpr uint8_t kAttrLongNameMask = 0x3F;

inline constexpr uint8_t kCaseLowerBase = 0x08;
inline constexpr uint8_t kCaseLowerExtension = 0x10;

inline constexpr uint8_t kEntryEnd = 0x00;      // this and every later entry is free
inline constexpr uint8_t kEntryDeleted = 0xE5;
inline constexpr uint8_t kEntryKanji = 0x05;    // a first byte of 0xE5, stored as 0x05

// A directory holds at most 65536 entries (2 MiB).
inline constexpr uint32_t kMaxDirectoryEntries = 65536;
// The largest file: the size field is 32 bits.
inline constexpr uint64_t kMaxFileSize = 0xFFFF'FFFF;

[[nodiscard]] constexpr bool is_long_name_entry(uint8_t attributes) {
    return (attributes & kAttrLongNameMask) == kAttrLongName;
}

[[nodiscard]] constexpr uint32_t entry_first_cluster(lib::Span<const uint8_t> entry) {
    return ((static_cast<uint32_t>(load16(entry, kOffClusterHigh)) << 16) |
            load16(entry, kOffClusterLow)) &
           kEntryMask;
}

constexpr void set_entry_first_cluster(lib::Span<uint8_t> entry, uint32_t cluster) {
    store16(entry, kOffClusterHigh, static_cast<uint16_t>(cluster >> 16));
    store16(entry, kOffClusterLow, static_cast<uint16_t>(cluster));
}

// "." or "..": the two entries at the start of every subdirectory.
[[nodiscard]] constexpr bool is_dot_entry(lib::Span<const uint8_t> entry) {
    if (entry[0] != '.') {
        return false;
    }
    const size_t dots = entry[1] == '.' ? 2 : 1;
    for (size_t i = dots; i < kShortNameBytes; ++i) {
        if (entry[i] != ' ') {
            return false;
        }
    }
    return true;
}

// ---- Dates and times ----------------------------------------------------------------

// Date: bits 15-9 year - 1980, 8-5 month, 4-0 day. Time: 15-11 hours,
// 10-5 minutes, 4-0 seconds / 2. Years before 1980 are stored as 1980.
[[nodiscard]] constexpr uint16_t encode_date(uint32_t year, uint32_t month, uint32_t day) {
    const uint32_t y = year < 1980 ? 0 : (year - 1980 > 127 ? 127 : year - 1980);
    return static_cast<uint16_t>((y << 9) | ((month & 0x0F) << 5) | (day & 0x1F));
}

[[nodiscard]] constexpr uint16_t encode_time(uint32_t hour, uint32_t minute, uint32_t second) {
    return static_cast<uint16_t>(((hour & 0x1F) << 11) | ((minute & 0x3F) << 5) |
                                 ((second >> 1) & 0x1F));
}

// The creation time's tenths field (10 ms units, 0-199): the odd second
// that encode_time() drops. ROADMAP 9.5.
[[nodiscard]] constexpr uint8_t encode_tenths(uint32_t second) {
    return (second & 1) != 0 ? 100 : 0;
}

// A date, time and tenths as a calendar time; all zero for date 0 (a
// field never set, as FAT leaves creation times it does not keep).
[[nodiscard]] constexpr drivers::rtc::DateTime decode_date_time(uint16_t date, uint16_t time,
                                                                uint8_t tenths) {
    drivers::rtc::DateTime out;
    if (date == 0) {
        return out;
    }
    out.m_year = static_cast<uint16_t>(1980 + (date >> 9));
    out.m_month = static_cast<uint8_t>((date >> 5) & 0x0F);
    out.m_day = static_cast<uint8_t>(date & 0x1F);
    out.m_hour = static_cast<uint8_t>(time >> 11);
    out.m_minute = static_cast<uint8_t>((time >> 5) & 0x3F);
    out.m_second = static_cast<uint8_t>((time & 0x1F) * 2 + (tenths >= 100 ? 1 : 0));
    return out;
}

// ---- Short (8.3) names ----------------------------------------------------------------

[[nodiscard]] constexpr char to_upper(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

[[nodiscard]] constexpr char to_lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// FAT compares names without regard to (ASCII) case.
[[nodiscard]] constexpr bool equal_ignore_case(lib::StringView a, lib::StringView b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (to_upper(a[i]) != to_upper(b[i])) {
            return false;
        }
    }
    return true;
}

// A character a short name may hold as it is (after upper-casing).
[[nodiscard]] constexpr bool is_short_name_char(char c) {
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
        return true;
    }
    for (const char allowed : lib::StringView{"!#$%&'()-@^_`{}~"}) {
        if (c == allowed) {
            return true;
        }
    }
    return false;
}

// A character a long name may hold, beyond fs::is_valid_name()'s printable
// ASCII without '/': the format forbids " * : < > ? \ |.
[[nodiscard]] constexpr bool is_long_name_char(char c) {
    if (c < 0x20 || c > 0x7E) {
        return false;
    }
    for (const char forbidden : lib::StringView{"\"*/:<>?\\|"}) {
        if (c == forbidden) {
            return false;
        }
    }
    return true;
}

// A name this driver can create: 1 to `max_length` allowed characters, not
// "." or "..", not ending in a space or a dot (Windows strips those, so such
// a name could not be opened again), not only dots and spaces.
[[nodiscard]] constexpr bool is_valid_long_name(lib::StringView name, size_t max_length) {
    if (name.empty() || name.size() > max_length) {
        return false;
    }
    bool other = false;
    for (const char c : name) {
        if (!is_long_name_char(c)) {
            return false;
        }
        if (c != '.' && c != ' ') {
            other = true;
        }
    }
    const char last = name[name.size() - 1];
    return other && last != ' ' && last != '.';
}

// The 11 bytes of `name` as an exact short entry: true only if the name is
// already an upper-case 8.3 name ("README.TXT", "BIN"), which then needs no
// long name entries.
[[nodiscard]] constexpr bool exact_short_name(lib::StringView name,
                                              uint8_t (&out)[kShortNameBytes]) {
    size_t dot = name.size();
    for (size_t i = 0; i < name.size(); ++i) {
        if (name[i] == '.') {
            if (dot != name.size()) {
                return false;  // a second dot
            }
            dot = i;
        }
    }
    const size_t base = dot;
    const size_t extension = dot == name.size() ? 0 : name.size() - dot - 1;
    if (base == 0 || base > 8 || extension > 3 || (dot != name.size() && extension == 0)) {
        return false;
    }
    for (size_t i = 0; i < name.size(); ++i) {
        if (i != dot && !is_short_name_char(name[i])) {
            return false;  // lower case, spaces and the rest need a long name
        }
    }
    for (uint8_t& byte : out) {
        byte = ' ';
    }
    for (size_t i = 0; i < base; ++i) {
        out[i] = static_cast<uint8_t>(name[i]);
    }
    for (size_t i = 0; i < extension; ++i) {
        out[8 + i] = static_cast<uint8_t>(name[dot + 1 + i]);
    }
    return true;
}

// The basis of a generated short name (the format's "basis-name generation"):
// upper case, spaces and leading dots dropped, other unsuitable characters
// replaced by '_', the base cut to 8 characters, the extension (after the
// last dot) to 3. An empty base becomes "_".
constexpr void short_name_basis(lib::StringView name, uint8_t (&out)[kShortNameBytes]) {
    for (uint8_t& byte : out) {
        byte = ' ';
    }
    size_t last_dot = name.size();
    for (size_t i = 0; i < name.size(); ++i) {
        if (name[i] == '.') {
            last_dot = i;
        }
    }
    size_t start = 0;
    while (start < name.size() && name[start] == '.') {
        ++start;
    }
    if (last_dot < start) {
        last_dot = name.size();  // only leading dots: no extension
    }
    size_t base = 0;
    for (size_t i = start; i < last_dot && base < 8; ++i) {
        const char c = to_upper(name[i]);
        if (c == ' ' || c == '.') {
            continue;
        }
        out[base++] = static_cast<uint8_t>(is_short_name_char(c) ? c : '_');
    }
    if (base == 0) {
        out[base++] = '_';
    }
    size_t extension = 0;
    for (size_t i = last_dot + 1; i < name.size() && extension < 3; ++i) {
        const char c = to_upper(name[i]);
        if (c == ' ') {
            continue;
        }
        out[8 + extension++] = static_cast<uint8_t>(is_short_name_char(c) ? c : '_');
    }
}

// The basis with the numeric tail "~n" (1 <= n <= 999999) in its base,
// which is cut so that base and tail fit in 8 characters.
constexpr void apply_numeric_tail(uint8_t (&name)[kShortNameBytes], uint32_t n) {
    char digits[7] = {};
    size_t count = 0;
    for (uint32_t value = n; value != 0 && count < 6; value /= 10) {
        digits[count++] = static_cast<char>('0' + value % 10);
    }
    size_t base = 0;
    while (base < 8 && name[base] != ' ') {
        ++base;
    }
    const size_t keep = base < 8 - 1 - count ? base : 8 - 1 - count;
    size_t position = keep;
    name[position++] = '~';
    for (size_t i = count; i > 0; --i) {
        name[position++] = static_cast<uint8_t>(digits[i - 1]);
    }
    while (position < 8) {
        name[position++] = ' ';
    }
}

// A short entry's name as text: "NAME.EXT", the padding dropped, and the
// base or the extension in lower case if the case flags say so. Bytes
// outside printable ASCII become '_'. Returns the length (at most 12).
constexpr size_t format_short_name(lib::Span<const uint8_t> entry, char (&out)[13]) {
    const uint8_t flags = entry[kOffCaseFlags];
    size_t length = 0;
    const auto put = [&](uint8_t byte, bool lower) {
        char c = byte >= 0x20 && byte < 0x7F ? static_cast<char>(byte) : '_';
        out[length++] = lower ? to_lower(c) : c;
    };
    size_t base = 8;
    while (base > 0 && entry[base - 1] == ' ') {
        --base;
    }
    for (size_t i = 0; i < base; ++i) {
        const uint8_t byte = i == 0 && entry[0] == kEntryKanji ? kEntryDeleted : entry[i];
        put(byte, (flags & kCaseLowerBase) != 0);
    }
    size_t extension = 3;
    while (extension > 0 && entry[8 + extension - 1] == ' ') {
        --extension;
    }
    if (extension != 0) {
        out[length++] = '.';
        for (size_t i = 0; i < extension; ++i) {
            put(entry[8 + i], (flags & kCaseLowerExtension) != 0);
        }
    }
    out[length] = '\0';
    return length;
}

// The checksum of a short name that its long name entries carry.
[[nodiscard]] constexpr uint8_t short_name_checksum(lib::Span<const uint8_t> name) {
    uint8_t sum = 0;
    for (size_t i = 0; i < kShortNameBytes; ++i) {
        sum = static_cast<uint8_t>(((sum & 1) ? 0x80 : 0) + (sum >> 1) + name[i]);
    }
    return sum;
}

// ---- Long name entries ----------------------------------------------------------------

inline constexpr size_t kLongNameChars = 13;      // UTF-16 code units per entry
inline constexpr size_t kMaxLongNameEntries = 20;  // 255 characters
inline constexpr size_t kMaxLongName = 255;
inline constexpr uint8_t kLongNameLast = 0x40;     // in the ordinal of the last entry
inline constexpr uint8_t kLongNameOrdinalMask = 0x1F;
inline constexpr size_t kOffLongOrdinal = 0;
inline constexpr size_t kOffLongChecksum = 13;
inline constexpr size_t kOffLongType = 12;
inline constexpr size_t kOffLongCluster = 26;
// Where the 13 characters of an entry lie: 5 at 1, 6 at 14, 2 at 28.
inline constexpr uint8_t kLongCharOffsets[kLongNameChars] = {1,  3,  5,  7,  9,  14, 16,
                                                             18, 20, 22, 24, 28, 30};

[[nodiscard]] constexpr size_t long_name_entries(size_t length) {
    return (length + kLongNameChars - 1) / kLongNameChars;
}

// Fills `entry` as long name entry `ordinal` (1 = the first 13 characters)
// of `name`, the last one with kLongNameLast. After the name a 0x0000, then
// 0xFFFF padding.
constexpr void store_long_name_entry(lib::Span<uint8_t> entry, lib::StringView name,
                                     uint32_t ordinal, bool last, uint8_t checksum) {
    for (size_t i = 0; i < kEntryBytes; ++i) {
        entry[i] = 0;
    }
    entry[kOffLongOrdinal] = static_cast<uint8_t>(ordinal | (last ? kLongNameLast : 0));
    entry[kOffAttributes] = kAttrLongName;
    entry[kOffLongType] = 0;
    entry[kOffLongChecksum] = checksum;
    store16(entry, kOffLongCluster, 0);
    const size_t first = (ordinal - 1) * kLongNameChars;
    for (size_t i = 0; i < kLongNameChars; ++i) {
        const size_t position = first + i;
        uint16_t unit = 0xFFFF;
        if (position < name.size()) {
            unit = static_cast<uint8_t>(name[position]);
        } else if (position == name.size()) {
            unit = 0x0000;
        }
        store16(entry, kLongCharOffsets[i], unit);
    }
}

// The UTF-16 code unit `index` (0-12) of a long name entry.
[[nodiscard]] constexpr uint16_t long_name_unit(lib::Span<const uint8_t> entry, size_t index) {
    return load16(entry, kLongCharOffsets[index]);
}

}  // namespace valk::fs::fat32
