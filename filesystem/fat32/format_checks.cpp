// Compile-time checks of the FAT32 on-disk format (ROADMAP 9.4,
// fs/fat32_format.hpp). Built by `make` like storage/mbr_checks.cpp: the
// object holds no code, but a broken rule stops the build.
//
// The reference boot sector is the one `make fat-disk` gets from mtools'
// mformat for partition 1 of the FAT development disk (`minfo` printed the
// same fields): 512-byte sectors, 2 sectors per cluster, 32 reserved
// sectors, 2 FATs of 635 sectors, 163840 sectors, root cluster 2, FSInfo in
// sector 1, backup boot sector 6, label "VALKFAT32".

#include <stddef.h>
#include <stdint.h>

#include "fs/fat32_format.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::fs::fat32 {

namespace {

struct Sector {
    uint8_t m_bytes[512] = {};
};

constexpr Sector reference_boot_sector() {
    Sector s;
    const lib::Span<uint8_t> b{s.m_bytes};
    b[0] = 0xEB;
    b[1] = 0x58;
    b[2] = 0x90;
    store16(b, kOffBytesPerSector, 512);
    b[kOffSectorsPerCluster] = 2;
    store16(b, kOffReservedSectors, 32);
    b[kOffFatCount] = 2;
    b[kOffMedia] = 0xF8;
    store32(b, kOffHiddenSectors, 2048);
    store32(b, kOffTotalSectors32, 163840);
    store32(b, kOffFatSize32, 635);
    store32(b, kOffRootCluster, 2);
    store16(b, kOffFsInfoSector, 1);
    store16(b, kOffBackupBootSector, 6);
    b[kOffBootSignature] = kExtendedBootSignature;
    store32(b, kOffVolumeId, 0x5641'4C31);
    const lib::StringView label = "VALKFAT32  ";
    for (size_t i = 0; i < kLabelBytes; ++i) {
        b[kOffVolumeLabel + i] = static_cast<uint8_t>(label[i]);
    }
    b[kOffSignature] = 0x55;
    b[kOffSignature + 1] = 0xAA;
    return s;
}

constexpr BootSector parsed(const Sector& s) {
    BootSector boot;
    static_cast<void>(parse_boot_sector(lib::Span<const uint8_t>{s.m_bytes}, boot));
    return boot;
}

constexpr BootCheck check_of(const Sector& s) {
    BootSector boot;
    return parse_boot_sector(lib::Span<const uint8_t>{s.m_bytes}, boot);
}

// The reference sector with one field changed.
constexpr Sector with16(size_t offset, uint16_t value) {
    Sector s = reference_boot_sector();
    store16(lib::Span<uint8_t>{s.m_bytes}, offset, value);
    return s;
}

constexpr Sector with32(size_t offset, uint32_t value) {
    Sector s = reference_boot_sector();
    store32(lib::Span<uint8_t>{s.m_bytes}, offset, value);
    return s;
}

constexpr Sector with8(size_t offset, uint8_t value) {
    Sector s = reference_boot_sector();
    s.m_bytes[offset] = value;
    return s;
}

constexpr BootSector kRef = parsed(reference_boot_sector());

// ---- The BPB ------------------------------------------------------------------------------

static_assert(check_of(reference_boot_sector()) == BootCheck::kOk);
static_assert(kRef.m_bytes_per_sector == 512 && kRef.m_sectors_per_cluster == 2);
static_assert(kRef.m_reserved_sectors == 32 && kRef.m_fat_count == 2 && kRef.m_fat_sectors == 635);
static_assert(kRef.m_total_sectors == 163840 && kRef.m_hidden_sectors == 2048);
static_assert(kRef.m_root_cluster == 2 && kRef.m_fsinfo_sector == 1 &&
              kRef.m_backup_boot_sector == 6);
static_assert(kRef.m_first_data_sector == 32 + 2 * 635, "reserved area, then both FATs");
static_assert(kRef.m_cluster_count == 81269, "what mformat reports: 81268 free plus the root");
static_assert(kRef.m_cluster_shift == 10 && kRef.cluster_bytes() == 1024);
static_assert(kRef.m_mirrored && kRef.m_active_fat == 0);
static_assert(kRef.label() == "VALKFAT32", "the padding is not part of the label");

static_assert(check_of(with8(kOffSignature, 0)) == BootCheck::kNoSignature);
static_assert(check_of(with8(kOffJump, 0x00)) == BootCheck::kNoJump);
static_assert(check_of(with16(kOffBytesPerSector, 256)) == BootCheck::kBadSectorSize);
static_assert(check_of(with16(kOffBytesPerSector, 1536)) == BootCheck::kBadSectorSize);
static_assert(check_of(with8(kOffSectorsPerCluster, 3)) == BootCheck::kBadClusterSize);
static_assert(check_of(with8(kOffSectorsPerCluster, 0)) == BootCheck::kBadClusterSize);
static_assert(check_of(with16(kOffReservedSectors, 0)) == BootCheck::kNoReservedSectors);
static_assert(check_of(with8(kOffFatCount, 0)) == BootCheck::kNoFats);
static_assert(check_of(with16(kOffRootEntryCount, 512)) == BootCheck::kNotFat32Layout,
              "a FAT16 root directory");
static_assert(check_of(with16(kOffFatSize16, 200)) == BootCheck::kNotFat32Layout);
static_assert(check_of(with32(kOffFatSize32, 0)) == BootCheck::kNotFat32Layout);
static_assert(check_of(with32(kOffTotalSectors32, 0)) == BootCheck::kBadTotalSectors);
static_assert(check_of(with32(kOffTotalSectors32, 1000)) == BootCheck::kBadTotalSectors,
              "smaller than the reserved area and the FATs");
static_assert(check_of(with32(kOffTotalSectors32, 1302 + 2 * 65524)) == BootCheck::kTooFewClusters,
              "65524 clusters make a FAT16 volume");
static_assert(check_of(with32(kOffTotalSectors32, 1302 + 2 * 65525)) == BootCheck::kOk,
              "65525 clusters are FAT32");
static_assert(check_of(with32(kOffFatSize32, 600)) == BootCheck::kFatTooSmall);
static_assert(check_of(with32(kOffRootCluster, 1)) == BootCheck::kBadRootCluster);
static_assert(check_of(with32(kOffRootCluster, 81271)) == BootCheck::kBadRootCluster,
              "the last cluster is 81270");
static_assert(check_of(with16(kOffFsInfoSector, 0)) == BootCheck::kBadFsInfoSector);
static_assert(check_of(with16(kOffFsInfoSector, 32)) == BootCheck::kBadFsInfoSector);
static_assert(check_of(with16(kOffVersion, 1)) == BootCheck::kBadVersion);
static_assert(check_of(with16(kOffExtFlags, 0x0082)) == BootCheck::kBadActiveFat,
              "mirroring off, FAT 2 of 2 does not exist");
static_assert(parsed(with16(kOffExtFlags, 0x0081)).m_active_fat == 1 &&
              !parsed(with16(kOffExtFlags, 0x0081)).m_mirrored);

// ---- FAT entries and clusters --------------------------------------------------------

static_assert(fat_position(kRef, 2).m_sector == 0 && fat_position(kRef, 2).m_offset == 8);
static_assert(fat_position(kRef, 200).m_sector == 1 && fat_position(kRef, 200).m_offset == 288);
static_assert(cluster_sector(kRef, 2) == 1302 && cluster_sector(kRef, 3) == 1304);
static_assert(cluster_sector(kRef, 81270) + 2 <= kRef.m_total_sectors, "the last cluster fits");

static_assert(classify(0, 81269) == Link::kFree);
static_assert(classify(1, 81269) == Link::kReserved);
static_assert(classify(2, 81269) == Link::kNext && classify(81270, 81269) == Link::kNext);
static_assert(classify(81271, 81269) == Link::kOutOfRange);
static_assert(classify(0x0FFF'FFF0, 81269) == Link::kReserved);
static_assert(classify(0x0FFF'FFF7, 81269) == Link::kBad);
static_assert(classify(0x0FFF'FFF8, 81269) == Link::kEnd &&
                  classify(0xFFFF'FFFF, 81269) == Link::kEnd,
              "the top four bits are not part of the value");
static_assert(classify(0xF000'0005, 81269) == Link::kNext);

// ---- FSInfo -------------------------------------------------------------------------------

constexpr Sector fsinfo_sector(uint32_t free, uint32_t next, bool damaged) {
    Sector s;
    const lib::Span<uint8_t> b{s.m_bytes};
    store32(b, kOffFsInfoLead, kFsInfoLead);
    store32(b, kOffFsInfoStruct, kFsInfoStruct);
    store32(b, kOffFsInfoFree, free);
    store32(b, kOffFsInfoNext, next);
    store32(b, kOffFsInfoTrail, damaged ? 0 : kFsInfoTrail);
    return s;
}

static_assert(
    parse_fsinfo(lib::Span<const uint8_t>{fsinfo_sector(81268, 3, false).m_bytes}).m_valid);
static_assert(parse_fsinfo(lib::Span<const uint8_t>{fsinfo_sector(81268, 3, false).m_bytes})
                  .m_free_count == 81268);
static_assert(
    !parse_fsinfo(lib::Span<const uint8_t>{fsinfo_sector(81268, 3, true).m_bytes}).m_valid);

// ---- Names -------------------------------------------------------------------------------

struct Name11 {
    uint8_t m_bytes[kShortNameBytes] = {};
};

constexpr bool short_is(const Name11& name, lib::StringView expected) {
    for (size_t i = 0; i < kShortNameBytes; ++i) {
        if (name.m_bytes[i] != static_cast<uint8_t>(expected[i])) {
            return false;
        }
    }
    return true;
}

constexpr Name11 exact(lib::StringView text, bool& ok) {
    Name11 name;
    ok = exact_short_name(text, name.m_bytes);
    return name;
}

constexpr bool exact_is(lib::StringView text, lib::StringView expected) {
    bool ok = false;
    const Name11 name = exact(text, ok);
    return ok && short_is(name, expected);
}

constexpr bool not_exact(lib::StringView text) {
    bool ok = true;
    static_cast<void>(exact(text, ok));
    return !ok;
}

constexpr Name11 basis(lib::StringView text, uint32_t tail) {
    Name11 name;
    short_name_basis(text, name.m_bytes);
    if (tail != 0) {
        apply_numeric_tail(name.m_bytes, tail);
    }
    return name;
}

static_assert(exact_is("README.TXT", "README  TXT"));
static_assert(exact_is("BIN", "BIN        "));
static_assert(exact_is("A1_~$.X", "A1_~$   X  "));
static_assert(not_exact("readme.txt"), "lower case needs a long name");
static_assert(not_exact("A.B.C") && not_exact("TOOLONGNAME") && not_exact("A.TEXT"));
static_assert(not_exact("TWO WORDS") && not_exact(".HIDDEN") && not_exact("END."));

static_assert(short_is(basis("Long File Name Example.txt", 0), "LONGFILETXT"));
static_assert(short_is(basis("Long File Name Example.txt", 1), "LONGFI~1TXT"));
static_assert(short_is(basis("Long File Name Example.txt", 12), "LONGF~12TXT"));
static_assert(short_is(basis("Long File Name Example.txt", 123456), "L~123456TXT"));
static_assert(short_is(basis("hello.txt", 1), "HELLO~1 TXT"));
static_assert(short_is(basis(".bashrc", 1), "BASHRC~1   "), "leading dots dropped, no extension");
static_assert(short_is(basis("a+b,c.tar.gz", 0), "A_B_CTARGZ "),
              "other dots dropped, the last one starts the extension");
static_assert(short_is(basis("a+b,c.tar.gz", 1), "A_B_CT~1GZ "));
static_assert(short_is(basis("...", 1), "_~1        "));

constexpr bool formats_as(lib::StringView raw11, uint8_t flags, lib::StringView expected) {
    uint8_t entry[kEntryBytes] = {};
    for (size_t i = 0; i < kShortNameBytes; ++i) {
        entry[i] = static_cast<uint8_t>(raw11[i]);
    }
    entry[kOffCaseFlags] = flags;
    char out[13] = {};
    const size_t length = format_short_name(lib::Span<const uint8_t>{entry, kEntryBytes}, out);
    return lib::StringView{out, length} == expected;
}

static_assert(formats_as("README  TXT", 0, "README.TXT"));
static_assert(formats_as("README  TXT", kCaseLowerBase | kCaseLowerExtension, "readme.txt"));
static_assert(formats_as("README  TXT", kCaseLowerExtension, "README.txt"));
static_assert(formats_as("BIN        ", 0, "BIN"));
static_assert(formats_as("\x05" "BC     TXT", 0, "_BC.TXT"), "0x05 stands for 0xE5");

static_assert(is_valid_long_name("Long File Name Example.txt", 63));
static_assert(is_valid_long_name("a+b,c;d=e[f]", 63));
static_assert(!is_valid_long_name("a:b", 63) && !is_valid_long_name("a*b", 63));
static_assert(!is_valid_long_name("a?b", 63) && !is_valid_long_name("a\\b", 63));
static_assert(!is_valid_long_name("name.", 63) && !is_valid_long_name("name ", 63));
static_assert(!is_valid_long_name("...", 63) && !is_valid_long_name("", 63));
static_assert(!is_valid_long_name("1234567890", 9));

static_assert(equal_ignore_case("ReadMe.TXT", "README.txt") && !equal_ignore_case("a", "ab"));

// ---- Long name entries ----------------------------------------------------------------

struct Raw {
    uint8_t m_bytes[kEntryBytes] = {};
};

constexpr Raw long_entry(lib::StringView name, uint32_t ordinal, bool last) {
    Raw raw;
    store_long_name_entry(lib::Span<uint8_t>{raw.m_bytes}, name, ordinal, last, 0x5A);
    return raw;
}

constexpr uint16_t unit(const Raw& raw, size_t index) {
    return long_name_unit(lib::Span<const uint8_t>{raw.m_bytes}, index);
}

// 26 characters: two full entries, no terminator, no padding.
static_assert(long_name_entries(26) == 2 && long_name_entries(27) == 3 &&
              long_name_entries(1) == 1);
static_assert(long_entry("Long File Name Example.txt", 2, true).m_bytes[0] == 0x42);
static_assert(long_entry("Long File Name Example.txt", 1, false).m_bytes[0] == 0x01);
static_assert(unit(long_entry("Long File Name Example.txt", 2, true), 0) == 'e' &&
              unit(long_entry("Long File Name Example.txt", 2, true), 12) == 't');
static_assert(long_entry("abc", 1, true).m_bytes[kOffAttributes] == kAttrLongName &&
              long_entry("abc", 1, true).m_bytes[kOffLongChecksum] == 0x5A);
static_assert(unit(long_entry("abc", 1, true), 2) == 'c' &&
              unit(long_entry("abc", 1, true), 3) == 0x0000 &&
              unit(long_entry("abc", 1, true), 4) == 0xFFFF &&
              unit(long_entry("abc", 1, true), 12) == 0xFFFF);

constexpr bool checksum_sensitive() {
    const uint8_t a[kShortNameBytes] = {'L', 'O', 'N', 'G', 'F', 'I', '~', '1', 'T', 'X', 'T'};
    const uint8_t b[kShortNameBytes] = {'L', 'O', 'N', 'G', 'F', 'I', '~', '2', 'T', 'X', 'T'};
    return short_name_checksum(lib::Span<const uint8_t>{a, kShortNameBytes}) !=
           short_name_checksum(lib::Span<const uint8_t>{b, kShortNameBytes});
}
static_assert(checksum_sensitive());

// ---- Dates and times ----------------------------------------------------------------

static_assert(encode_date(2026, 12, 14) == ((46 << 9) | (12 << 5) | 14));
static_assert(encode_date(1970, 1, 1) == encode_date(1980, 0, 0) + ((1 << 5) | 1));
static_assert(encode_time(13, 45, 31) == ((13 << 11) | (45 << 5) | 15), "two-second steps");

constexpr bool date_time_round_trip() {
    const drivers::rtc::DateTime t =
        decode_date_time(encode_date(2026, 12, 14), encode_time(13, 45, 31), encode_tenths(31));
    return t.m_year == 2026 && t.m_month == 12 && t.m_day == 14 && t.m_hour == 13 &&
           t.m_minute == 45 && t.m_second == 31;
}
static_assert(date_time_round_trip(), "the tenths field keeps the odd second");
static_assert(decode_date_time(0, 0x1234, 0).m_year == 0, "date 0: no time kept");

// ---- Directory entries ------------------------------------------------------------------

constexpr bool cluster_round_trip() {
    uint8_t entry[kEntryBytes] = {};
    set_entry_first_cluster(lib::Span<uint8_t>{entry, kEntryBytes}, 0x0012'3456);
    return entry_first_cluster(lib::Span<const uint8_t>{entry, kEntryBytes}) == 0x0012'3456 &&
           load16(lib::Span<const uint8_t>{entry, kEntryBytes}, kOffClusterHigh) == 0x0012;
}
static_assert(cluster_round_trip());

constexpr bool dot_entries() {
    uint8_t dot[kEntryBytes] = {'.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    uint8_t dotdot[kEntryBytes] = {'.', '.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    uint8_t other[kEntryBytes] = {'.', 'X', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    return is_dot_entry(lib::Span<const uint8_t>{dot, kEntryBytes}) &&
           is_dot_entry(lib::Span<const uint8_t>{dotdot, kEntryBytes}) &&
           !is_dot_entry(lib::Span<const uint8_t>{other, kEntryBytes});
}
static_assert(dot_entries());

static_assert(is_long_name_entry(kAttrLongName) && is_long_name_entry(kAttrLongName | 0x40) &&
              !is_long_name_entry(kAttrDirectory));

}  // namespace

}  // namespace valk::fs::fat32
