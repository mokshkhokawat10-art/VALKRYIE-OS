// The storage I/O and partition demonstration runner (ROADMAP 9.3,
// storage/demos.hpp). It uses public interfaces only: the storage I/O manager
// (storage/io.hpp), the partition registry, the block device registry, the
// RAM disk factory and the ATA probe's record.
//
// It writes only to a disk whose sector 0 begins with the partitioned
// development disk's signature (`make part-disk`), and there only in the gap
// before the first partition (sectors 1000-1009) and inside partition 2
// (record in its sector 1; test areas at 100-399, 499-504, 700, 800 and 900).
// Partition 1, the MBR, the extended partition's EBR and the marked first and
// last sectors of each partition are only read.

#include <stddef.h>
#include <stdint.h>

#include "core/log.hpp"
#include "drivers/block_device.hpp"
#include "lib/bytes.hpp"
#include "lib/fixed_string.hpp"
#include "lib/format.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/heap.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "storage/ata_disks.hpp"
#include "storage/demos.hpp"
#include "storage/io.hpp"
#include "storage/mbr.hpp"
#include "storage/partitions.hpp"
#include "storage/ram_disks.hpp"
#include "storage/registry.hpp"
#include "time/timer.hpp"

namespace valk::storage {

namespace {

namespace block = drivers::block;
using lib::fill_bytes;
using lib::Span;
using lib::StringView;

// What `make part-disk` writes (Makefile): its signature at the start of
// sector 0, and text at the start of each partition's first and last sector.
constexpr StringView kDiskSignature = "VALKRYIE-PART-DISK v1";
constexpr StringView kOldDiskSignature = "VALKRYIE-DEV-DISK v1";  // `make disk` (9.2)
constexpr StringView kP1First = "VALKRYIE-PART p1 FIRST";
constexpr StringView kP1Last = "VALKRYIE-PART p1 LAST";
constexpr StringView kP2First = "VALKRYIE-PART p2 FIRST";
constexpr StringView kP2Last = "VALKRYIE-PART p2 LAST";
constexpr uint32_t kMbrSignature = 0x4B4C4156;  // "VALK"

// The layout (storage/mbr_checks.cpp checks the same table).
constexpr uint64_t kDiskSectors = 131072;
constexpr uint64_t kP1Start = 2048;
constexpr uint64_t kP1Sectors = 32768;
constexpr uint64_t kP2Start = 34816;
constexpr uint64_t kP2Sectors = 16384;
constexpr uint64_t kExtendedStart = 51200;
constexpr uint64_t kExtendedSectors = 32768;

constexpr uint32_t kSector = 512;     // the development disk's sector size
constexpr uint64_t kRunSectors = 300;  // three requests: 128 + 128 + 44
constexpr uint64_t kRecordLba = 1;    // in p2
constexpr uint64_t kPatternLba = 100;
constexpr uint64_t kBytesLba = 499;   // 499-504
constexpr uint64_t kSmallLba = 700;
constexpr uint64_t kSharedLba = 800;  // two threads' read-modify-writes
constexpr uint64_t kGuardLba = 900;
constexpr uint64_t kGapLba = 1000;    // on the whole disk, before p1
constexpr uint32_t kSharedBytes = 256;  // each thread's bytes in the shared sector

constexpr StringView kRecordMagic = "VALKRYIE io-demo record v1";
constexpr size_t kRecordRun = 32;
constexpr size_t kRecordSeed = 36;

constexpr uint8_t kPoison = 0xEE;
constexpr uint64_t kWorkerTimeoutMs = 60'000;

// ---- Checks --------------------------------------------------------------------------

struct Demo {
    size_t m_cases = 0;
    size_t m_passed = 0;
    DeviceId m_disk = kNoDevice;  // the partitioned development disk
    DeviceName m_disk_name;
    DeviceId m_p1 = kNoDevice;
    DeviceId m_p2 = kNoDevice;
    bool m_writable = false;
    Span<uint8_t> m_a;  // kRunSectors sectors
    Span<uint8_t> m_b;  // kRunSectors sectors
};

template <typename... Args>
void check(Demo& demo, bool ok, lib::FormatString<Args...> format, const Args&... args) {
    lib::FixedString<120> text;
    text.format(format, args...);
    ++demo.m_cases;
    if (ok) {
        ++demo.m_passed;
        log::info("io-demo: [ok]   %s", text.view());
    } else {
        log::warn("io-demo: [FAIL] %s", text.view());
    }
}

// A call's answer against the expected one.
void expect(Demo& demo, StringView what, const io::Result& got, io::Status expected) {
    ++demo.m_cases;
    if (got.m_status == expected) {
        ++demo.m_passed;
        log::info("io-demo: [ok]   %s: %s", what, io::status_name(got.m_status));
    } else {
        log::warn("io-demo: [FAIL] %s: %s (device: %s), expected %s", what,
                  io::status_name(got.m_status), block::status_name(got.m_device),
                  io::status_name(expected));
    }
}

Span<const uint8_t> view(Span<uint8_t> bytes) {
    return Span<const uint8_t>{bytes.data(), bytes.size()};
}

bool same(Span<const uint8_t> a, Span<const uint8_t> b) {
    return a.size() == b.size() && memcmp(a.data(), b.data(), a.size()) == 0;
}

bool starts_with(Span<const uint8_t> bytes, StringView text) {
    return bytes.size() >= text.size() && memcmp(bytes.data(), text.data(), text.size()) == 0;
}

bool all(Span<const uint8_t> bytes, uint8_t value) {
    for (const uint8_t byte : bytes) {
        if (byte != value) {
            return false;
        }
    }
    return true;
}

uint8_t pattern(uint32_t seed, uint64_t index) {
    uint64_t x = (uint64_t{seed} * 0x9E37'79B9'7F4A'7C15) ^ (index * 0xD1B5'4A32'D192'ED03);
    x ^= x >> 29;
    x *= 0xBF58'476D'1CE4'E5B9;
    x ^= x >> 32;
    return static_cast<uint8_t>(x);
}

void fill_pattern(Span<uint8_t> bytes, uint32_t seed) {
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = pattern(seed, i);
    }
}

uint32_t read_le32(Span<const uint8_t> bytes, size_t offset) {
    return mbr::read_le32(bytes, offset);
}

io::DeviceInfo info_of(DeviceId id) {
    io::DeviceInfo info;
    static_cast<void>(io::device_info(id, info));
    return info;
}

uint32_t users_of(DeviceId id) {
    DeviceEntry entry;
    return lookup(id, entry) == Status::kOk ? entry.m_users : 0;
}

// ---- Worker threads ------------------------------------------------------------------

struct Worker;
using Task = void (*)(Worker& worker);

struct Worker {
    Task m_task = nullptr;
    DeviceId m_id = kNoDevice;
    uint64_t m_base = 0;  // a byte offset or a timeout, as the task reads it
    io::Status m_status = io::Status::kOk;
    uint64_t m_started_ms = 0;
    uint64_t m_finished_ms = 0;
    uint32_t m_ok = 0;
    uint8_t m_sector[kSector] = {};
    bool m_done = false;  // set last, with release order
};

constinit Worker g_workers[2];

void run_worker(void* arg) {
    auto* const worker = static_cast<Worker*>(arg);
    worker->m_started_ms = timer::uptime_ms();
    worker->m_task(*worker);
    worker->m_finished_ms = timer::uptime_ms();
    __atomic_store_n(&worker->m_done, true, __ATOMIC_RELEASE);
}

bool start_worker(Worker& worker, StringView name, Task task, DeviceId id, uint64_t base) {
    // Field by field: a Worker is too large for a temporary on the stack.
    worker.m_status = io::Status::kOk;
    worker.m_started_ms = 0;
    worker.m_finished_ms = 0;
    worker.m_ok = 0;
    fill_bytes(worker.m_sector, 0, sizeof(worker.m_sector));
    __atomic_store_n(&worker.m_done, false, __ATOMIC_RELEASE);
    worker.m_task = task;
    worker.m_id = id;
    worker.m_base = base;
    sched::ThreadId thread = 0;
    if (!sched::spawn(name, &run_worker, &worker, thread)) {
        __atomic_store_n(&worker.m_done, true, __ATOMIC_RELEASE);
        return false;
    }
    return true;
}

bool done(const Worker& worker) {
    return __atomic_load_n(&worker.m_done, __ATOMIC_ACQUIRE);
}

bool wait_done(const Worker& worker, uint64_t timeout_ms) {
    const uint64_t deadline = timer::uptime_ms() + timeout_ms;
    while (!done(worker) && timer::uptime_ms() < deadline) {
        sched::sleep_ms(10);
    }
    return done(worker);
}

void task_read_sector(Worker& worker) {
    worker.m_status = io::read_sectors(worker.m_id, 0, 1, Span<uint8_t>{worker.m_sector}).m_status;
}

void task_short_guard(Worker& worker) {
    io::DeviceGuard guard;
    worker.m_status = guard.acquire(worker.m_id, worker.m_base);
}

// Takes a guard and ends the thread holding it.
void task_guard_and_exit(Worker& worker) {
    io::DeviceGuard guard;
    worker.m_status = guard.acquire(worker.m_id);
    worker.m_finished_ms = timer::uptime_ms();
    __atomic_store_n(&worker.m_done, true, __ATOMIC_RELEASE);
    sched::exit_thread();
}

// The value the shared-sector test leaves at byte `offset`: never 0, the
// cleared sector's value, so that a lost write shows.
uint8_t shared_value(uint64_t offset) {
    return static_cast<uint8_t>(offset % 255 + 1);
}

// kSharedBytes one-byte writes, each a read-modify-write of the same sector.
void task_shared_bytes(Worker& worker) {
    for (uint32_t i = 0; i < kSharedBytes; ++i) {
        const uint8_t byte = shared_value(worker.m_base + i);
        const io::Result result =
            io::write_bytes(worker.m_id, kSharedLba * kSector + worker.m_base + i,
                            Span<const uint8_t>{&byte, 1});
        if (result.ok()) {
            ++worker.m_ok;
        } else {
            worker.m_status = result.m_status;
        }
    }
}

// ---- 1. Enumeration --------------------------------------------------------------------

void part_enumeration(Demo& demo) {
    log::info("io-demo: 1. device enumeration");
    const size_t count = io::device_count();
    size_t listed = 0;
    size_t partitions = 0;
    bool consistent = true;
    for (size_t i = 0; i < count; ++i) {
        io::DeviceInfo info;
        if (!io::device_at(i, info)) {
            consistent = false;
            continue;
        }
        ++listed;
        log::info("io-demo:   %s (device %u): %s \"%s\", %u sectors of %u bytes, %s",
                  info.m_name.view(), info.m_id, block::kind_name(info.m_kind), info.m_model,
                  info.m_geometry.m_sector_count, info.m_geometry.m_sector_size,
                  (info.m_capabilities & block::kCapabilityWrite) != 0 ? "read-write"
                                                                         : "read-only");
        if (info.is_partition()) {
            log::info("io-demo:     on %s (device %u) from sector %u", info.m_disk_name.view(),
                      info.m_disk, info.m_disk_start);
        }
        DeviceId found = kNoDevice;
        consistent = consistent && io::find(info.m_name.view(), found) == io::Status::kOk &&
                     found == info.m_id && info.m_disk != kNoDevice;
        if (info.is_partition()) {
            ++partitions;
            consistent = consistent && info.m_disk != info.m_id;
        } else {
            consistent = consistent && info.m_disk == info.m_id && info.m_disk_start == 0;
        }
    }
    check(demo, count >= 1 && listed == count, "%u devices registered, %u listed in id order",
          count, listed);
    check(demo, consistent,
          "names resolve to their ids; each device knows its disk (%u partitions)", partitions);
    DeviceId unused = kNoDevice;
    check(demo, io::find("nodisk9", unused) == io::Status::kNotFound,
          "an unknown name is not found");

    // The partitioned development disk: the scanned disk with its signature.
    uint8_t head[32] = {};
    const size_t scanned = scanned_disk_count();
    for (size_t i = 0; i < scanned && demo.m_disk == kNoDevice; ++i) {
        DiskScan scan;
        if (scanned_disk_at(i, scan) && scan.m_sector_size == kSector &&
            io::read_bytes(scan.m_disk, 0, Span<uint8_t>{head}).ok() &&
            starts_with(Span<const uint8_t>{head}, kDiskSignature)) {
            demo.m_disk = scan.m_disk;
            demo.m_disk_name = scan.m_name;
        }
    }
    if (demo.m_disk == kNoDevice) {
        log::warn("io-demo: no partitioned development disk (\"%s\" in sector 0; make part-disk "
                  "and make run-part-disk): the disk parts are skipped",
                  kDiskSignature);
        return;
    }
    const io::DeviceInfo disk = info_of(demo.m_disk);
    demo.m_writable = (disk.m_capabilities & block::kCapabilityWrite) != 0;
    log::info("io-demo:   the development disk is %s (%u sectors, %s)", demo.m_disk_name.view(),
              disk.m_geometry.m_sector_count, demo.m_writable ? "writable" : "read-only");
}

// ---- 2. MBR detection and 3. partition enumeration ------------------------------------

bool expect_entry(Demo& demo, uint32_t slot, uint8_t type, uint64_t start, uint64_t count,
                  bool bootable, PartitionState state, PartitionInfo& out) {
    size_t index = 0;
    DiskScan scan;
    while (scanned_disk_at(index, scan) && scan.m_disk != demo.m_disk) {
        ++index;
    }
    const bool found = partition_entry(index, slot, out);
    const mbr::Entry& entry = out.m_entry;
    const bool ok = found && entry.m_slot == slot && entry.m_type == type &&
                    entry.m_start == start && entry.m_count == count &&
                    entry.bootable() == bootable && out.m_state == state;
    check(demo, ok, "entry %u: type 0x%02X (%s), sectors %u-%u%s: %s", slot, entry.m_type,
          mbr::type_name(entry.m_type), entry.m_start, entry.end() - (entry.m_count != 0 ? 1 : 0),
          entry.bootable() ? ", bootable" : "", partition_state_name(out.m_state));
    return ok;
}

void part_mbr(Demo& demo) {
    log::info("io-demo: 2. MBR detection");
    DiskScan scan;
    const bool scanned = find_scan(demo.m_disk, scan);
    check(demo, scanned && scan.m_read.ok(), "%s was scanned at boot; sector 0 read",
          demo.m_disk_name.view());
    check(demo, scan.m_kind == mbr::TableKind::kMbr, "boot signature 0x55AA: %s",
          mbr::table_kind_name(scan.m_kind));
    check(demo, scan.m_disk_signature == kMbrSignature, "disk signature 0x%08X",
          scan.m_disk_signature);
    check(demo, scan.m_entries == 3 && scan.m_registered == 2,
          "%u non-empty entries, %u partitions registered", scan.m_entries, scan.m_registered);
    PartitionInfo entry;
    if (expect_entry(demo, 1, mbr::kTypeFat32Lba, kP1Start, kP1Sectors, true,
                     PartitionState::kRegistered, entry)) {
        demo.m_p1 = entry.m_id;
    }
    if (expect_entry(demo, 2, mbr::kTypeLinux, kP2Start, kP2Sectors, false,
                     PartitionState::kRegistered, entry)) {
        demo.m_p2 = entry.m_id;
    }
    static_cast<void>(expect_entry(demo, 3, mbr::kTypeExtendedChs, kExtendedStart,
                                   kExtendedSectors, false, PartitionState::kExtended, entry));
    static_cast<void>(expect_entry(demo, 4, mbr::kTypeEmpty, 0, 0, false, PartitionState::kEmpty,
                                   entry));

    log::info("io-demo: 3. partition enumeration");
    const DeviceId ids[2] = {demo.m_p1, demo.m_p2};
    const uint64_t starts[2] = {kP1Start, kP2Start};
    const uint64_t counts[2] = {kP1Sectors, kP2Sectors};
    for (size_t i = 0; i < 2; ++i) {
        if (ids[i] == kNoDevice) {
            check(demo, false, "partition %u registered", i + 1);
            continue;
        }
        const io::DeviceInfo info = info_of(ids[i]);
        PartitionInfo owner;
        DeviceName expected_name;
        expected_name.format("%sp%u", demo.m_disk_name.view(), i + 1);
        check(demo,
              info.is_partition() && info.m_disk == demo.m_disk && info.m_disk_start == starts[i] &&
                  info.m_geometry.m_sector_count == counts[i] &&
                  info.m_name.view() == expected_name.view() &&
                  partition_of(ids[i], owner) && owner.m_entry.m_slot == i + 1,
              "%s (device %u): parent %s, %u sectors from %u, model \"%s\"", info.m_name.view(),
              info.m_id, info.m_disk_name.view(), info.m_geometry.m_sector_count,
              info.m_disk_start, info.m_model);
    }
    if (const io::DeviceInfo p2 = info_of(demo.m_p2); demo.m_p2 != kNoDevice) {
        log::info("io-demo:   %s keeps %s open: %u users", p2.m_name.view(),
                  demo.m_disk_name.view(), users_of(demo.m_disk));
    }
}

// ---- 4. Partition-relative reads --------------------------------------------------------

void part_relative_reads(Demo& demo) {
    log::info("io-demo: 4. partition-relative reads");
    uint8_t via_partition[kSector] = {};
    uint8_t via_disk[kSector] = {};
    struct Probe {
        DeviceId m_id;
        uint64_t m_lba;
        uint64_t m_disk_lba;
        StringView m_text;
    };
    const Probe probes[] = {
        {demo.m_p1, 0, kP1Start, kP1First},
        {demo.m_p1, kP1Sectors - 1, kP1Start + kP1Sectors - 1, kP1Last},
        {demo.m_p2, 0, kP2Start, kP2First},
        {demo.m_p2, kP2Sectors - 1, kP2Start + kP2Sectors - 1, kP2Last},
    };
    for (const Probe& probe : probes) {
        const bool read = io::read_sectors(probe.m_id, probe.m_lba, 1, via_partition).ok() &&
                          io::read_sectors(demo.m_disk, probe.m_disk_lba, 1, via_disk).ok();
        check(demo,
              read && same(Span<const uint8_t>{via_partition}, Span<const uint8_t>{via_disk}) &&
                  starts_with(Span<const uint8_t>{via_partition}, probe.m_text),
              "%s sector %u = %s sector %u: \"%s\"", info_of(probe.m_id).m_name.view(),
              probe.m_lba, demo.m_disk_name.view(), probe.m_disk_lba, probe.m_text);
    }
    // Bytes 9-21 of p1's first sector: "PART p1 FIRST".
    uint8_t part[13] = {};
    const io::Result bytes = io::read_bytes(demo.m_p1, 9, Span<uint8_t>{part});
    uint8_t disk_part[13] = {};
    const io::Result disk_bytes =
        io::read_bytes(demo.m_disk, kP1Start * kSector + 9, Span<uint8_t>{disk_part});
    check(demo,
          bytes.ok() && disk_bytes.ok() && bytes.m_done == 13 &&
              same(Span<const uint8_t>{part}, Span<const uint8_t>{disk_part}) &&
              starts_with(Span<const uint8_t>{part}, "PART p1 FIRST"),
          "13 bytes at byte 9 of the partition = byte %u of the disk", kP1Start * kSector + 9);
}

// ---- 5. Multi-sector reads, 6. writes, persistence -------------------------------------

void part_multi_sector(Demo& demo) {
    log::info("io-demo: 5. multi-sector reads");
    const io::DeviceInfo before = info_of(demo.m_p1);
    const io::Result read = io::read_sectors(demo.m_p1, 0, kRunSectors, demo.m_a);
    const io::DeviceInfo after = info_of(demo.m_p1);
    check(demo, read.ok() && read.m_done == kRunSectors,
          "%u sectors of p1 in one call: %u read", kRunSectors, read.m_done);
    check(demo, after.m_counters.m_requests - before.m_counters.m_requests == 3,
          "split into %u block requests (at most %u sectors each)",
          after.m_counters.m_requests - before.m_counters.m_requests, block::kMaxRequestSectors);
    const io::Result direct = io::read_sectors(demo.m_disk, kP1Start, kRunSectors, demo.m_b);
    check(demo, direct.ok() && same(view(demo.m_a), view(demo.m_b)),
          "the same as %s sectors %u-%u", demo.m_disk_name.view(), kP1Start,
          kP1Start + kRunSectors - 1);
    // Unaligned: a byte range over 290 sectors' worth, from the middle of sector 3.
    const Span<uint8_t> window = demo.m_b.subspan(0, 290 * kSector);
    const io::Result unaligned = io::read_bytes(demo.m_p1, 3 * kSector + 77, window);
    check(demo,
          unaligned.ok() && unaligned.m_done == window.size() &&
              same(view(window), view(demo.m_a.subspan(3 * kSector + 77, window.size()))),
          "%u bytes from byte %u (a partial head, whole sectors, a partial tail)",
          window.size(), 3 * kSector + 77);

    if (!demo.m_writable) {
        log::warn("io-demo: the disk is read-only: parts 6 and 7 write nothing");
        return;
    }
    log::info("io-demo: 6. multi-sector writes");
    // The record of the previous run, and its pattern, which must still be there.
    uint8_t record[kSector] = {};
    uint32_t run = 1;
    if (io::read_sectors(demo.m_p2, kRecordLba, 1, Span<uint8_t>{record}).ok() &&
        starts_with(Span<const uint8_t>{record}, kRecordMagic)) {
        const uint32_t previous = read_le32(Span<const uint8_t>{record}, kRecordRun);
        const uint32_t seed = read_le32(Span<const uint8_t>{record}, kRecordSeed);
        fill_pattern(demo.m_b, seed);
        const io::Result old = io::read_sectors(demo.m_p2, kPatternLba, kRunSectors, demo.m_a);
        check(demo, old.ok() && same(view(demo.m_a), view(demo.m_b)),
              "run %u's %u-sector pattern (seed 0x%08X) is still on the disk", previous,
              kRunSectors, seed);
        run = previous + 1;
    } else {
        log::info("io-demo:   no record in p2 sector %u: the first run on this disk", kRecordLba);
    }
    const auto seed = static_cast<uint32_t>(timer::uptime_ms() * 2654435761u + run);
    fill_pattern(demo.m_a, seed);
    const io::DeviceInfo before_write = info_of(demo.m_p2);
    const io::Result write = io::write_sectors(demo.m_p2, kPatternLba, kRunSectors, view(demo.m_a));
    const io::DeviceInfo after_write = info_of(demo.m_p2);
    check(demo, write.ok() && write.m_done == kRunSectors,
          "run %u: %u sectors written to p2 sectors %u-%u in one call (%u requests)", run,
          kRunSectors, kPatternLba, kPatternLba + kRunSectors - 1,
          after_write.m_counters.m_requests - before_write.m_counters.m_requests);
    const io::Result back = io::read_sectors(demo.m_p2, kPatternLba, kRunSectors, demo.m_b);
    check(demo, back.ok() && same(view(demo.m_a), view(demo.m_b)), "read back through p2");
    const io::Result raw =
        io::read_sectors(demo.m_disk, kP2Start + kPatternLba, kRunSectors, demo.m_b);
    check(demo, raw.ok() && same(view(demo.m_a), view(demo.m_b)),
          "read back through %s at sectors %u-%u", demo.m_disk_name.view(),
          kP2Start + kPatternLba, kP2Start + kPatternLba + kRunSectors - 1);
    fill_bytes(record, 0, sizeof(record));
    memcpy(record, kRecordMagic.data(), kRecordMagic.size());
    mbr::write_le32(Span<uint8_t>{record}, kRecordRun, run);
    mbr::write_le32(Span<uint8_t>{record}, kRecordSeed, seed);
    check(demo, io::write_sectors(demo.m_p2, kRecordLba, 1, Span<const uint8_t>{record}).ok(),
          "record of run %u written to p2 sector %u", run, kRecordLba);
    const io::Result flushed = io::flush(demo.m_p2);
    check(demo, flushed.ok() && info_of(demo.m_p2).m_counters.m_flushes >= 1,
          "flush through p2 (FLUSH CACHE on %s)", demo.m_disk_name.view());
}

// ---- 7. Byte ranges ----------------------------------------------------------------------

void part_bytes(Demo& demo) {
    log::info("io-demo: 7. byte-range reads and writes");
    // Background in p2 sectors 499-504, then 1500 bytes from byte 100 of sector
    // 500: a 412-byte head, two whole sectors, a 64-byte tail.
    constexpr size_t kArea = 6 * kSector;
    constexpr uint64_t kOffset = (kBytesLba + 1) * kSector + 100;
    constexpr size_t kLength = 1500;
    const Span<uint8_t> background = demo.m_a.subspan(0, kArea);
    fill_bytes(background.data(), 0x5A, kArea);
    check(demo, io::write_sectors(demo.m_p2, kBytesLba, 6, view(background)).ok(),
          "background in p2 sectors %u-%u", kBytesLba, kBytesLba + 5);
    const Span<uint8_t> data = demo.m_b.subspan(0, kLength);
    fill_pattern(data, 0xB17E5);
    const io::DeviceInfo before = info_of(demo.m_p2);
    const io::Result write = io::write_bytes(demo.m_p2, kOffset, view(data));
    const io::DeviceInfo after = info_of(demo.m_p2);
    check(demo, write.ok() && write.m_done == kLength,
          "%u bytes written at byte %u (sector %u + 100)", kLength, kOffset, kBytesLba + 1);
    check(demo, after.m_counters.m_partial_writes - before.m_counters.m_partial_writes == 2,
          "head and tail by read-modify-write: %u partial sectors",
          after.m_counters.m_partial_writes - before.m_counters.m_partial_writes);
    // Expected: the background with the bytes in place.
    memcpy(background.data() + (kOffset - kBytesLba * kSector), data.data(), kLength);
    const Span<uint8_t> area = demo.m_b.subspan(kLength, kArea);
    const io::Result area_read = io::read_sectors(demo.m_p2, kBytesLba, 6, area);
    check(demo, area_read.ok() && same(view(area), view(background)),
          "sectors %u-%u: the bytes in place, every byte around them unchanged", kBytesLba,
          kBytesLba + 5);
    uint8_t span3[3] = {};
    const io::Result crossing =
        io::read_bytes(demo.m_p2, (kBytesLba + 3) * kSector - 1, Span<uint8_t>{span3});
    const size_t at = (kBytesLba + 3) * kSector - 1 - kBytesLba * kSector;
    check(demo, crossing.ok() && span3[0] == background[at] && span3[1] == background[at + 1] &&
                    span3[2] == background[at + 2],
          "3 bytes across the boundary of sectors %u and %u", kBytesLba + 2, kBytesLba + 3);
    const Span<uint8_t> again = demo.m_b.subspan(kLength + kArea, kLength);
    const io::Result reread = io::read_bytes(demo.m_p2, kOffset, again);
    check(demo, reread.ok() && same(view(again), view(data)), "the %u bytes read back", kLength);

    // A few bytes inside one sector.
    uint8_t sector[kSector] = {};
    fill_bytes(sector, 0x11, sizeof(sector));
    const uint8_t five[5] = {'V', 'A', 'L', 'K', '!'};
    const bool small =
        io::write_sectors(demo.m_p2, kSmallLba, 1, Span<const uint8_t>{sector}).ok() &&
        io::write_bytes(demo.m_p2, kSmallLba * kSector + 10, Span<const uint8_t>{five}).ok() &&
        io::read_sectors(demo.m_p2, kSmallLba, 1, Span<uint8_t>{sector}).ok();
    check(demo,
          small && all(Span<const uint8_t>{sector, 10}, 0x11) &&
              memcmp(sector + 10, five, 5) == 0 &&
              all(Span<const uint8_t>{sector + 15, kSector - 15}, 0x11),
          "5 bytes at byte 10 of sector %u; the other 507 unchanged", kSmallLba);

    // The whole disk takes byte ranges too: in the gap before p1.
    const Span<uint8_t> gap = demo.m_a.subspan(0, 1030);
    fill_pattern(gap, 0x6A9);
    const io::Result gap_write = io::write_bytes(demo.m_disk, kGapLba * kSector + 7, view(gap));
    const Span<uint8_t> gap_back = demo.m_b.subspan(0, 1030);
    const io::Result gap_read = io::read_bytes(demo.m_disk, kGapLba * kSector + 7, gap_back);
    check(demo, gap_write.ok() && gap_read.ok() && same(view(gap), view(gap_back)),
          "1030 bytes at byte 7 of %s sector %u (before p1), read back",
          demo.m_disk_name.view(), kGapLba);
}

// ---- 8. Refusals ------------------------------------------------------------------------

void part_refusals(Demo& demo) {
    log::info("io-demo: 8. requests outside the partition, and other refusals");
    const io::DeviceInfo before = info_of(demo.m_p1);
    // Heap buffers: two sectors are over the stack's 512-byte limit.
    uint8_t* const sector = demo.m_b.data();
    fill_bytes(sector, kPoison, 2 * kSector);
    const Span<uint8_t> one{sector, kSector};
    const Span<uint8_t> two{sector, 2 * kSector};
    expect(demo, "p1: sector 32768, one past its end",
           io::read_sectors(demo.m_p1, kP1Sectors, 1, one), io::Status::kOutOfRange);
    expect(demo, "p1: sectors 32767-32768, across its end",
           io::read_sectors(demo.m_p1, kP1Sectors - 1, 2, two), io::Status::kOutOfRange);
    expect(demo, "p1: sector 2^64 - 1 (no overflow)",
           io::read_sectors(demo.m_p1, ~uint64_t{0}, 1, one), io::Status::kOutOfRange);
    expect(demo, "p1: 2 bytes from its last byte",
           io::read_bytes(demo.m_p1, kP1Sectors * kSector - 1, Span<uint8_t>{sector, 2}),
           io::Status::kOutOfRange);
    expect(demo, "p1: 1 byte at offset 2^64 - 1",
           io::read_bytes(demo.m_p1, ~uint64_t{0}, Span<uint8_t>{sector, 1}),
           io::Status::kOutOfRange);
    expect(demo, "p1: zero sectors", io::read_sectors(demo.m_p1, 0, 0, one),
           io::Status::kZeroLength);
    expect(demo, "p1: 8193 sectors (4 MiB + 512 bytes) in one call",
           io::read_sectors(demo.m_p1, 0, 8193, one), io::Status::kTooLarge);
    expect(demo, "p1: 2 sectors into a 1-sector buffer", io::read_sectors(demo.m_p1, 0, 2, one),
           io::Status::kBadBufferSize);
    expect(demo, "p1: a null buffer",
           io::read_sectors(demo.m_p1, 0, 1, Span<uint8_t>{nullptr, kSector}),
           io::Status::kBadBuffer);
    check(demo, all(view(two), kPoison), "no refused read touched the buffer");
    const io::DeviceInfo after = info_of(demo.m_p1);
    check(demo, after.m_counters.m_refused - before.m_counters.m_refused == 9 &&
                    after.m_block.m_reads == before.m_block.m_reads,
          "p1 counted 9 refusals; none reached the block layer");
    check(demo, after.m_last_error.m_status == io::Status::kBadBuffer,
          "p1's last error: %s", io::status_name(after.m_last_error.m_status));
    expect(demo, "device id 99999", io::read_sectors(99999, 0, 1, one), io::Status::kNotFound);

    // The block layer refuses the same at the partition object itself.
    block::BlockDevice* device = nullptr;
    if (open(demo.m_p1, device) == Status::kOk) {
        const block::Status past = device->read(kP1Sectors, 1, one);
        const block::Status across = device->read(kP1Sectors - 1, 2, two);
        check(demo, past == block::Status::kOutOfRange && across == block::Status::kOutOfRange,
              "p1's block device itself: %s, %s (its geometry is the partition)",
              block::status_name(past), block::status_name(across));
        close(demo.m_p1);
    }

    if (!demo.m_writable) {
        return;
    }
    // Writes past p2's end must leave the next sectors alone: the EBR at
    // sector 51200 and p2's own marked last sector.
    const Span<uint8_t> ebr_before = demo.m_a.subspan(0, kSector);
    const Span<uint8_t> ebr_after = demo.m_a.subspan(kSector, kSector);
    const Span<uint8_t> last_before = demo.m_a.subspan(2 * kSector, kSector);
    const Span<uint8_t> last_after = demo.m_a.subspan(3 * kSector, kSector);
    const bool saved =
        io::read_sectors(demo.m_disk, kExtendedStart, 1, ebr_before).ok() &&
        io::read_sectors(demo.m_p2, kP2Sectors - 1, 1, last_before).ok();
    fill_bytes(sector, 0xC3, 2 * kSector);
    expect(demo, "p2: write sector 16384 (the disk's 51200, the EBR)",
           io::write_sectors(demo.m_p2, kP2Sectors, 1, Span<const uint8_t>{sector, kSector}),
           io::Status::kOutOfRange);
    expect(demo, "p2: write sectors 16383-16384",
           io::write_sectors(demo.m_p2, kP2Sectors - 1, 2,
                             Span<const uint8_t>{sector, 2 * kSector}),
           io::Status::kOutOfRange);
    expect(demo, "p2: write 8 bytes from 4 before its end",
           io::write_bytes(demo.m_p2, kP2Sectors * kSector - 4, Span<const uint8_t>{sector, 8}),
           io::Status::kOutOfRange);
    const bool reread =
        io::read_sectors(demo.m_disk, kExtendedStart, 1, ebr_after).ok() &&
        io::read_sectors(demo.m_p2, kP2Sectors - 1, 1, last_after).ok();
    check(demo,
          saved && reread && same(view(ebr_before), view(ebr_after)) &&
              same(view(last_before), view(last_after)) &&
              ebr_after[510] == 0x55 && ebr_after[511] == 0xAA &&
              starts_with(view(last_after), kP2Last),
          "the EBR (0x55AA) and p2's last sector (\"%s\") are unchanged", kP2Last);
}

// ---- 9. Locking --------------------------------------------------------------------------

void part_locking(Demo& demo) {
    log::info("io-demo: 9. one lock per disk, shared by its partitions");
    Worker& first = g_workers[0];
    Worker& second = g_workers[1];
    {
        io::DeviceGuard guard;
        check(demo, guard.acquire(demo.m_p2) == io::Status::kOk,
              "a DeviceGuard on p2 holds %s", demo.m_disk_name.view());
        const uint64_t waits_before = info_of(demo.m_disk).m_lock.m_waits;
        check(demo, start_worker(first, "io-reader", &task_read_sector, demo.m_p1, 0),
              "a thread reads p1 sector 0 meanwhile");
        sched::sleep_ms(300);
        check(demo, !done(first), "after 300 ms it still waits: p1 is on the same disk");
        uint8_t bytes[4] = {'L', 'O', 'C', 'K'};
        const io::Result nested =
            io::write_bytes(demo.m_p2, kGuardLba * kSector, Span<const uint8_t>{bytes});
        check(demo, nested.ok(), "the guard's own thread writes p2 meanwhile (the lock nests)");
        const uint64_t released = timer::uptime_ms();
        guard.release();
        const bool finished = wait_done(first, 5000);
        check(demo,
              finished && first.m_status == io::Status::kOk && first.m_finished_ms >= released &&
                  starts_with(Span<const uint8_t>{first.m_sector}, kP1First),
              "released: the read finished %u ms after it began, with p1's first sector",
              first.m_finished_ms - first.m_started_ms);
        check(demo, info_of(demo.m_disk).m_lock.m_waits > waits_before,
              "the disk's lock counted the wait");
    }

    log::info("io-demo:   a wait gives up: lock timeout");
    {
        io::DeviceGuard guard;
        const io::Status held = guard.acquire(demo.m_disk);
        check(demo, held == io::Status::kOk &&
                        start_worker(second, "io-impatient", &task_short_guard, demo.m_p1, 150),
              "%s held; a thread asks for p1 with a 150 ms timeout", demo.m_disk_name.view());
        const bool finished = wait_done(second, 3000);
        const uint64_t waited = second.m_finished_ms - second.m_started_ms;
        check(demo,
              finished && second.m_status == io::Status::kLockTimeout && waited >= 150 &&
                  waited < 1000,
              "it gave up after %u ms: %s", waited, io::status_name(second.m_status));
    }
    check(demo, info_of(demo.m_p1).m_counters.m_lock_timeouts >= 1,
          "p1 counted the lock timeout");

    log::info("io-demo:   a thread ends holding the lock: takeover");
    const uint64_t takeovers = info_of(demo.m_disk).m_lock.m_takeovers;
    const uint32_t users = users_of(demo.m_p2);
    const bool exited = start_worker(first, "io-quitter", &task_guard_and_exit, demo.m_p2, 0) &&
                        wait_done(first, 5000);
    sched::sleep_ms(50);
    check(demo, exited && first.m_status == io::Status::kOk && users_of(demo.m_p2) == users + 1,
          "a thread took a guard on p2 and ended without releasing it");
    const uint64_t start = timer::uptime_ms();
    uint8_t sector[kSector] = {};
    const io::Result after = io::read_sectors(demo.m_p1, 0, 1, Span<uint8_t>{sector});
    check(demo,
          after.ok() && info_of(demo.m_disk).m_lock.m_takeovers == takeovers + 1 &&
              users_of(demo.m_p2) == users,
          "the next read took the lock over in %u ms; the guard's hold on p2 was closed",
          timer::uptime_ms() - start);

    if (!demo.m_writable) {
        return;
    }
    log::info("io-demo:   two threads, one sector: %u read-modify-writes each", kSharedBytes);
    uint8_t zeros[kSector] = {};
    check(demo, io::write_sectors(demo.m_p2, kSharedLba, 1, Span<const uint8_t>{zeros}).ok(),
          "p2 sector %u cleared", kSharedLba);
    const uint64_t waits = info_of(demo.m_disk).m_lock.m_waits;
    const bool started = start_worker(first, "io-rmw-a", &task_shared_bytes, demo.m_p2, 0) &&
                         start_worker(second, "io-rmw-b", &task_shared_bytes, demo.m_p2,
                                      kSharedBytes);
    const bool finished = wait_done(first, kWorkerTimeoutMs) && wait_done(second, kWorkerTimeoutMs);
    uint8_t sector_after[kSector] = {};
    const bool read = io::read_sectors(demo.m_p2, kSharedLba, 1, Span<uint8_t>{sector_after}).ok();
    bool intact = read;
    for (uint32_t i = 0; i < kSector; ++i) {
        intact = intact && sector_after[i] == shared_value(i);
    }
    check(demo, started && finished && first.m_ok == kSharedBytes && second.m_ok == kSharedBytes,
          "both threads finished: %u and %u writes", first.m_ok, second.m_ok);
    check(demo, intact, "all 512 bytes are there: no write lost (%u lock waits meanwhile)",
          info_of(demo.m_disk).m_lock.m_waits - waits);
}

// ---- 10. Failed requests -----------------------------------------------------------------

// A RAM-backed device whose sector kBadLba fails every request.
class FaultDisk final : public block::BlockDevice {
public:
    constexpr FaultDisk() = default;

    void attach(Span<uint8_t> storage, uint64_t bad) {
        m_storage = storage;
        m_bad = bad;
    }

private:
    block::Status do_init(block::Info& info) override {
        if (m_storage.size() < kSector) {
            return block::Status::kBadGeometry;
        }
        info.m_kind = block::Kind::kRam;
        info.m_model = "fault-injection RAM disk";
        info.m_geometry = block::Geometry{.m_sector_size = kSector,
                                          .m_sector_count = m_storage.size() / kSector};
        info.m_capabilities = block::kCapabilityRead | block::kCapabilityWrite;
        return block::Status::kOk;
    }
    block::Status do_read(uint64_t lba, uint32_t count, Span<uint8_t> buffer) override {
        if (m_bad >= lba && m_bad - lba < count) {
            return block::Status::kIoError;
        }
        memcpy(buffer.data(), m_storage.data() + lba * kSector, size_t{count} * kSector);
        return block::Status::kOk;
    }
    block::Status do_write(uint64_t lba, uint32_t count, Span<const uint8_t> data) override {
        if (m_bad >= lba && m_bad - lba < count) {
            return block::Status::kIoError;
        }
        memcpy(m_storage.data() + lba * kSector, data.data(), size_t{count} * kSector);
        return block::Status::kOk;
    }

    Span<uint8_t> m_storage;
    uint64_t m_bad = 0;
};

constinit FaultDisk g_fault_disk;

void part_failures(Demo& demo) {
    log::info("io-demo: 10. a device that fails: errors reported, the lock released");
    constexpr uint64_t kSectors = 512;
    constexpr uint64_t kBad = 400;
    void* memory = heap::kmalloc(kSectors * kSector, 16);
    if (memory == nullptr) {
        check(demo, false, "memory for the fault-injection disk");
        return;
    }
    fill_bytes(static_cast<uint8_t*>(memory), 0, kSectors * kSector);
    g_fault_disk.attach(Span<uint8_t>{static_cast<uint8_t*>(memory), kSectors * kSector}, kBad);
    DeviceId id = kNoDevice;
    block::Status device_status = block::Status::kOk;
    const Status registered = register_device(g_fault_disk, "fault0", id, device_status);
    check(demo, registered == Status::kOk, "fault0 registered under its own name: %s",
          status_name(registered));
    if (registered != Status::kOk) {
        heap::kfree(memory);
        return;
    }
    // 250 sectors from 200: requests 200-327 (written), 328-449 (holds 400: fails).
    const Span<uint8_t> data = demo.m_a.subspan(0, 250 * kSector);
    fill_pattern(data, 0xFA17);
    const io::Result write = io::write_sectors(id, 200, 250, view(data));
    check(demo,
          write.m_status == io::Status::kDeviceError && write.m_device == block::Status::kIoError &&
              write.m_lba == 328 && write.m_done == 128,
          "250 sectors from 200: %s (%s) in the request at sector %u, after %u sectors",
          io::status_name(write.m_status), block::status_name(write.m_device), write.m_lba,
          write.m_done);
    const io::Result before = io::read_sectors(id, 200, 128, demo.m_b.subspan(0, 128 * kSector));
    check(demo, before.ok() && same(view(demo.m_b.subspan(0, 128 * kSector)),
                                    view(data.subspan(0, 128 * kSector))),
          "the 128 sectors before the failure were written");
    uint8_t bytes[100] = {};
    const io::Result partial = io::read_bytes(id, 399 * kSector + 500, Span<uint8_t>{bytes});
    check(demo, partial.m_status == io::Status::kDeviceError && partial.m_lba == kBad &&
                    partial.m_done == 12,
          "100 bytes from byte 500 of sector 399: failed at sector %u after %u bytes",
          partial.m_lba, partial.m_done);
    const uint8_t one = 1;
    const io::Result rmw = io::write_bytes(id, kBad * kSector + 3, Span<const uint8_t>{&one, 1});
    check(demo, rmw.m_status == io::Status::kDeviceError && rmw.m_done == 0,
          "a byte write into sector %u: its read-modify-write fails, nothing written", kBad);
    {
        io::DeviceGuard guard;
        check(demo, guard.acquire(id, 0) == io::Status::kOk,
              "after the failures the lock is free (taken at once, timeout 0)");
    }
    const io::DeviceInfo info = info_of(id);
    check(demo, info.m_counters.m_errors == 3 && info.m_last_error.m_lba == kBad &&
                    info.m_last_error.m_status == io::Status::kDeviceError,
          "fault0 counted 3 failed calls; the last error names sector %u", info.m_last_error.m_lba);
    const Status gone = unregister_device(id);
    check(demo, gone == Status::kOk, "fault0 unregisters: no call left it open (%s)",
          status_name(gone));
    if (gone == Status::kOk) {
        heap::kfree(memory);
    }
}

// ---- 11. RAM disks: partitions on another driver ---------------------------------------

void write_table(DeviceId disk, uint32_t sector_size, uint8_t first_status, uint8_t gpt) {
    uint8_t mbr_sector[mbr::kSectorBytes] = {};
    const Span<uint8_t> table{mbr_sector};
    const char text[] = "VALKRYIE io-demo RAM disk";
    memcpy(mbr_sector, text, sizeof(text) - 1);
    if (gpt != 0) {
        mbr::write_entry(table, 1, mbr::kStatusInactive, mbr::kTypeGptProtective, 1, 0xFFFFFFFF);
    } else if (sector_size == kSector) {
        mbr::write_entry(table, 1, first_status, mbr::kTypeLinux, 63, 1985);
        mbr::write_entry(table, 2, mbr::kStatusInactive, 0x0B, 2048, 4000);
        mbr::write_entry(table, 3, mbr::kStatusInactive, mbr::kTypeExtendedLba, 6048, 1000);
        mbr::write_entry(table, 4, mbr::kStatusInactive, mbr::kTypeLinux, 7000, 1000);
    } else {
        mbr::write_entry(table, 1, mbr::kStatusBootable, mbr::kTypeLinux, 16, 256);
    }
    mbr::write_signatures(table, 0x52414D30);  // "0MAR"
    static_cast<void>(io::write_bytes(disk, 0, Span<const uint8_t>{mbr_sector}));
}

void part_ram_disks(Demo& demo) {
    log::info("io-demo: 11. RAM disks: an MBR on another driver");
    DeviceId ram = kNoDevice;
    block::Status device_status = block::Status::kOk;
    const Status created = create_ram_disk(4 << 20, kSector, ram, device_status);
    check(demo, created == Status::kOk, "a 4 MiB RAM disk: %s", status_name(created));
    if (created != Status::kOk) {
        return;
    }
    const io::DeviceInfo disk = info_of(ram);
    write_table(ram, kSector, mbr::kStatusBootable, 0);
    uint8_t marker[kSector] = {};
    memcpy(marker, "RAM p1 FIRST", 12);
    check(demo, io::write_sectors(ram, 63, 1, Span<const uint8_t>{marker}).ok(),
          "%s: an MBR (63+1985, 2048+4000, extended 6048+1000, 7000+1000 overlapping) and "
          "sector 63 marked",
          disk.m_name.view());
    DiskScan scan;
    const Status scanned = storage::scan(ram, scan);
    check(demo, scanned == Status::kOk && scan.m_kind == mbr::TableKind::kMbr &&
                    scan.m_entries == 4 && scan.m_registered == 2,
          "scan: %s, %u entries, %u partitions registered", mbr::table_kind_name(scan.m_kind),
          scan.m_entries, scan.m_registered);
    DeviceName p1_name;
    p1_name.format("%sp1", disk.m_name.view());
    DeviceName p2_name;
    p2_name.format("%sp2", disk.m_name.view());
    DeviceId p1 = kNoDevice;
    DeviceId p2 = kNoDevice;
    static_cast<void>(io::find(p1_name.view(), p1));
    static_cast<void>(io::find(p2_name.view(), p2));
    size_t index = 0;
    DiskScan listed;
    while (scanned_disk_at(index, listed) && listed.m_disk != ram) {
        ++index;
    }
    PartitionInfo third;
    PartitionInfo fourth;
    check(demo, partition_entry(index, 3, third) && third.m_state == PartitionState::kExtended &&
                    partition_entry(index, 4, fourth) &&
                    fourth.m_state == PartitionState::kRejected &&
                    fourth.m_entry.m_check == mbr::EntryCheck::kOverlaps,
          "entry 3 recorded as extended; entry 4 %s",
          mbr::entry_check_name(fourth.m_entry.m_check));
    uint8_t sector[kSector] = {};
    check(demo, io::read_sectors(p1, 0, 1, Span<uint8_t>{sector}).ok() &&
                    starts_with(Span<const uint8_t>{sector}, "RAM p1 FIRST"),
          "%s sector 0 is %s sector 63", p1_name.view(), disk.m_name.view());
    check(demo, io::write_sectors(p2, 3999, 1, Span<const uint8_t>{sector}).ok(),
          "%s: its last sector (3999) written", p2_name.view());
    lib::FixedString<48> past_end;
    past_end.format("%s: sector 4000", p2_name.view());
    expect(demo, past_end.view(), io::write_sectors(p2, 4000, 1, Span<const uint8_t>{sector}),
           io::Status::kOutOfRange);
    DiskScan nested;
    check(demo, storage::scan(p1, nested) == Status::kInvalidArgument,
          "a partition is not scanned for partitions");
    const Status busy = destroy_ram_disk(ram);
    check(demo, busy == Status::kBusy, "destroying the disk under its partitions: %s",
          status_name(busy));
    const Status removed = remove_partitions(ram);
    DeviceEntry entry;
    check(demo, removed == Status::kOk && lookup(p1, entry) == Status::kNotFound &&
                    lookup(p2, entry) == Status::kNotFound,
          "remove_partitions(): %s and %s unregistered", p1_name.view(), p2_name.view());

    // Tables that are not MBR tables register nothing. Each scan runs before
    // its check: the order in which a call's arguments are evaluated is
    // unspecified, so a scan inside check()'s condition could run after the
    // label read scan.m_kind (GCC did that: each label named the previous kind).
    write_table(ram, kSector, 0x29, 0);
    Status rescanned = storage::scan(ram, scan);
    check(demo, rescanned == Status::kOk && scan.m_kind == mbr::TableKind::kNotPartitioned &&
                    scan.m_registered == 0,
          "status byte 0x29: %s", mbr::table_kind_name(scan.m_kind));
    write_table(ram, kSector, 0, 1);
    rescanned = storage::scan(ram, scan);
    check(demo, rescanned == Status::kOk && scan.m_kind == mbr::TableKind::kGptProtective &&
                    scan.m_registered == 0,
          "type 0xEE: %s", mbr::table_kind_name(scan.m_kind));
    fill_bytes(sector, 0, sizeof(sector));
    static_cast<void>(io::write_sectors(ram, 0, 1, Span<const uint8_t>{sector}));
    rescanned = storage::scan(ram, scan);
    check(demo, rescanned == Status::kOk && scan.m_kind == mbr::TableKind::kNone,
          "a zeroed sector 0: %s", mbr::table_kind_name(scan.m_kind));
    const Status destroyed = destroy_ram_disk(ram);
    check(demo, destroyed == Status::kOk, "%s destroyed: %s", disk.m_name.view(),
          status_name(destroyed));

    // 4096-byte sectors: the table counts in them.
    DeviceId big = kNoDevice;
    const Status created_4k = create_ram_disk(4 << 20, 4096, big, device_status);
    if (created_4k != Status::kOk) {
        check(demo, false, "a RAM disk with 4096-byte sectors: %s", status_name(created_4k));
        return;
    }
    const io::DeviceInfo big_disk = info_of(big);
    write_table(big, 4096, mbr::kStatusBootable, 0);
    const Status scanned_4k = storage::scan(big, scan);
    DeviceName big_p1_name;
    big_p1_name.format("%sp1", big_disk.m_name.view());
    DeviceId big_p1 = kNoDevice;
    static_cast<void>(io::find(big_p1_name.view(), big_p1));
    const io::DeviceInfo big_p1_info = info_of(big_p1);
    check(demo, scanned_4k == Status::kOk && scan.m_registered == 1 &&
                    big_p1_info.m_geometry.m_sector_size == 4096 &&
                    big_p1_info.m_geometry.m_sector_count == 256 && big_p1_info.m_disk_start == 16,
          "%s: 256 sectors of 4096 bytes from sector 16 of %s", big_p1_name.view(),
          big_disk.m_name.view());
    const Span<uint8_t> data = demo.m_a.subspan(0, 200);
    fill_pattern(data, 0x4096);
    const Span<uint8_t> back = demo.m_b.subspan(0, 200);
    const bool across = io::write_bytes(big_p1, 3 * 4096 + 4000, view(data)).ok() &&
                        io::read_bytes(big, (16 + 3) * 4096 + 4000, back).ok();
    check(demo, across && same(view(data), view(back)),
          "200 bytes across its sectors 3-4, read back from the disk at sector 19");
    check(demo, remove_partitions(big) == Status::kOk && destroy_ram_disk(big) == Status::kOk,
          "partitions removed, disk destroyed");
}

// ---- 12. The ATA disks beneath ----------------------------------------------------------

void part_ata(Demo& demo) {
    log::info("io-demo: 12. the ATA layer beneath");
    if (!ata_started()) {
        log::warn("io-demo: the ATA probe has not run");
        return;
    }
    const ChannelLockStats lock = ata_lock_stats(0);
    const drivers::ata::ChannelStats channel = ata_channel_stats(0);
    check(demo, channel.m_commands > 0 && lock.m_acquired > 0,
          "primary channel: %u commands, its lock taken %u times (%u contended)",
          channel.m_commands, lock.m_acquired, lock.m_contended);
    // The 9.2 development disk, when attached as well: read only.
    const size_t count = io::device_count();
    for (size_t i = 0; i < count; ++i) {
        io::DeviceInfo info;
        if (!io::device_at(i, info) || info.m_kind != block::Kind::kAtaPio ||
            info.m_id == demo.m_disk) {
            continue;
        }
        uint8_t head[32] = {};
        if (!io::read_bytes(info.m_id, 0, Span<uint8_t>{head}).ok() ||
            !starts_with(Span<const uint8_t>{head}, kOldDiskSignature)) {
            continue;
        }
        DiskScan scan;
        const bool found = find_scan(info.m_id, scan);  // before the label reads it
        check(demo, found && scan.m_kind == mbr::TableKind::kNone && scan.m_registered == 0,
              "%s carries the Phase 9.2 disk's header; its scan: %s", info.m_name.view(),
              mbr::table_kind_name(scan.m_kind));
        uint8_t footer[32] = {};
        const uint64_t last = info.m_geometry.m_sector_count - 1;
        check(demo, io::read_bytes(info.m_id, last * kSector, Span<uint8_t>{footer}).ok() &&
                        starts_with(Span<const uint8_t>{footer}, "VALKRYIE-DEV-DISK-END"),
              "%s's last sector (%u) read through the I/O manager", info.m_name.view(), last);
    }
}

void run_demo(void* /*arg*/) {
    log::info("io-demo: storage I/O and partition demonstration (process %u)",
              proc::current_pid());
    Demo demo;
    part_enumeration(demo);
    const size_t bytes = kRunSectors * kSector;
    void* a = heap::kmalloc(bytes, 16);
    void* b = heap::kmalloc(bytes, 16);
    if (a == nullptr || b == nullptr) {
        check(demo, false, "memory for the demonstration's buffers");
    } else {
        demo.m_a = Span<uint8_t>{static_cast<uint8_t*>(a), bytes};
        demo.m_b = Span<uint8_t>{static_cast<uint8_t*>(b), bytes};
        if (demo.m_disk != kNoDevice) {
            part_mbr(demo);
            if (demo.m_p1 != kNoDevice && demo.m_p2 != kNoDevice) {
                part_relative_reads(demo);
                part_multi_sector(demo);
                if (demo.m_writable) {
                    part_bytes(demo);
                }
                part_refusals(demo);
                part_locking(demo);
            }
        }
        part_failures(demo);
        part_ram_disks(demo);
        part_ata(demo);
    }
    heap::kfree(b);
    heap::kfree(a);
    if (demo.m_disk != kNoDevice) {
        const io::DeviceInfo disk = info_of(demo.m_disk);
        log::info("io-demo: %s's lock: taken %u times, %u waits, %u timeouts, %u takeovers",
                  disk.m_name.view(), disk.m_lock.m_acquired, disk.m_lock.m_waits,
                  disk.m_lock.m_timeouts, disk.m_lock.m_takeovers);
    }
    if (demo.m_passed == demo.m_cases) {
        log::info("io-demo: all %u checks passed", demo.m_cases);
    } else {
        log::warn("io-demo: %u of %u checks passed", demo.m_passed, demo.m_cases);
    }
}

}  // namespace

void start_io_demo() {
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    if (const proc::Status status = proc::spawn("io-demo", &run_demo, nullptr, pid, thread);
        status != proc::Status::kOk) {
        log::warn("io-demo: not started: %s", proc::status_name(status));
        return;
    }
    log::info("io-demo: process %u started (\"iodemo\" on the command line)", pid);
}

}  // namespace valk::storage
