// Compile-time checks of the MBR parser (ROADMAP 9.3, storage/mbr.hpp). Built
// by `make` like every kernel source; nothing here is linked into a call.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "storage/mbr.hpp"

namespace valk::storage::mbr {

namespace {

struct Image {
    uint8_t m_bytes[kSectorBytes] = {};

    [[nodiscard]] constexpr lib::Span<uint8_t> span() { return lib::Span<uint8_t>{m_bytes}; }
    [[nodiscard]] constexpr lib::Span<const uint8_t> view() const {
        return lib::Span<const uint8_t>{m_bytes, kSectorBytes};
    }
};

struct EntrySpec {
    uint8_t m_status;
    uint8_t m_type;
    uint32_t m_start;
    uint32_t m_count;
};

constexpr EntrySpec kNoEntry{kStatusInactive, kTypeEmpty, 0, 0};

// A sector with the boot signature and up to four entries.
constexpr Image make(EntrySpec e1, EntrySpec e2 = kNoEntry, EntrySpec e3 = kNoEntry,
                     EntrySpec e4 = kNoEntry) {
    Image image;
    const EntrySpec specs[kEntries] = {e1, e2, e3, e4};
    for (size_t i = 0; i < kEntries; ++i) {
        if (specs[i].m_type != kTypeEmpty || specs[i].m_status != kStatusInactive) {
            write_entry(image.span(), i + 1, specs[i].m_status, specs[i].m_type,
                        specs[i].m_start, specs[i].m_count);
        }
    }
    write_signatures(image.span(), 0x4B4C4156);  // "VALK"
    return image;
}

constexpr Table parse_image(const Image& image, uint64_t sectors) {
    return parse(image.view(), sectors);
}

// The development disk's layout (`make part-disk`, 131072 sectors).
constexpr uint64_t kDisk = 131072;
constexpr Table kLayout = parse_image(make({kStatusBootable, kTypeFat32Lba, 2048, 32768},
                                           {kStatusInactive, kTypeLinux, 34816, 16384},
                                           {kStatusInactive, kTypeExtendedChs, 51200, 32768}),
                                      kDisk);
static_assert(kLayout.m_kind == TableKind::kMbr);
static_assert(kLayout.m_disk_signature == 0x4B4C4156);
static_assert(kLayout.m_used == 3 && kLayout.m_accepted == 3);
static_assert(kLayout.m_entries[0].m_slot == 1 && kLayout.m_entries[3].m_slot == 4);
static_assert(kLayout.m_entries[0].bootable() && !kLayout.m_entries[1].bootable());
static_assert(kLayout.m_entries[0].m_type == kTypeFat32Lba &&
              kLayout.m_entries[0].m_start == 2048 && kLayout.m_entries[0].m_count == 32768);
static_assert(kLayout.m_entries[1].m_start == 34816 && kLayout.m_entries[1].end() == 51200);
static_assert(kLayout.m_entries[2].extended() &&
              kLayout.m_entries[2].m_check == EntryCheck::kAccepted);
static_assert(kLayout.m_entries[3].m_check == EntryCheck::kEmpty);

// No signature, a short sector, and a volume boot record's status bytes.
constexpr Image unsigned_image() {
    Image image = make({kStatusInactive, kTypeLinux, 1, 10});
    image.m_bytes[kBootSignatureOffset] = 0;
    return image;
}
static_assert(parse_image(unsigned_image(), kDisk).m_kind == TableKind::kNone);
static_assert(parse_image(unsigned_image(), kDisk).m_used == 0);
static_assert(parse(lib::Span<const uint8_t>{make({kStatusInactive, kTypeLinux, 1, 10}).m_bytes,
                                             kSectorBytes - 1},
                    kDisk)
                  .m_kind == TableKind::kNone);
static_assert(parse_image(make({0x29, kTypeLinux, 1, 10}), kDisk).m_kind ==
              TableKind::kNotPartitioned);
static_assert(parse_image(make(kNoEntry, kNoEntry, kNoEntry, {0x01, kTypeLinux, 1, 10}), kDisk)
                  .m_kind == TableKind::kNotPartitioned);

// A table with no entries is still a table.
static_assert(parse_image(make(kNoEntry), kDisk).m_kind == TableKind::kMbr);
static_assert(parse_image(make(kNoEntry), kDisk).m_used == 0);

// Bounds: the last sector is the end; one more is past it; no wrap-around.
static_assert(parse_image(make({kStatusInactive, kTypeLinux, 1, kDisk - 1}), kDisk)
                  .m_entries[0]
                  .m_check == EntryCheck::kAccepted);
static_assert(parse_image(make({kStatusInactive, kTypeLinux, 1, kDisk}), kDisk)
                  .m_entries[0]
                  .m_check == EntryCheck::kPastEnd);
static_assert(parse_image(make({kStatusInactive, kTypeLinux, kDisk - 1, 1}), kDisk)
                  .m_entries[0]
                  .m_check == EntryCheck::kAccepted);
static_assert(parse_image(make({kStatusInactive, kTypeLinux, kDisk, 1}), kDisk)
                  .m_entries[0]
                  .m_check == EntryCheck::kPastEnd);
static_assert(parse_image(make({kStatusInactive, kTypeLinux, 0xFFFFFFFF, 0xFFFFFFFF}),
                          uint64_t{1} << 40)
                  .m_entries[0]
                  .m_check == EntryCheck::kAccepted);  // ends at 2^33 - 2, inside 2^40
static_assert(parse_image(make({kStatusInactive, kTypeLinux, 2, 0xFFFFFFFF}), kDisk)
                  .m_entries[0]
                  .m_check == EntryCheck::kPastEnd);
static_assert(parse_image(make({kStatusInactive, kTypeLinux, 0, 100}), kDisk)
                  .m_entries[0]
                  .m_check == EntryCheck::kCoversMbr);
static_assert(parse_image(make({kStatusInactive, kTypeLinux, 100, 0}), kDisk)
                  .m_entries[0]
                  .m_check == EntryCheck::kZeroSectors);

// Overlaps: an entry that overlaps an earlier accepted one is rejected; the
// earlier one stays. Touching ranges do not overlap.
constexpr Table kOverlap = parse_image(make({kStatusInactive, kTypeLinux, 100, 100},
                                            {kStatusInactive, kTypeLinux, 199, 10},
                                            {kStatusInactive, kTypeLinux, 200, 10},
                                            {kStatusInactive, kTypeLinux, 50, 51}),
                                       kDisk);
static_assert(kOverlap.m_entries[0].m_check == EntryCheck::kAccepted);
static_assert(kOverlap.m_entries[1].m_check == EntryCheck::kOverlaps);
static_assert(kOverlap.m_entries[2].m_check == EntryCheck::kAccepted);
static_assert(kOverlap.m_entries[3].m_check == EntryCheck::kOverlaps);
static_assert(kOverlap.m_used == 4 && kOverlap.m_accepted == 2);
// A rejected entry does not block a later one.
constexpr Table kAfterReject = parse_image(make({kStatusInactive, kTypeLinux, 100, kDisk},
                                                {kStatusInactive, kTypeLinux, 150, 10}),
                                           kDisk);
static_assert(kAfterReject.m_entries[0].m_check == EntryCheck::kPastEnd);
static_assert(kAfterReject.m_entries[1].m_check == EntryCheck::kAccepted);

// A protective MBR: GPT, nothing accepted.
constexpr Table kGptTable =
    parse_image(make({kStatusInactive, kTypeGptProtective, 1, 0xFFFFFFFF}), kDisk);
static_assert(kGptTable.m_kind == TableKind::kGptProtective);
static_assert(kGptTable.m_accepted == 0 && kGptTable.m_entries[0].m_check == EntryCheck::kGpt);

// The extended types are containers; others are not.
static_assert(is_extended(0x05) && is_extended(0x0F) && is_extended(0x85));
static_assert(!is_extended(0x83) && !is_extended(0x0C) && !is_extended(0x00));
static_assert(type_name(0x0C) == "FAT32 (LBA)" && type_name(0x83) == "Linux");
static_assert(type_name(0x42) == "unknown");

// The encoding: little-endian values at the documented offsets.
constexpr Image kEncoded = make({kStatusBootable, kTypeLinux, 0x01020304, 0xA0B0C0D0});
static_assert(kEncoded.m_bytes[kTableOffset] == 0x80);
static_assert(kEncoded.m_bytes[kTableOffset + kEntryType] == 0x83);
static_assert(kEncoded.m_bytes[kTableOffset + kEntryStart] == 0x04);
static_assert(kEncoded.m_bytes[kTableOffset + kEntryStart + 3] == 0x01);
static_assert(kEncoded.m_bytes[kTableOffset + kEntryCount] == 0xD0);
static_assert(kEncoded.m_bytes[510] == 0x55 && kEncoded.m_bytes[511] == 0xAA);
static_assert(kEncoded.m_bytes[kDiskSignatureOffset] == 'V' &&
              kEncoded.m_bytes[kDiskSignatureOffset + 3] == 'K');

}  // namespace

}  // namespace valk::storage::mbr
