// The ATA disk demonstration runner (ROADMAP 9.2, storage/demos.hpp). It
// uses public interfaces only: the probe's record (storage/ata_disks.hpp), the
// registry, BlockDevice and the RAM disk factory.
//
// It writes only to a disk whose sector 0 carries the development disk's
// signature (`make disk`), and puts back what it overwrites in sectors 0 and
// the last; sectors 1-9, 1024-1151 and the worker regions are its own.

#include <stddef.h>
#include <stdint.h>

#include "core/log.hpp"
#include "drivers/ata.hpp"
#include "drivers/ata_identify.hpp"
#include "drivers/block_device.hpp"
#include "lib/bytes.hpp"
#include "lib/fixed_string.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/heap.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "storage/ata_disks.hpp"
#include "storage/demos.hpp"
#include "storage/ram_disks.hpp"
#include "storage/registry.hpp"
#include "time/timer.hpp"

namespace valk::storage {

namespace {

namespace ata = drivers::ata;
namespace block = drivers::block;
using lib::fill_bytes;
using lib::Span;
using lib::StringView;

// What `make disk` writes at the start of sector 0 and of the last sector.
constexpr StringView kHeaderSignature = "VALKRYIE-DEV-DISK v1";
constexpr StringView kFooterSignature = "VALKRYIE-DEV-DISK-END";

// The demonstration's own sectors.
constexpr uint64_t kRecordLba = 1;    // the record of the previous run
constexpr uint64_t kPersistLba = 2;   // the pattern that must survive a reboot
constexpr uint32_t kPersistSectors = 8;
constexpr uint64_t kBulkLba = 1024;   // one full request: kMaxRequestSectors sectors
constexpr uint32_t kBulkSectors = block::kMaxRequestSectors;
constexpr uint32_t kBulkParts = 4;
constexpr size_t kWorkers = 2;        // threads on the same channel at once
constexpr uint64_t kWorkerLba[kWorkers] = {4096, 8192};
constexpr uint32_t kWorkerSectors = 64;
constexpr uint32_t kWorkerRounds = 24;
constexpr uint64_t kWorkerTimeoutMs = 120'000;
constexpr uint64_t kMinimumSectors = 16'384;  // the regions above fit

constexpr StringView kRecordMagic = "VALKRYIE ATA demo record v1";
constexpr size_t kRecordMagicField = 32;
constexpr size_t kRecordRunOffset = 32;
constexpr size_t kRecordSeedOffset = 36;
constexpr size_t kRecordLbaOffset = 40;
constexpr size_t kRecordCountOffset = 44;
constexpr size_t kRecordTextOffset = 64;

constexpr size_t kGuardBytes = 64;
constexpr uint32_t kRefusalSectors = 2;  // the largest buffer a refused request names
constexpr uint8_t kGuardByte = 0xA5;
constexpr uint8_t kPoisonByte = 0xEE;

// ---- Checks --------------------------------------------------------------------------

struct Demo {
    size_t m_cases = 0;
    size_t m_passed = 0;
    DeviceEntry m_entry;               // the disk under test
    block::BlockDevice* m_disk = nullptr;
    const ata::AtaDevice* m_ata = nullptr;
    size_t m_channel = 0;
    uint32_t m_sector_size = 0;
    uint32_t m_shift = 0;
    uint64_t m_sectors = 0;
    bool m_writable = false;  // write capability and the development disk's signature
    Span<uint8_t> m_io;       // kBulkSectors sectors
    Span<uint8_t> m_expect;   // kBulkSectors sectors
    Span<uint8_t> m_saved;    // one sector
    Span<uint8_t> m_area;     // guard, kRefusalSectors sectors, guard
    Span<uint8_t> m_sector;   // the sectors inside m_area
};

void check(Demo& demo, bool ok, StringView what) {
    ++demo.m_cases;
    if (ok) {
        ++demo.m_passed;
        log::info("ata-demo: [ok]   %s", what);
    } else {
        log::warn("ata-demo: [FAIL] %s", what);
    }
}

void expect(Demo& demo, StringView what, block::Status got, block::Status expected) {
    ++demo.m_cases;
    if (got == expected) {
        ++demo.m_passed;
        log::info("ata-demo: [ok]   %s: %s", what, block::status_name(got));
    } else {
        log::warn("ata-demo: [FAIL] %s: %s, expected %s", what, block::status_name(got),
                  block::status_name(expected));
    }
}

// The channel's last failure, after a request that should not have failed.
void report_failure(const Demo& demo, block::Status status) {
    if (status != block::Status::kIoError && status != block::Status::kTimeout) {
        return;
    }
    const ata::CommandError error = ata_last_error(demo.m_channel);
    log::warn("ata-demo: last failure: command 0x%X at LBA %u: status 0x%X, error 0x%X (%s)",
              error.m_command, error.m_lba, error.m_status, error.m_error,
              block::status_name(error.m_result));
}

// ---- Bytes ---------------------------------------------------------------------------

Span<const uint8_t> constant(Span<uint8_t> bytes) {
    return Span<const uint8_t>{bytes.data(), bytes.size()};
}

bool equal(Span<const uint8_t> a, Span<const uint8_t> b) {
    return a.size() == b.size() && memcmp(a.data(), b.data(), a.size()) == 0;
}

bool starts_with(Span<const uint8_t> bytes, StringView text) {
    return bytes.size() >= text.size() && memcmp(bytes.data(), text.data(), text.size()) == 0;
}

// The printable text at the start of `bytes`, up to `limit` characters.
StringView text_at(Span<const uint8_t> bytes, size_t limit) {
    size_t n = 0;
    while (n < limit && n < bytes.size() && bytes[n] >= 0x20 && bytes[n] < 0x7F) {
        ++n;
    }
    return StringView{reinterpret_cast<const char*>(bytes.data()), n};
}

uint32_t seed_for(uint32_t run) {
    return run * 0x9E37'79B9u + 0x7F4A'7C15u;
}

uint8_t pattern_byte(uint32_t seed, uint64_t lba, size_t offset) {
    return static_cast<uint8_t>((seed >> ((offset & 3) * 8)) ^ (lba * 131) ^ (offset * 7) ^
                                (offset >> 8));
}

// Sectors from `first_lba` with the pattern of `seed`, each starting with a
// label that the shell's readsec shows.
void fill(Span<uint8_t> bytes, uint32_t shift, uint32_t seed, uint64_t first_lba) {
    const size_t sector_size = size_t{1} << shift;
    const size_t sectors = bytes.size() >> shift;
    for (size_t s = 0; s < sectors; ++s) {
        uint8_t* sector = bytes.data() + (s << shift);
        const uint64_t lba = first_lba + s;
        for (size_t i = 0; i < sector_size; ++i) {
            sector[i] = pattern_byte(seed, lba, i);
        }
        lib::FixedString<47> label;
        label.append_format("ata-demo seed %X lba %u.", seed, lba);
        memcpy(sector, label.view().data(), label.view().size());
    }
}

void put_u32(Span<uint8_t> bytes, size_t offset, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) {
        bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

uint32_t get_u32(Span<const uint8_t> bytes, size_t offset) {
    uint32_t value = 0;
    for (size_t i = 0; i < 4; ++i) {
        value |= uint32_t{bytes[offset + i]} << (8 * i);
    }
    return value;
}

// ---- 1. Detection ----------------------------------------------------------------------

// Reports the probe's record; picks the first registered ATA disk.
bool part_detection(Demo& demo) {
    log::info("ata-demo: 1. detection");
    size_t ata_found = 0;
    size_t ata_registered = 0;
    DeviceId first = kNoDevice;
    size_t first_position = 0;
    for (size_t i = 0; i < kAtaPositions; ++i) {
        AtaPosition position;
        if (!ata_position(i, position)) {
            break;
        }
        if (position.m_type == ata::DeviceType::kAta) {
            ++ata_found;
        }
        if (position.m_id != kNoDevice) {
            ++ata_registered;
            DeviceEntry entry;
            const bool known = lookup(position.m_id, entry) == Status::kOk;
            log::info("ata-demo:   %s %s: %s, registered as %s (device %u)", position.m_channel,
                      ata::drive_name(position.m_drive), ata::device_type_name(position.m_type),
                      known ? entry.m_name.view() : StringView{"?"}, position.m_id);
            if (first == kNoDevice) {
                first = position.m_id;
                first_position = i;
            }
        } else if (position.m_type == ata::DeviceType::kAta) {
            log::info("ata-demo:   %s %s: ATA disk, not registered: %s", position.m_channel,
                      ata::drive_name(position.m_drive),
                      block::status_name(position.m_init_status));
        } else {
            log::info("ata-demo:   %s %s: %s (channel: %s)", position.m_channel,
                      ata::drive_name(position.m_drive), ata::device_type_name(position.m_type),
                      ata::channel_state_name(position.m_channel_state));
        }
        if (position.m_type == ata::DeviceType::kAtapi) {
            check(demo, position.m_id == kNoDevice,
                  "the packet device (QEMU's CD-ROM drive) was recognized as ATAPI by its "
                  "signature and not registered as a disk");
        }
    }
    check(demo, ata_found >= 1, "at least one ATA disk detected");
    check(demo, ata_registered == ata_found && ata_registered == ata_disk_count(),
          "every ATA disk found is in the block device registry");
    if (first == kNoDevice) {
        log::warn("ata-demo: no ATA disk registered; attach one (make run-disk)");
        return false;
    }
    if (lookup(first, demo.m_entry) != Status::kOk ||
        open(first, demo.m_disk) != Status::kOk) {
        check(demo, false, "open the first ATA disk through the registry");
        return false;
    }
    AtaPosition position;
    static_cast<void>(ata_position(first_position, position));
    demo.m_ata = position.m_device;
    demo.m_channel = first_position / ata::kDrivesPerChannel;
    log::info("ata-demo: the disk under test: %s (device %u), %s %s", demo.m_entry.m_name.view(),
              demo.m_entry.m_id, position.m_channel, ata::drive_name(position.m_drive));
    return true;
}

// ---- 2. Identification -----------------------------------------------------------------

void part_identification(Demo& demo) {
    log::info("ata-demo: 2. identification (IDENTIFY DEVICE)");
    const block::Info& info = demo.m_disk->info();
    const ata::Identity& id = demo.m_ata->identity();
    demo.m_sector_size = demo.m_disk->sector_size();
    demo.m_shift = block::sector_shift(demo.m_sector_size);
    demo.m_sectors = demo.m_disk->sector_count();
    const uint64_t mib = (demo.m_sectors << demo.m_shift) >> 20;
    log::info("ata-demo:   model \"%s\", serial \"%s\", firmware \"%s\"", info.m_model,
              StringView{id.m_serial}, StringView{id.m_firmware});
    log::info("ata-demo:   %u sectors of %u bytes = %u MiB; LBA28 %s, LBA48 %s",
              demo.m_sectors, demo.m_sector_size, mib, StringView{id.m_lba ? "yes" : "no"},
              StringView{id.m_lba48 ? "supported (unused)" : "no"});
    lib::FixedString<48> caps;
    caps.append(demo.m_disk->has(block::kCapabilityRead) ? "read" : "");
    caps.append(demo.m_disk->has(block::kCapabilityWrite) ? " write" : "");
    caps.append(demo.m_disk->has(block::kCapabilityFlush) ? " flush" : "");
    caps.append(demo.m_disk->has(block::kCapabilityRemovable) ? " removable" : "");
    log::info("ata-demo:   kind %s; capabilities:%s%s; IDENTIFY word 0 = 0x%X",
              block::kind_name(info.m_kind), StringView{caps.view().size() != 0 ? " " : ""},
              caps.view(), demo.m_ata->identify_words()[0]);
    check(demo, info.m_kind == block::Kind::kAtaPio && id.m_ata,
          "IDENTIFY DEVICE answered: an ATA device, registered as an ATA/IDE (PIO) block device");
    check(demo, info.m_model.size() != 0, "the model string is not empty");
    check(demo, id.m_lba && demo.m_sectors == ata::lba28_capacity(id) && demo.m_sectors != 0 &&
                    demo.m_sectors <= ata::kLba28MaxSectors,
          "the capacity is IDENTIFY words 60-61, within LBA28's reach");
    check(demo, demo.m_sector_size == id.m_logical_sector_size &&
                    block::is_valid_sector_size(demo.m_sector_size),
          "the sector size is the logical sector size IDENTIFY reports");
}

// ---- 3. Sector 0 and the persistence record ----------------------------------------------

void part_first_sectors(Demo& demo) {
    log::info("ata-demo: 3. sector 0: the development disk's header");
    const Span<uint8_t> one = demo.m_io.subspan(0, demo.m_sector_size);
    block::Status status = demo.m_disk->read(0, 1, one);
    expect(demo, "read sector 0", status, block::Status::kOk);
    report_failure(demo, status);
    const bool header =
        status == block::Status::kOk && starts_with(constant(one), kHeaderSignature);
    if (header) {
        log::info("ata-demo:   sector 0: \"%s\"", text_at(constant(one), 72));
    } else {
        log::warn("ata-demo:   sector 0 has no \"%s\" signature: not the development disk",
                  kHeaderSignature);
    }
    check(demo, header, "sector 0 holds the development disk's header (written by make disk)");
    demo.m_writable = header && !demo.m_disk->read_only();
    if (demo.m_disk->read_only()) {
        log::info("ata-demo:   %s is read-only (\"ataro\"): the write tests are replaced by "
                  "refusals", demo.m_entry.m_name.view());
    } else if (!header) {
        log::warn("ata-demo:   no writes: the demonstration writes only to the development disk");
    }
}

void part_persistence(Demo& demo) {
    log::info("ata-demo: 4. writes that must survive a reboot (sectors %u-%u)", kPersistLba,
              kPersistLba + kPersistSectors - 1);
    const Span<uint8_t> record = demo.m_io.subspan(0, demo.m_sector_size);
    block::Status status = demo.m_disk->read(kRecordLba, 1, record);
    expect(demo, "read the record sector (1)", status, block::Status::kOk);
    report_failure(demo, status);
    if (status != block::Status::kOk) {
        return;
    }
    uint32_t previous_run = 0;
    const bool has_record = starts_with(constant(record), kRecordMagic) &&
                            get_u32(constant(record), kRecordLbaOffset) == kPersistLba &&
                            get_u32(constant(record), kRecordCountOffset) == kPersistSectors;
    const size_t bytes = size_t{kPersistSectors} << demo.m_shift;
    const Span<uint8_t> data = demo.m_io.subspan(0, bytes);
    const Span<uint8_t> wanted = demo.m_expect.subspan(0, bytes);
    if (has_record) {
        previous_run = get_u32(constant(record), kRecordRunOffset);
        const uint32_t seed = get_u32(constant(record), kRecordSeedOffset);
        log::info("ata-demo:   the record says: run %u wrote sectors %u-%u with seed 0x%X",
                  previous_run, kPersistLba, kPersistLba + kPersistSectors - 1, seed);
        status = demo.m_disk->read(kPersistLba, kPersistSectors, data);
        report_failure(demo, status);
        fill(wanted, demo.m_shift, seed, kPersistLba);
        lib::FixedString<120> what;
        what.append_format("sectors %u-%u still hold run %u's pattern, byte for byte: the disk "
                           "image kept them across the reboot",
                           kPersistLba, kPersistLba + kPersistSectors - 1, previous_run);
        check(demo, status == block::Status::kOk && equal(constant(data), constant(wanted)),
              what.view());
    } else {
        log::info("ata-demo:   no record yet: the first demonstration on this disk");
    }
    if (!demo.m_writable) {
        return;
    }
    const uint32_t run = previous_run + 1;
    const uint32_t seed = seed_for(run);
    fill(wanted, demo.m_shift, seed, kPersistLba);
    status = demo.m_disk->write(kPersistLba, kPersistSectors, constant(wanted));
    expect(demo, "write sectors 2-9 (one 8-sector WRITE SECTORS) with this run's pattern",
           status, block::Status::kOk);
    report_failure(demo, status);
    fill_bytes(data.data(), 0, data.size());
    status = demo.m_disk->read(kPersistLba, kPersistSectors, data);
    report_failure(demo, status);
    check(demo, status == block::Status::kOk && equal(constant(data), constant(wanted)),
          "read sectors 2-9 back: the pattern, byte for byte");

    fill_bytes(record.data(), 0, record.size());
    memcpy(record.data(), kRecordMagic.data(), kRecordMagic.size());
    static_assert(kRecordMagic.size() < kRecordMagicField);
    put_u32(record, kRecordRunOffset, run);
    put_u32(record, kRecordSeedOffset, seed);
    put_u32(record, kRecordLbaOffset, static_cast<uint32_t>(kPersistLba));
    put_u32(record, kRecordCountOffset, kPersistSectors);
    lib::FixedString<96> text;
    text.append_format("run %u wrote sectors %u-%u with seed 0x%X at %u ms after boot", run,
                       kPersistLba, kPersistLba + kPersistSectors - 1, seed, timer::uptime_ms());
    memcpy(record.data() + kRecordTextOffset, text.view().data(), text.view().size());
    status = demo.m_disk->write(kRecordLba, 1, constant(record));
    expect(demo, "write the record (sector 1) for the next boot", status, block::Status::kOk);
    report_failure(demo, status);
    status = demo.m_disk->flush();
    expect(demo, "flush the drive's write cache (FLUSH CACHE)", status, block::Status::kOk);
    report_failure(demo, status);
    log::info("ata-demo:   this is run %u; the next boot checks its pattern", run);
}

// ---- 5. Multi-sector transfers ------------------------------------------------------------

void part_bulk(Demo& demo) {
    log::info("ata-demo: 5. a full request: %u sectors from LBA %u", kBulkSectors, kBulkLba);
    const size_t bytes = size_t{kBulkSectors} << demo.m_shift;
    const uint32_t seed = seed_for(0xB0B0'0000u ^ static_cast<uint32_t>(timer::ticks()));
    fill(demo.m_expect, demo.m_shift, seed, kBulkLba);
    uint64_t start = timer::uptime_ms();
    block::Status status = demo.m_disk->write(kBulkLba, kBulkSectors, constant(demo.m_expect));
    const uint64_t write_ms = timer::uptime_ms() - start;
    expect(demo, "write 128 sectors in one WRITE SECTORS command", status, block::Status::kOk);
    report_failure(demo, status);
    fill_bytes(demo.m_io.data(), 0, demo.m_io.size());
    start = timer::uptime_ms();
    status = demo.m_disk->read(kBulkLba, kBulkSectors, demo.m_io);
    const uint64_t read_ms = timer::uptime_ms() - start;
    report_failure(demo, status);
    check(demo, status == block::Status::kOk && equal(constant(demo.m_io), constant(demo.m_expect)),
          "read them back in one READ SECTORS command: the pattern, byte for byte");
    log::info("ata-demo:   %u KiB written in %u ms and read in %u ms (PIO under emulation; the "
              "timer counts 10 ms ticks)",
              bytes >> 10, write_ms, read_ms);
    fill_bytes(demo.m_io.data(), 0, demo.m_io.size());
    const uint32_t part = kBulkSectors / kBulkParts;
    bool ok = true;
    for (uint32_t i = 0; i < kBulkParts && ok; ++i) {
        const Span<uint8_t> piece =
            demo.m_io.subspan(size_t{i * part} << demo.m_shift, size_t{part} << demo.m_shift);
        status = demo.m_disk->read(kBulkLba + i * part, part, piece);
        report_failure(demo, status);
        ok = status == block::Status::kOk;
    }
    check(demo, ok && equal(constant(demo.m_io), constant(demo.m_expect)),
          "and again in four 32-sector reads: the same bytes, so each LBA lands where it should");
}

// ---- 6. Sector 0 and the last sector ------------------------------------------------------

// Overwrites `lba` with a pattern, reads it back, then puts back what was there.
void write_and_restore(Demo& demo, uint64_t lba, StringView name) {
    const Span<uint8_t> one = demo.m_io.subspan(0, demo.m_sector_size);
    const Span<uint8_t> wanted = demo.m_expect.subspan(0, demo.m_sector_size);
    block::Status status = demo.m_disk->read(lba, 1, demo.m_saved);
    report_failure(demo, status);
    if (status != block::Status::kOk) {
        check(demo, false, "read the sector before overwriting it");
        return;
    }
    fill(wanted, demo.m_shift, seed_for(static_cast<uint32_t>(lba) ^ 0x5EC7u), lba);
    status = demo.m_disk->write(lba, 1, constant(wanted));
    report_failure(demo, status);
    fill_bytes(one.data(), 0, one.size());
    const block::Status read_back = demo.m_disk->read(lba, 1, one);
    report_failure(demo, read_back);
    lib::FixedString<96> what;
    what.append_format("write %s (LBA %u) and read it back", name, lba);
    check(demo, status == block::Status::kOk && read_back == block::Status::kOk &&
                    equal(constant(one), constant(wanted)),
          what.view());
    status = demo.m_disk->write(lba, 1, constant(demo.m_saved));
    report_failure(demo, status);
    fill_bytes(one.data(), 0, one.size());
    const block::Status again = demo.m_disk->read(lba, 1, one);
    what.clear();
    what.append_format("put %s's old contents back", name);
    check(demo, status == block::Status::kOk && again == block::Status::kOk &&
                    equal(constant(one), constant(demo.m_saved)),
          what.view());
}

void part_ends(Demo& demo) {
    const uint64_t last = demo.m_sectors - 1;
    log::info("ata-demo: 6. the first and the last sector (0 and %u)", last);
    const Span<uint8_t> one = demo.m_io.subspan(0, demo.m_sector_size);
    const block::Status status = demo.m_disk->read(last, 1, one);
    report_failure(demo, status);
    const bool footer =
        status == block::Status::kOk && starts_with(constant(one), kFooterSignature);
    if (status == block::Status::kOk) {
        log::info("ata-demo:   sector %u: \"%s\"", last, text_at(constant(one), 72));
    }
    lib::FixedString<120> what;
    what.append_format("read the last valid sector (%u): it holds the footer make disk wrote "
                       "there, so the capacity is exact",
                       last);
    check(demo, footer, what.view());
    if (demo.m_writable) {
        write_and_restore(demo, 0, "sector 0");
        write_and_restore(demo, last, "the last sector");
    }
}

// ---- 7. Refusals ---------------------------------------------------------------------------

struct Refusal {
    StringView m_what;
    uint64_t m_lba;
    uint32_t m_count;
    int64_t m_buffer_sectors;  // the buffer: this many sectors; -1: 1 byte short
    int m_address;             // 0 the demo's buffer, 1 null, 2 a user-half address
    bool m_write;
    block::Status m_expected;
};

void part_refusals(Demo& demo) {
    log::info("ata-demo: 7. requests that must be refused before the drive sees them");
    const uint64_t n = demo.m_sectors;
    const Refusal refusals[] = {
        {"read the sector after the last", n, 1, 1, 0, false, block::Status::kOutOfRange},
        {"read 2 sectors from the last", n - 1, 2, 2, 0, false, block::Status::kOutOfRange},
        {"read LBA 2^28 (past LBA28 and the disk)", uint64_t{1} << 28, 1, 1, 0, false,
         block::Status::kOutOfRange},
        {"write 1 sector at LBA 2^64-1", UINT64_MAX, 1, 1, 0, true, block::Status::kOutOfRange},
        {"read 0 sectors", 0, 0, 1, 0, false, block::Status::kZeroCount},
        {"read 129 sectors in one request", 0, 129, 1, 0, false, block::Status::kTooManySectors},
        {"read 1 sector into a buffer 1 byte short", 0, 1, -1, 0, false,
         block::Status::kBadBufferSize},
        {"write 2 sectors from a 1-sector buffer", 10, 2, 1, 0, true,
         block::Status::kBadBufferSize},
        {"read into a null buffer", 0, 1, 1, 1, false, block::Status::kBadBuffer},
        {"read into a user-half address (0x400000)", 0, 1, 1, 2, false, block::Status::kBadBuffer},
    };
    const block::Stats before = demo.m_disk->stats();
    const ata::ChannelStats channel_before = ata_channel_stats(demo.m_channel);
    for (const Refusal& r : refusals) {
        const size_t size = r.m_buffer_sectors < 0
                                ? demo.m_sector_size - 1
                                : static_cast<size_t>(r.m_buffer_sectors) << demo.m_shift;
        uint8_t* address = demo.m_sector.data();
        if (r.m_address == 1) {
            address = nullptr;
        } else if (r.m_address == 2) {
            address = mm::VirtAddr{0x40'0000}.as_ptr<uint8_t>();
        }
        fill_bytes(demo.m_sector.data(), kPoisonByte, demo.m_sector.size());
        const block::Status status =
            r.m_write ? demo.m_disk->write(r.m_lba, r.m_count, Span<const uint8_t>{address, size})
                      : demo.m_disk->read(r.m_lba, r.m_count, Span<uint8_t>{address, size});
        // The block layer refuses a write to a read-only disk before it looks
        // at the range or the buffer ("ataro").
        const block::Status expected =
            r.m_write && demo.m_disk->read_only() ? block::Status::kReadOnly : r.m_expected;
        expect(demo, r.m_what, status, expected);
    }
    bool untouched = true;
    for (size_t i = 0; i < demo.m_area.size(); ++i) {
        const bool in_sector = i >= kGuardBytes && i < kGuardBytes + demo.m_sector.size();
        if (demo.m_area[i] != (in_sector ? kPoisonByte : kGuardByte)) {
            untouched = false;
        }
    }
    check(demo, untouched, "no refused request touched the buffer or the guard bytes around it");
    const block::Stats after = demo.m_disk->stats();
    const ata::ChannelStats channel_after = ata_channel_stats(demo.m_channel);
    const size_t count = sizeof(refusals) / sizeof(refusals[0]);
    log::info("ata-demo:   %s refused %u (of %u); drive commands issued meanwhile: %u",
              demo.m_entry.m_name.view(), after.m_refused - before.m_refused, count,
              channel_after.m_commands - channel_before.m_commands);
    check(demo, after.m_refused - before.m_refused == count && after.m_reads == before.m_reads &&
                    after.m_writes == before.m_writes &&
                    channel_after.m_commands == channel_before.m_commands,
          "every refusal was counted, and not one command reached the drive");
    if (demo.m_disk->read_only()) {
        const Span<uint8_t> one = demo.m_io.subspan(0, demo.m_sector_size);
        expect(demo, "write sector 1 of the read-only disk",
               demo.m_disk->write(kRecordLba, 1, constant(one)), block::Status::kReadOnly);
    }
}

// ---- 8. Errors the drive reports -------------------------------------------------------------

// IDENTIFY's buffer: a whole 512-byte array, kept off the stack.
constinit uint16_t g_identify_words[ata::kIdentifyWords] = {};

// The channel straight, as only a test may: a READ SECTORS past the end of
// the disk, which the block layer would refuse, so that the drive refuses it
// itself (ERR); then a normal read, and IDENTIFY on an empty position.
void part_drive_errors(Demo& demo) {
    log::info("ata-demo: 8. errors the drive reports (the channel called directly, past the "
              "block layer's checks)");
    ata::Channel* channel = demo.m_ata->channel();
    const ata::Drive drive = demo.m_ata->drive();
    const Span<uint8_t> one = demo.m_io.subspan(0, demo.m_sector_size);
    const ata::ChannelStats before = ata_channel_stats(demo.m_channel);
    const auto past_end = static_cast<uint32_t>(demo.m_sectors);
    block::Status status = channel->read_sectors(drive, past_end, 1, demo.m_sector_size, one);
    const ata::CommandError error = ata_last_error(demo.m_channel);
    const ata::ChannelStats after = ata_channel_stats(demo.m_channel);
    log::info("ata-demo:   READ SECTORS at LBA %u: %s; status 0x%X, error register 0x%X%s",
              past_end, block::status_name(status), error.m_status, error.m_error,
              StringView{(error.m_error & 0x04) != 0 ? " (ABRT: command aborted)" : ""});
    lib::FixedString<120> what;
    what.append_format("the drive refused LBA %u itself: ERR set, an I/O error with the error "
                       "register saved",
                       past_end);
    check(demo, status == block::Status::kIoError && error.m_command == 0x20 &&
                    (error.m_status & 0x01) != 0 && error.m_error != 0 && error.m_lba == past_end,
          what.view());
    check(demo, after.m_errors == before.m_errors + 1 && after.m_timeouts == before.m_timeouts &&
                    after.m_resets == before.m_resets,
          "the channel counted one error, no timeout and no reset");
    status = demo.m_disk->read(0, 1, one);
    expect(demo, "the next command works: read sector 0", status, block::Status::kOk);

    const ata::Drive other = drive == ata::Drive::kMaster ? ata::Drive::kSlave
                                                         : ata::Drive::kMaster;
    AtaPosition position;
    const size_t other_index = demo.m_channel * ata::kDrivesPerChannel +
                               static_cast<size_t>(other);
    if (ata_position(other_index, position) && position.m_type == ata::DeviceType::kNone) {
        ata::DeviceType type = ata::DeviceType::kAta;
        const uint64_t start = timer::uptime_ms();
        status = channel->identify(other, g_identify_words, type);
        const uint64_t took = timer::uptime_ms() - start;
        log::info("ata-demo:   IDENTIFY DEVICE on the empty %s %s: %s (%s) after %u ms",
                  position.m_channel, ata::drive_name(other), block::status_name(status),
                  ata::device_type_name(type), took);
        check(demo, status == block::Status::kNotPresent && type == ata::DeviceType::kNone &&
                        took < ata::kReadyTimeoutMs,
              "an absent drive answers \"no device\" at once, without waiting for a timeout");
        status = demo.m_disk->read(0, 1, one);
        expect(demo, "and the disk still reads after its neighbour was selected", status,
               block::Status::kOk);
    }
}

// ---- 9. Two threads on one channel -----------------------------------------------------------

struct Worker {
    block::BlockDevice* m_disk = nullptr;
    uint32_t m_shift = 0;
    uint64_t m_lba = 0;
    uint32_t m_index = 0;
    Span<uint8_t> m_data;
    Span<uint8_t> m_check;
    uint32_t m_rounds_ok = 0;
    block::Status m_failure = block::Status::kOk;
    bool m_mismatch = false;
    bool m_done = false;  // __atomic: written by the worker, read by the runner
};

// Static: if a worker outlived the wait, it must not write into a dead stack.
constinit Worker g_workers[kWorkers];

void run_worker(void* arg) {
    Worker& worker = *static_cast<Worker*>(arg);
    for (uint32_t round = 0; round < kWorkerRounds; ++round) {
        const uint32_t seed = seed_for(0xC0DE'0000u + worker.m_index * 1000 + round);
        fill(worker.m_data, worker.m_shift, seed, worker.m_lba);
        block::Status status =
            worker.m_disk->write(worker.m_lba, kWorkerSectors, constant(worker.m_data));
        if (status == block::Status::kOk) {
            fill_bytes(worker.m_check.data(), 0, worker.m_check.size());
            status = worker.m_disk->read(worker.m_lba, kWorkerSectors, worker.m_check);
        }
        if (status != block::Status::kOk) {
            worker.m_failure = status;
            break;
        }
        if (!equal(constant(worker.m_check), constant(worker.m_data))) {
            worker.m_mismatch = true;
            break;
        }
        ++worker.m_rounds_ok;
    }
    __atomic_store_n(&worker.m_done, true, __ATOMIC_RELEASE);
}

void part_concurrency(Demo& demo) {
    log::info("ata-demo: 9. two threads on the same channel: %u rounds each of a %u-sector write "
              "and read-back",
              kWorkerRounds, kWorkerSectors);
    const size_t bytes = size_t{kWorkerSectors} << demo.m_shift;
    void* memory = heap::kmalloc(bytes * 2 * kWorkers, 16);
    if (memory == nullptr) {
        check(demo, false, "memory for the workers' buffers");
        return;
    }
    const Span<uint8_t> buffers{static_cast<uint8_t*>(memory), bytes * 2 * kWorkers};
    const ChannelLockStats lock_before = ata_lock_stats(demo.m_channel);
    size_t started = 0;
    for (size_t i = 0; i < kWorkers; ++i) {
        Worker& worker = g_workers[i];
        worker = Worker{};
        worker.m_disk = demo.m_disk;
        worker.m_shift = demo.m_shift;
        worker.m_lba = kWorkerLba[i];
        worker.m_index = static_cast<uint32_t>(i);
        worker.m_data = buffers.subspan(bytes * 2 * i, bytes);
        worker.m_check = buffers.subspan(bytes * 2 * i + bytes, bytes);
        lib::FixedString<16> name;
        name.append_format("ata-worker%u", i);
        sched::ThreadId id = 0;
        if (sched::spawn(name.view(), &run_worker, &worker, id)) {
            ++started;
        } else {
            __atomic_store_n(&worker.m_done, true, __ATOMIC_RELEASE);
        }
    }
    check(demo, started == kWorkers, "start two worker threads in this process");
    const uint64_t deadline = timer::uptime_ms() + kWorkerTimeoutMs;
    bool all_done = false;
    while (!all_done && timer::uptime_ms() < deadline) {
        sched::sleep_ms(20);
        all_done = true;
        for (const Worker& worker : g_workers) {
            all_done = all_done && __atomic_load_n(&worker.m_done, __ATOMIC_ACQUIRE);
        }
    }
    check(demo, all_done, "both workers finished within the time limit");
    if (!all_done) {
        // A worker still uses its buffers: leave them allocated.
        return;
    }
    bool ok = true;
    for (const Worker& worker : g_workers) {
        log::info("ata-demo:   worker %u (LBA %u-%u): %u of %u rounds verified%s", worker.m_index,
                  worker.m_lba, worker.m_lba + kWorkerSectors - 1, worker.m_rounds_ok,
                  kWorkerRounds,
                  StringView{worker.m_mismatch ? "; DATA MISMATCH"
                                               : (worker.m_failure != block::Status::kOk
                                                      ? "; a request failed"
                                                      : "")});
        report_failure(demo, worker.m_failure);
        ok = ok && worker.m_rounds_ok == kWorkerRounds;
    }
    const ChannelLockStats lock_after = ata_lock_stats(demo.m_channel);
    const uint64_t contended = lock_after.m_contended - lock_before.m_contended;
    log::info("ata-demo:   the %s channel's lock: %u acquisitions, %u of them found it busy "
              "and slept",
              StringView{demo.m_channel == 0 ? "primary" : "secondary"},
              lock_after.m_acquired - lock_before.m_acquired, contended);
    check(demo, ok, "every round of both workers read back exactly what it wrote");
    if (contended == 0) {
        log::info("ata-demo:   (the threads' commands never overlapped this time: the lock was "
                  "not contended)");
    }
    heap::kfree(memory);
}

// ---- 10. RAM disks ----------------------------------------------------------------------------

void part_ram_disk(Demo& demo) {
    log::info("ata-demo: 10. RAM disks still work beside the ATA disk");
    DeviceId ram = kNoDevice;
    block::Status device_status = block::Status::kOk;
    const Status created = create_ram_disk(uint64_t{1} << 20, demo.m_sector_size, ram,
                                           device_status);
    check(demo, created == Status::kOk, "create a 1 MiB RAM disk");
    if (created != Status::kOk) {
        return;
    }
    DeviceEntry entry;
    static_cast<void>(lookup(ram, entry));
    lib::FixedString<96> what;
    what.append_format("it is %s, device %u: the next id after %s's %u, no id reused",
                       entry.m_name.view(), ram, demo.m_entry.m_name.view(), demo.m_entry.m_id);
    check(demo, ram > demo.m_entry.m_id, what.view());
    block::BlockDevice* disk = nullptr;
    if (open(ram, disk) == Status::kOk) {
        // The same calls on both backends: a sector from the ATA disk onto the RAM disk.
        const Span<uint8_t> one = demo.m_io.subspan(0, demo.m_sector_size);
        const Span<uint8_t> copy = demo.m_expect.subspan(0, demo.m_sector_size);
        block::Status status = demo.m_disk->read(0, 1, one);
        if (status == block::Status::kOk) {
            status = disk->write(7, 1, constant(one));
        }
        if (status == block::Status::kOk) {
            status = disk->read(7, 1, copy);
        }
        check(demo, status == block::Status::kOk && equal(constant(one), constant(copy)),
              "copy the ATA disk's sector 0 to the RAM disk's sector 7 and read it back");
        expect(demo, "read past the RAM disk's end", disk->read(2048, 1, one),
               block::Status::kOutOfRange);
        close(ram);
    }
    check(demo, destroy_ram_disk(ram) == Status::kOk, "destroy the RAM disk");
}

// ---- Runner ----------------------------------------------------------------------------------

void run_demo(void* /*arg*/) {
    log::info("ata-demo: ATA disk demonstration (process %u)", proc::current_pid());
    Demo demo;
    if (!ata_started()) {
        log::warn("ata-demo: the ATA probe has not run");
        return;
    }
    const bool have_disk = part_detection(demo);
    if (have_disk) {
        part_identification(demo);
    }
    if (have_disk && demo.m_sectors < kMinimumSectors) {
        log::warn("ata-demo: %s has %u sectors; the demonstration needs %u",
                  demo.m_entry.m_name.view(), demo.m_sectors, kMinimumSectors);
    } else if (have_disk) {
        const size_t bulk = size_t{kBulkSectors} << demo.m_shift;
        const size_t refusal_bytes = size_t{kRefusalSectors} << demo.m_shift;
        const size_t area = kGuardBytes + refusal_bytes + kGuardBytes;
        void* io = heap::kmalloc(bulk, 16);
        void* wanted = heap::kmalloc(bulk, 16);
        void* saved = heap::kmalloc(demo.m_sector_size, 16);
        void* guarded = heap::kmalloc(area, 16);
        if (io != nullptr && wanted != nullptr && saved != nullptr && guarded != nullptr) {
            demo.m_io = Span<uint8_t>{static_cast<uint8_t*>(io), bulk};
            demo.m_expect = Span<uint8_t>{static_cast<uint8_t*>(wanted), bulk};
            demo.m_saved = Span<uint8_t>{static_cast<uint8_t*>(saved), demo.m_sector_size};
            demo.m_area = Span<uint8_t>{static_cast<uint8_t*>(guarded), area};
            demo.m_sector = demo.m_area.subspan(kGuardBytes, refusal_bytes);
            fill_bytes(demo.m_area.data(), kGuardByte, area);
            part_first_sectors(demo);
            part_persistence(demo);
            if (demo.m_writable) {
                part_bulk(demo);
            }
            part_ends(demo);
            part_refusals(demo);
            part_drive_errors(demo);
            if (demo.m_writable) {
                part_concurrency(demo);
            }
            part_ram_disk(demo);
        } else {
            check(demo, false, "memory for the demonstration's buffers");
        }
        heap::kfree(guarded);
        heap::kfree(saved);
        heap::kfree(wanted);
        heap::kfree(io);
    }
    if (demo.m_disk != nullptr) {
        const block::Stats stats = demo.m_disk->stats();
        log::info("ata-demo: %s's counters: %u reads (%u sectors), %u writes (%u sectors), %u "
                  "refused, %u errors",
                  demo.m_entry.m_name.view(), stats.m_reads, stats.m_sectors_read, stats.m_writes,
                  stats.m_sectors_written, stats.m_refused, stats.m_errors);
        const ata::ChannelStats channel = ata_channel_stats(demo.m_channel);
        log::info("ata-demo: the channel: %u commands, %u errors, %u timeouts, %u resets "
                  "(the probe's included)",
                  channel.m_commands, channel.m_errors, channel.m_timeouts, channel.m_resets);
        close(demo.m_entry.m_id);
    }
    if (demo.m_passed == demo.m_cases) {
        log::info("ata-demo: all %u checks passed", demo.m_cases);
    } else {
        log::warn("ata-demo: %u of %u checks passed", demo.m_passed, demo.m_cases);
    }
}

}  // namespace

void start_ata_demo() {
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    if (const proc::Status status = proc::spawn("ata-demo", &run_demo, nullptr, pid, thread);
        status != proc::Status::kOk) {
        log::warn("ata-demo: not started: %s", proc::status_name(status));
        return;
    }
    log::info("ata-demo: process %u started (\"atademo\" on the command line)", pid);
}

}  // namespace valk::storage
