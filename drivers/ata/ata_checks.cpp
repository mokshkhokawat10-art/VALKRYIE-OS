// Compile-time checks of the ATA protocol helpers (ROADMAP 9.2,
// drivers/ata_identify.hpp): signatures, LBA28 registers and ranges, and the
// IDENTIFY DEVICE parser on a synthetic block shaped like QEMU's. Built by
// `make` with the kernel; it holds no code.

#include <stddef.h>
#include <stdint.h>

#include "drivers/ata_identify.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::ata {

namespace {

using lib::StringView;

// ---- Signatures ---------------------------------------------------------------------

static_assert(classify_signature(0x00, 0x00) == DeviceType::kAta);
static_assert(classify_signature(0x14, 0xEB) == DeviceType::kAtapi);
static_assert(classify_signature(0x3C, 0xC3) == DeviceType::kSata);
static_assert(classify_signature(0x69, 0x96) == DeviceType::kSatapi);
static_assert(classify_signature(0xFF, 0xFF) == DeviceType::kUnknown, "an absent drive's");
static_assert(classify_signature(0x14, 0x00) == DeviceType::kUnknown);

// ---- LBA28 registers ----------------------------------------------------------------

static_assert(lba28_device_register(Drive::kMaster, 0) == 0xE0);
static_assert(lba28_device_register(Drive::kSlave, 0) == 0xF0);
static_assert(lba28_device_register(Drive::kMaster, 0x0FFF'FFFE) == 0xEF, "bits 24-27");
static_assert(lba28_device_register(Drive::kSlave, 0x0A12'3456) == 0xFA);
static_assert(lba28_device_register(Drive::kMaster, 0xF000'0000) == 0xE0,
              "bits above 27 never reach the register");
static_assert(select_register(Drive::kMaster) == 0xA0 && select_register(Drive::kSlave) == 0xB0);
static_assert(lba28_count_register(1) == 1 && lba28_count_register(128) == 128);
static_assert(lba28_count_register(256) == 0, "0 means 256 sectors");

// ---- LBA28 ranges -------------------------------------------------------------------

constexpr uint64_t kDisk = 65'536;  // the 32 MiB development disk
static_assert(lba28_request_ok(0, 1, kDisk), "sector 0");
static_assert(lba28_request_ok(kDisk - 1, 1, kDisk), "the last sector");
static_assert(lba28_request_ok(kDisk - 128, 128, kDisk), "a full request that ends at the end");
static_assert(lba28_request_ok(0, 256, kDisk), "256 sectors in one command");
static_assert(!lba28_request_ok(kDisk, 1, kDisk), "the sector after the last");
static_assert(!lba28_request_ok(kDisk - 1, 2, kDisk), "across the end");
static_assert(!lba28_request_ok(0, 0, kDisk), "no sectors");
static_assert(!lba28_request_ok(0, 257, kDisk), "more than one command can move");
static_assert(!lba28_request_ok(UINT64_MAX, 2, kDisk), "lba + count overflows");
static_assert(!lba28_request_ok(uint64_t{1} << 28, 1, kDisk), "past LBA28");
static_assert(lba28_request_ok(kLba28MaxSectors - 1, 1, kLba28MaxSectors),
              "the last LBA28 sector, 0x0FFFFFFE");
static_assert(!lba28_request_ok(kLba28MaxSectors, 1, kLba28MaxSectors));
static_assert(!lba28_request_ok(0, 1, kLba28MaxSectors + 1), "a capacity LBA28 cannot reach");

// ---- IDENTIFY DEVICE ----------------------------------------------------------------

struct Block {
    uint16_t m_words[kIdentifyWords] = {};
};

// Puts `text` into words [first, first + length / 2), two characters per word,
// the first in the high byte, padded with spaces (as a drive does).
constexpr void put_string(Block& block, size_t first, size_t length, StringView text) {
    for (size_t i = 0; i < length; i += 2) {
        const char a = i < text.size() ? text[i] : ' ';
        const char b = i + 1 < text.size() ? text[i + 1] : ' ';
        block.m_words[first + i / 2] =
            static_cast<uint16_t>((static_cast<uint8_t>(a) << 8) | static_cast<uint8_t>(b));
    }
}

constexpr Block qemu_like_block() {
    Block block;
    block.m_words[0] = 0x0040;  // fixed device, ATA
    put_string(block, 10, kSerialLength, "QM00001");
    put_string(block, 23, kFirmwareLength, "2.5+");
    put_string(block, 27, kModelLength, "QEMU HARDDISK");
    block.m_words[49] = (1 << 9) | (1 << 8);  // LBA, DMA
    block.m_words[60] = 0x0000;                // 65536 sectors
    block.m_words[61] = 0x0001;
    block.m_words[80] = 0x00F0;                // ATA/ATAPI-4 to -7
    block.m_words[82] = (1 << 14) | (1 << 5) | 1;
    block.m_words[83] = (1 << 14) | (1 << 13) | (1 << 12) | (1 << 10);
    block.m_words[85] = (1 << 14) | (1 << 5) | 1;
    block.m_words[86] = (1 << 13) | (1 << 12) | (1 << 10);
    block.m_words[100] = 0x0000;               // LBA48: 65536 too
    block.m_words[101] = 0x0001;
    return block;
}

constexpr bool same(const char* a, StringView b) {
    return StringView{a} == b;
}

constexpr Identity kQemu = parse_identify(qemu_like_block().m_words);
static_assert(kQemu.m_ata && !kQemu.m_removable && !kQemu.m_incomplete);
static_assert(same(kQemu.m_model, "QEMU HARDDISK"), "trailing spaces trimmed");
static_assert(same(kQemu.m_serial, "QM00001"));
static_assert(same(kQemu.m_firmware, "2.5+"));
static_assert(kQemu.m_lba && kQemu.m_dma && kQemu.m_lba48);
static_assert(kQemu.m_lba28_sectors == 65'536 && kQemu.m_lba48_sectors == 65'536);
static_assert(lba28_capacity(kQemu) == 65'536);
static_assert(kQemu.m_logical_sector_size == 512 && kQemu.m_physical_sector_size == 512,
              "word 106 not valid: 512 by default");
static_assert(kQemu.m_write_cache && kQemu.m_write_cache_enabled && kQemu.m_flush_cache);
static_assert(kQemu.m_major_version == 0x00F0);
static_assert(!kQemu.m_checksum_present);

// A packet device (word 0 bit 15), a CHS-only drive, a leading-space serial.
constexpr Block other_block() {
    Block block = qemu_like_block();
    block.m_words[0] = 0x85C0;
    block.m_words[49] = 0;
    put_string(block, 10, kSerialLength, "      WD-12345");
    return block;
}
constexpr Identity kOther = parse_identify(other_block().m_words);
static_assert(!kOther.m_ata && kOther.m_removable && !kOther.m_lba);
static_assert(same(kOther.m_serial, "WD-12345"), "leading spaces trimmed");

// A 4Kn disk: word 106 valid, logical sector of 2048 words; a large LBA28 count capped.
constexpr Block large_block() {
    Block block = qemu_like_block();
    block.m_words[106] = (1 << 14) | (1 << 12);
    block.m_words[117] = 2048;
    block.m_words[118] = 0;
    block.m_words[60] = 0xFFFF;
    block.m_words[61] = 0x0FFF;
    block.m_words[100] = 0x0000;
    block.m_words[101] = 0x0000;
    block.m_words[102] = 0x0001;  // 2^32 sectors through LBA48
    return block;
}
constexpr Identity kLarge = parse_identify(large_block().m_words);
static_assert(kLarge.m_logical_sector_size == 4096 && kLarge.m_physical_sector_size == 4096);
static_assert(lba28_capacity(kLarge) == kLba28MaxSectors);
static_assert(kLarge.m_lba48_sectors == uint64_t{1} << 32);

// An integrity word: low byte 0xA5, high byte making the byte sum 0 mod 256.
constexpr Block checksummed_block(bool corrupt) {
    Block block = qemu_like_block();
    uint32_t sum = 0xA5;
    for (size_t i = 0; i < kIdentifyWords - 1; ++i) {
        sum += (block.m_words[i] & 0xFF) + (block.m_words[i] >> 8);
    }
    const auto check = static_cast<uint8_t>(0x100 - (sum & 0xFF));
    block.m_words[255] = static_cast<uint16_t>((check << 8) | 0xA5);
    if (corrupt) {
        block.m_words[1] ^= 1;
    }
    return block;
}
static_assert(parse_identify(checksummed_block(false).m_words).m_checksum_ok);
static_assert(parse_identify(checksummed_block(true).m_words).m_checksum_present);
static_assert(!parse_identify(checksummed_block(true).m_words).m_checksum_ok);

}  // namespace

}  // namespace valk::drivers::ata
