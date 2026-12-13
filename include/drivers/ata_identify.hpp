#pragma once

// ATA protocol facts the PIO driver (drivers/ata.hpp, ROADMAP 9.2) needs,
// kept constexpr so that drivers/ata/ata_checks.cpp can check them at compile
// time: the device signature, the IDENTIFY DEVICE data and LBA28 addressing.
// References: ATA/ATAPI-6 (T13/1410D) and ATA8-ACS (T13/1699-D).

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::drivers::ata {

// ---- Device signature ------------------------------------------------------------
//
// After a reset (and after a command a device refuses), the LBA mid and LBA
// high registers say what kind of device answers: ATA 00/00, ATAPI 14/EB,
// SATA in legacy mode 3C/C3, SATAPI 69/96.

enum class DeviceType : uint8_t {
    kNone,     // nothing answers at this position
    kAta,      // an ATA disk: this driver's
    kAtapi,    // a packet device (CD/DVD): not supported
    kSata,     // a SATA disk behind a legacy-mode port: not supported (AHCI later)
    kSatapi,   // a SATA packet device: not supported
    kUnknown,  // another signature
};

[[nodiscard]] constexpr lib::StringView device_type_name(DeviceType type) {
    switch (type) {
    case DeviceType::kNone:
        return "no device";
    case DeviceType::kAta:
        return "ATA disk";
    case DeviceType::kAtapi:
        return "ATAPI (packet) device";
    case DeviceType::kSata:
        return "SATA disk (legacy signature)";
    case DeviceType::kSatapi:
        return "SATAPI (packet) device";
    case DeviceType::kUnknown:
        return "unknown device";
    }
    return "unknown device";
}

[[nodiscard]] constexpr DeviceType classify_signature(uint8_t lba_mid, uint8_t lba_high) {
    if (lba_mid == 0x00 && lba_high == 0x00) {
        return DeviceType::kAta;
    }
    if (lba_mid == 0x14 && lba_high == 0xEB) {
        return DeviceType::kAtapi;
    }
    if (lba_mid == 0x3C && lba_high == 0xC3) {
        return DeviceType::kSata;
    }
    if (lba_mid == 0x69 && lba_high == 0x96) {
        return DeviceType::kSatapi;
    }
    return DeviceType::kUnknown;
}

// ---- LBA28 ------------------------------------------------------------------------
//
// LBA28 commands carry a 28-bit address: bits 0-23 in LBA low, mid and high,
// bits 24-27 in the low nibble of the device register, and an 8-bit sector
// count where 0 means 256. IDENTIFY words 60-61 report at most 0x0FFFFFFF
// sectors (a larger disk reports exactly that and needs LBA48 for the rest),
// so the last LBA28 address in use is 0x0FFFFFFE.

inline constexpr uint64_t kLba28MaxSectors = 0x0FFF'FFFF;
inline constexpr uint32_t kLba28MaxCount = 256;

enum class Drive : uint8_t {
    kMaster = 0,
    kSlave = 1,
};

[[nodiscard]] constexpr lib::StringView drive_name(Drive drive) {
    return drive == Drive::kMaster ? "master" : "slave";
}

// The device register for an LBA28 command: bits 7 and 5 set (obsolete, set
// by convention), bit 6 LBA mode, bit 4 the drive, bits 3-0 LBA bits 24-27.
[[nodiscard]] constexpr uint8_t lba28_device_register(Drive drive, uint32_t lba) {
    return static_cast<uint8_t>(0xE0 | (static_cast<uint32_t>(drive) << 4) |
                                ((lba >> 24) & 0x0F));
}

// The device register that selects a drive without an address (IDENTIFY).
[[nodiscard]] constexpr uint8_t select_register(Drive drive) {
    return static_cast<uint8_t>(0xA0 | (static_cast<uint32_t>(drive) << 4));
}

// The sector count register for `count` (1-256) sectors.
[[nodiscard]] constexpr uint8_t lba28_count_register(uint32_t count) {
    return static_cast<uint8_t>(count == kLba28MaxCount ? 0 : count);
}

// Whether `count` sectors from `lba` fit one LBA28 command on a disk of
// `capacity` sectors: 1-256 sectors, a capacity LBA28 can reach, and the
// whole range inside it (overflow-safe: lba + count is never computed). The
// driver checks this again after the block layer's checks, before it
// programs a register.
[[nodiscard]] constexpr bool lba28_request_ok(uint64_t lba, uint64_t count, uint64_t capacity) {
    return count >= 1 && count <= kLba28MaxCount && capacity <= kLba28MaxSectors &&
           lba < capacity && count <= capacity - lba;
}

// ---- IDENTIFY DEVICE ----------------------------------------------------------------

inline constexpr size_t kIdentifyWords = 256;
inline constexpr size_t kModelLength = 40;     // words 27-46
inline constexpr size_t kSerialLength = 20;    // words 10-19
inline constexpr size_t kFirmwareLength = 8;   // words 23-26

// What the driver uses of the 256 IDENTIFY DEVICE words.
struct Identity {
    bool m_ata = false;              // word 0 bit 15 clear: an ATA device
    bool m_removable = false;        // word 0 bit 7
    bool m_incomplete = false;       // word 0 bit 2: the data is incomplete
    char m_model[kModelLength + 1] = {};
    char m_serial[kSerialLength + 1] = {};
    char m_firmware[kFirmwareLength + 1] = {};
    bool m_lba = false;              // word 49 bit 9: LBA addressing
    bool m_dma = false;              // word 49 bit 8 (not used: PIO only)
    bool m_lba48 = false;            // word 83 bit 10: the 48-bit address feature set
    uint32_t m_lba28_sectors = 0;    // words 60-61
    uint64_t m_lba48_sectors = 0;    // words 100-103, when m_lba48
    uint32_t m_logical_sector_size = 512;   // words 106, 117-118
    uint32_t m_physical_sector_size = 512;  // word 106 bits 3-0
    bool m_write_cache = false;          // word 82 bit 5: supported
    bool m_write_cache_enabled = false;  // word 85 bit 5
    bool m_flush_cache = false;          // word 83 bit 12 or word 86 bit 12: FLUSH CACHE
    uint16_t m_major_version = 0;        // word 80: bit n set = ATA/ATAPI-n supported
    bool m_checksum_present = false;     // word 255 low byte 0xA5
    bool m_checksum_ok = false;          // and the 512 bytes sum to 0 mod 256
};

namespace detail {

[[nodiscard]] constexpr bool bit(uint16_t word, uint32_t index) {
    return ((word >> index) & 1) != 0;
}

// An ATA string: two characters per word, the first in the high byte, padded
// with spaces. Trimmed at both ends; anything outside printable ASCII becomes
// '?'. `out` holds `length` characters plus the NUL.
constexpr void copy_ata_string(const uint16_t (&words)[kIdentifyWords], size_t first_word,
                               size_t length, char* out) {
    char raw[kModelLength] = {};
    for (size_t i = 0; i < length; ++i) {
        const uint16_t word = words[first_word + i / 2];
        const auto c = static_cast<uint8_t>((i & 1) == 0 ? word >> 8 : word & 0xFF);
        raw[i] = (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?';
    }
    size_t begin = 0;
    while (begin < length && raw[begin] == ' ') {
        ++begin;
    }
    size_t end = length;
    while (end > begin && raw[end - 1] == ' ') {
        --end;
    }
    size_t n = 0;
    for (size_t i = begin; i < end; ++i) {
        out[n++] = raw[i];
    }
    out[n] = '\0';
}

}  // namespace detail

[[nodiscard]] constexpr Identity parse_identify(const uint16_t (&words)[kIdentifyWords]) {
    Identity id;
    id.m_ata = !detail::bit(words[0], 15);
    id.m_removable = detail::bit(words[0], 7);
    id.m_incomplete = detail::bit(words[0], 2);
    detail::copy_ata_string(words, 27, kModelLength, id.m_model);
    detail::copy_ata_string(words, 10, kSerialLength, id.m_serial);
    detail::copy_ata_string(words, 23, kFirmwareLength, id.m_firmware);
    id.m_lba = detail::bit(words[49], 9);
    id.m_dma = detail::bit(words[49], 8);
    id.m_lba28_sectors = uint32_t{words[60]} | (uint32_t{words[61]} << 16);
    id.m_major_version = (words[80] == 0xFFFF) ? 0 : words[80];

    // Words 82-87 are valid when bit 14 is set and bit 15 clear in 83 (and 84, 87).
    const bool command_sets_valid = (words[83] & 0xC000) == 0x4000;
    if (command_sets_valid) {
        id.m_write_cache = detail::bit(words[82], 5);
        id.m_write_cache_enabled = detail::bit(words[85], 5);
        id.m_lba48 = detail::bit(words[83], 10);
        id.m_flush_cache = detail::bit(words[83], 12) || detail::bit(words[86], 12);
    }
    if (id.m_lba48) {
        id.m_lba48_sectors = uint64_t{words[100]} | (uint64_t{words[101]} << 16) |
                             (uint64_t{words[102]} << 32) | (uint64_t{words[103]} << 48);
    }

    // Word 106: valid when bit 14 is set and bit 15 clear. Bit 12: a logical
    // sector longer than 256 words, its length in words 117-118. Bit 13: several
    // logical sectors per physical sector, 2^(bits 3-0) of them.
    const uint16_t sizes = words[106];
    if ((sizes & 0xC000) == 0x4000) {
        if (detail::bit(sizes, 12)) {
            const uint32_t logical_words = uint32_t{words[117]} | (uint32_t{words[118]} << 16);
            id.m_logical_sector_size = logical_words * 2;
        }
        if (detail::bit(sizes, 13)) {
            id.m_physical_sector_size = id.m_logical_sector_size << (sizes & 0x0F);
        } else {
            id.m_physical_sector_size = id.m_logical_sector_size;
        }
    }

    // Word 255: an integrity word when its low byte is 0xA5; then the sum of
    // all 512 bytes is 0 modulo 256.
    if ((words[255] & 0xFF) == 0xA5) {
        id.m_checksum_present = true;
        uint32_t sum = 0;
        for (size_t i = 0; i < kIdentifyWords; ++i) {
            sum += (words[i] & 0xFF) + (words[i] >> 8);
        }
        id.m_checksum_ok = (sum & 0xFF) == 0;
    }
    return id;
}

// The sectors the driver can address on a disk: the LBA28 count, which
// IDENTIFY caps at kLba28MaxSectors (an LBA48 disk's further sectors stay
// out of reach until the driver has LBA48 commands).
[[nodiscard]] constexpr uint64_t lba28_capacity(const Identity& id) {
    return id.m_lba28_sectors <= kLba28MaxSectors ? id.m_lba28_sectors : kLba28MaxSectors;
}

}  // namespace valk::drivers::ata
