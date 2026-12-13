// The block device demonstration runner (ROADMAP 9.1, storage/demos.hpp). It
// uses the subsystem's public interfaces only: the registry, the RAM disk
// factory, BlockDevice and fs::Volume.

#include "storage/demos.hpp"

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "core/log.hpp"
#include "drivers/block_device.hpp"
#include "drivers/ram_disk.hpp"
#include "fs/volume.hpp"
#include "lib/bytes.hpp"
#include "lib/fixed_string.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/frame_bitmap.hpp"
#include "memory/heap.hpp"
#include "memory/layout.hpp"
#include "memory/pmm.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "storage/ram_disks.hpp"
#include "storage/registry.hpp"

namespace valk::storage {

namespace {

namespace block = drivers::block;
using lib::Span;
using lib::StringView;

// ram0: 1 MiB of 512-byte sectors, from the factory.
constexpr uint64_t kDiskBytes = uint64_t{1} << 20;
constexpr uint32_t kDiskSectorSize = 512;
constexpr uint32_t kDiskShift = 9;
constexpr uint64_t kDiskSectors = kDiskBytes >> kDiskShift;
static_assert(block::sector_shift(kDiskSectorSize) == kDiskShift);

// ram1: a read-only RAM disk over an image of two 4096-byte sectors, which the
// demonstration fills first, as a boot loader would have loaded it.
constexpr uint32_t kImageSectorSize = 4096;
constexpr uint32_t kImageShift = 12;
constexpr size_t kImageBytes = 2 * kImageSectorSize;
static_assert(block::sector_shift(kImageSectorSize) == kImageShift);

// The I/O buffer: 4096 bytes (eight 512-byte sectors, one 4096-byte sector)
// between guard bytes that no request may touch.
constexpr size_t kBufferBytes = 4096;
constexpr size_t kGuardBytes = 64;
constexpr size_t kAreaBytes = kGuardBytes + kBufferBytes + kGuardBytes;
constexpr uint8_t kGuardByte = 0xA5;
// What the buffer holds before a request that must be refused.
constexpr uint8_t kPoisonByte = 0xEE;

// Where the demonstration's pattern goes on ram0.
constexpr uint64_t kPatternLba = 100;
constexpr uint32_t kPatternSectors = 8;
static_assert(kPatternSectors << kDiskShift == kBufferBytes);

// A second pattern, written through a volume: 1536 bytes from the middle of
// sector 200, so a partial, a whole and a partial sector.
constexpr uint64_t kVolumeWriteOffset = (uint64_t{200} << kDiskShift) + 256;
constexpr size_t kVolumeWriteBytes = 1536;

// Bytes written across the boundary of sectors 0 and 1.
constexpr StringView kMessage = "VALKRYIE block layer: across a boundary";
constexpr uint64_t kMessageOffset = 500;

// ---- Memory accounting ---------------------------------------------------------

struct MemorySnapshot {
    uint64_t m_free_frames = 0;
    uint64_t m_heap_mapped = 0;
    uint64_t m_heap_blocks = 0;
};

MemorySnapshot snapshot() {
    MemorySnapshot result;
    result.m_free_frames = pmm::stats().m_free_frames;
    const heap::Stats heap_stats = heap::stats();
    result.m_heap_mapped = heap_stats.m_mapped_bytes;
    result.m_heap_blocks = heap_stats.m_allocations;
    return result;
}

// True if nothing stayed behind: every frame that went is a page the heap grew
// by (the heap keeps its pages), and the heap holds as many blocks as before.
bool report_memory(const MemorySnapshot& before, const MemorySnapshot& after) {
    const int64_t frames_taken =
        static_cast<int64_t>(before.m_free_frames) - static_cast<int64_t>(after.m_free_frames);
    const int64_t heap_growth = static_cast<int64_t>((after.m_heap_mapped - before.m_heap_mapped) >>
                                                     mm::kFrameShift);
    const int64_t blocks = static_cast<int64_t>(after.m_heap_blocks) -
                           static_cast<int64_t>(before.m_heap_blocks);
    const bool clean = frames_taken == heap_growth && blocks == 0;
    if (clean) {
        log::info("blk-demo: [ok]   memory: %u free frames before and %u after (heap grew by %d "
                  "pages), %u heap blocks before and after: nothing left behind",
                  before.m_free_frames, after.m_free_frames, heap_growth, after.m_heap_blocks);
    } else {
        log::warn("blk-demo: [FAIL] memory: %u free frames before, %u after (heap grew by %d "
                  "pages), heap blocks %u -> %u: %d frames and %d blocks unaccounted for",
                  before.m_free_frames, after.m_free_frames, heap_growth, before.m_heap_blocks,
                  after.m_heap_blocks, frames_taken - heap_growth, blocks);
    }
    return clean;
}

// ---- Checks --------------------------------------------------------------------

struct Demo {
    size_t m_cases = 0;
    size_t m_passed = 0;
    size_t m_initial_devices = 0;  // registered before the demonstration
    Span<uint8_t> m_area;          // guard, buffer, guard
    Span<uint8_t> m_buffer;        // kBufferBytes inside m_area
    Span<uint8_t> m_scratch;       // one sector of up to kMaxSectorSize: the volumes'
    Span<uint8_t> m_image;         // ram1's storage
    block::RamDisk* m_image_disk = nullptr;
    DeviceId m_ram0 = kNoDevice;
    DeviceId m_ram1 = kNoDevice;
};

void check(Demo& demo, bool ok, StringView what) {
    ++demo.m_cases;
    if (ok) {
        ++demo.m_passed;
        log::info("blk-demo: [ok]   %s", what);
    } else {
        log::warn("blk-demo: [FAIL] %s", what);
    }
}

void expect(Demo& demo, StringView what, block::Status got, block::Status expected) {
    ++demo.m_cases;
    if (got == expected) {
        ++demo.m_passed;
        log::info("blk-demo: [ok]   %s: %s", what, block::status_name(got));
    } else {
        log::warn("blk-demo: [FAIL] %s: %s, expected %s", what, block::status_name(got),
                  block::status_name(expected));
    }
}

void expect(Demo& demo, StringView what, Status got, Status expected) {
    ++demo.m_cases;
    if (got == expected) {
        ++demo.m_passed;
        log::info("blk-demo: [ok]   %s: %s", what, status_name(got));
    } else {
        log::warn("blk-demo: [FAIL] %s: %s, expected %s", what, status_name(got),
                  status_name(expected));
    }
}

// ---- Bytes ---------------------------------------------------------------------

Span<const uint8_t> constant(Span<uint8_t> bytes) {
    return Span<const uint8_t>{bytes.data(), bytes.size()};
}

// The pattern's byte at byte `position` of a disk with 1 << `shift`-byte
// sectors: it differs from sector to sector and within a sector.
uint8_t pattern_at(uint64_t position, uint32_t shift) {
    const uint64_t lba = position >> shift;
    const uint64_t within = position & ((uint64_t{1} << shift) - 1);
    return static_cast<uint8_t>(lba * 29 + within * 7 + (within >> 8) + 0x3C);
}

void fill_pattern(Span<uint8_t> bytes, uint64_t position, uint32_t shift) {
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = pattern_at(position + i, shift);
    }
}

bool has_pattern(Span<uint8_t> bytes, uint64_t position, uint32_t shift) {
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] != pattern_at(position + i, shift)) {
            return false;
        }
    }
    return true;
}

bool all_bytes(Span<uint8_t> bytes, uint8_t value) {
    for (const uint8_t byte : bytes) {
        if (byte != value) {
            return false;
        }
    }
    return true;
}

bool same_bytes(Span<uint8_t> a, Span<const uint8_t> b) {
    return a.size() == b.size() && lib::compare_bytes(a.data(), b.data(), a.size()) == 0;
}

void fill(Span<uint8_t> bytes, uint8_t value) {
    lib::fill_bytes(bytes.data(), value, bytes.size());
}

bool guards_intact(const Demo& demo) {
    return all_bytes(demo.m_area.subspan(0, kGuardBytes), kGuardByte) &&
           all_bytes(demo.m_area.subspan(kGuardBytes + kBufferBytes, kGuardBytes), kGuardByte);
}

void log_entry(const DeviceEntry& entry) {
    const block::BlockDevice& device = *entry.m_device;
    const block::Info& info = device.info();
    lib::FixedString<32> capabilities;
    capabilities.append(device.has(block::kCapabilityRead) ? StringView{" read"} : StringView{});
    capabilities.append(device.has(block::kCapabilityWrite) ? StringView{" write"}
                                                            : StringView{});
    capabilities.append(device.has(block::kCapabilityFlush) ? StringView{" flush"}
                                                            : StringView{});
    log::info("blk-demo:   %s: device %u, %s \"%s\"", entry.m_name.view(), entry.m_id,
              block::kind_name(info.m_kind), info.m_model);
    log::info("blk-demo:   %s: %u sectors x %u bytes, capabilities:%s, %s, %u users",
              entry.m_name.view(), device.sector_count(), device.sector_size(),
              capabilities.view(), device.available() ? "available" : "unavailable",
              entry.m_users);
}

// ---- 1. The registry -----------------------------------------------------------

struct BadDisk {
    Span<uint8_t> m_storage;
    uint32_t m_sector_size;
    StringView m_what;
    block::Status m_expected;
};

// False when the demonstration cannot go on: ram0 or ram1 is missing.
bool part_registry(Demo& demo) {
    log::info("blk-demo: 1. the registry");
    block::Status device_status = block::Status::kOk;
    Status status = create_ram_disk(kDiskBytes, kDiskSectorSize, demo.m_ram0, device_status);
    expect(demo, "create a 1 MiB RAM disk with 512-byte sectors", status, Status::kOk);
    if (status != Status::kOk) {
        return false;
    }
    DeviceEntry entry;
    status = lookup(demo.m_ram0, entry);
    check(demo,
          status == Status::kOk && entry.m_name.view() == "ram0" &&
              entry.m_device->info().m_kind == block::Kind::kRam &&
              entry.m_device->sector_size() == kDiskSectorSize &&
              entry.m_device->sector_count() == kDiskSectors && !entry.m_device->read_only() &&
              entry.m_device->has(block::kCapabilityRead | block::kCapabilityWrite) &&
              entry.m_device->available(),
          "it is ram0: a RAM disk of 2048 sectors of 512 bytes, readable, writable, available");

    // As a boot loader would have loaded an image, then a read-only disk over it.
    fill_pattern(demo.m_image, 0, kImageShift);
    status = register_device(*demo.m_image_disk, demo.m_ram1, device_status);
    expect(demo, "register a read-only RAM disk over an 8 KiB image, 4096-byte sectors", status,
           Status::kOk);
    if (status != Status::kOk) {
        return false;
    }
    status = lookup(demo.m_ram1, entry);
    check(demo,
          status == Status::kOk && entry.m_name.view() == "ram1" &&
              entry.m_device->sector_size() == kImageSectorSize &&
              entry.m_device->sector_count() == 2 && entry.m_device->read_only() &&
              entry.m_device->has(block::kCapabilityRead) &&
              !entry.m_device->has(block::kCapabilityWrite),
          "it is ram1: 2 sectors of 4096 bytes, read-only (no write capability)");

    // Devices whose initialization fails are not registered and use no id.
    const BadDisk bad_disks[] = {
        {demo.m_image, 768, "768-byte sectors (not a power of two)", block::Status::kBadGeometry},
        {demo.m_image, 8192, "8192-byte sectors (above 4096)", block::Status::kBadGeometry},
        {demo.m_image.subspan(0, 256), 512, "256 bytes of storage (less than one sector)",
         block::Status::kBadGeometry},
        {demo.m_image.subspan(0, 1000), 512, "1000 bytes of storage (a partial sector)",
         block::Status::kBadGeometry},
        {Span<uint8_t>{nullptr, 4096}, 512, "no storage (a null pointer)",
         block::Status::kBadBuffer},
    };
    const Stats before = stats();
    const size_t count_before = device_count();
    for (const BadDisk& bad : bad_disks) {
        block::RamDisk disk{bad.m_storage, bad.m_sector_size, false};
        DeviceId id = kNoDevice;
        block::Status init_status = block::Status::kOk;
        status = register_device(disk, id, init_status);
        const bool ok = status == Status::kInitFailed && init_status == bad.m_expected &&
                        id == kNoDevice && device_count() == count_before;
        ++demo.m_cases;
        if (ok) {
            ++demo.m_passed;
            log::info("blk-demo: [ok]   not registered, %s: %s (%s)", bad.m_what,
                      status_name(status), block::status_name(init_status));
        } else {
            log::warn("blk-demo: [FAIL] %s: %s (%s), expected %s (%s)", bad.m_what,
                      status_name(status), block::status_name(init_status),
                      status_name(Status::kInitFailed), block::status_name(bad.m_expected));
        }
    }
    const Stats after = stats();
    check(demo,
          after.m_init_failures - before.m_init_failures == 5 &&
              after.m_registered == before.m_registered,
          "the registry counted 5 failed initializations and registered nothing");

    DeviceId duplicate = kNoDevice;
    status = register_device(*demo.m_image_disk, duplicate, device_status);
    expect(demo, "register ram1's device object a second time", status,
           Status::kAlreadyRegistered);

    // Enumeration, in id order.
    const size_t count = device_count();
    log::info("blk-demo: %u block devices registered, in id order:", count);
    DeviceEntry first;
    DeviceEntry second;
    DeviceEntry none;
    const bool listed = device_at(demo.m_initial_devices, first) &&
                        device_at(demo.m_initial_devices + 1, second) &&
                        !device_at(demo.m_initial_devices + 2, none);
    for (size_t index = 0; index < count; ++index) {
        if (device_at(index, entry)) {
            log_entry(entry);
        }
    }
    check(demo,
          count == demo.m_initial_devices + 2 && listed && first.m_id == demo.m_ram0 &&
              second.m_id == demo.m_ram1 && first.m_id < second.m_id,
          "enumeration: ram0, then ram1, then nothing");

    // Lookup by id and by name.
    DeviceEntry found;
    check(demo, lookup(StringView{"ram1"}, found) == Status::kOk && found.m_id == demo.m_ram1,
          "lookup by name: \"ram1\" gives ram1's id");
    check(demo, lookup(demo.m_ram0, found) == Status::kOk && found.m_name.view() == "ram0",
          "lookup by id: ram0's id gives \"ram0\"");
    expect(demo, "lookup of device id 999", lookup(DeviceId{999}, found), Status::kNotFound);
    expect(demo, "lookup of \"ata0\" (no ATA driver yet)", lookup(StringView{"ata0"}, found),
           Status::kNotFound);
    return true;
}

// ---- 2. Reads and writes -------------------------------------------------------

void part_io(Demo& demo, block::BlockDevice& disk) {
    log::info("blk-demo: 2. reads and writes on ram0");
    const Span<uint8_t> buffer = demo.m_buffer;
    const Span<uint8_t> sector = buffer.subspan(0, kDiskSectorSize);

    fill(buffer, kPoisonByte);
    block::Status status = disk.read(0, kPatternSectors, buffer);
    check(demo, status == block::Status::kOk && all_bytes(buffer, 0),
          "a fresh disk reads zeros: sectors 0-7 in one request");
    fill(sector, kPoisonByte);
    status = disk.read(kDiskSectors - 1, 1, sector);
    check(demo, status == block::Status::kOk && all_bytes(sector, 0),
          "the last sector (2047) reads zeros");

    fill_pattern(buffer, kPatternLba << kDiskShift, kDiskShift);
    status = disk.write(kPatternLba, kPatternSectors, constant(buffer));
    expect(demo, "write sectors 100-107 (4096 bytes) with a pattern", status,
           block::Status::kOk);
    fill(buffer, 0);
    status = disk.read(kPatternLba, kPatternSectors, buffer);
    check(demo,
          status == block::Status::kOk && has_pattern(buffer, kPatternLba << kDiskShift, kDiskShift),
          "read sectors 100-107 back: the pattern, byte for byte");

    fill_pattern(sector, (kDiskSectors - 1) << kDiskShift, kDiskShift);
    status = disk.write(kDiskSectors - 1, 1, constant(sector));
    fill(sector, 0);
    const block::Status read_back = disk.read(kDiskSectors - 1, 1, sector);
    check(demo,
          status == block::Status::kOk && read_back == block::Status::kOk &&
              has_pattern(sector, (kDiskSectors - 1) << kDiskShift, kDiskShift),
          "write the last sector (2047) and read it back");

    fill(sector, kPoisonByte);
    status = disk.read(kPatternLba - 1, 1, sector);
    bool around = status == block::Status::kOk && all_bytes(sector, 0);
    fill(sector, kPoisonByte);
    status = disk.read(kPatternLba + kPatternSectors, 1, sector);
    around = around && status == block::Status::kOk && all_bytes(sector, 0);
    check(demo, around, "sectors 99 and 108, around the pattern, still read zeros");

    expect(demo, "flush (a RAM disk has no write cache)", disk.flush(), block::Status::kOk);
}

// ---- 3. Refusals ---------------------------------------------------------------

enum class Target : uint8_t {
    kRam0,
    kRam1,
};

enum class BufferKind : uint8_t {
    kBuffer,      // the demonstration's buffer, m_bytes of it
    kNull,
    kUserHalf,    // mm::kUserBase: a user address
    kWrapping,    // 256 bytes below the top of the address space
    kOwnStorage,  // ram1's own sector 1
};

struct Refusal {
    StringView m_what;
    Target m_target;
    bool m_write;
    uint64_t m_lba;
    uint32_t m_count;
    BufferKind m_buffer;
    size_t m_bytes;
    block::Status m_expected;
};

constexpr Refusal kRefusals[] = {
    {"read the sector after the last (2048)", Target::kRam0, false, kDiskSectors, 1,
     BufferKind::kBuffer, 512, block::Status::kOutOfRange},
    {"read 2 sectors from the last (2047-2048)", Target::kRam0, false, kDiskSectors - 1, 2,
     BufferKind::kBuffer, 1024, block::Status::kOutOfRange},
    {"read 2 sectors at LBA 2^64-1 (lba + count overflows)", Target::kRam0, false, UINT64_MAX, 2,
     BufferKind::kBuffer, 1024, block::Status::kOutOfRange},
    {"write 1 sector at LBA 2^64-1", Target::kRam0, true, UINT64_MAX, 1, BufferKind::kBuffer, 512,
     block::Status::kOutOfRange},
    {"read 0 sectors", Target::kRam0, false, 0, 0, BufferKind::kBuffer, 0,
     block::Status::kZeroCount},
    {"read 129 sectors in one request", Target::kRam0, false, 0, block::kMaxRequestSectors + 1,
     BufferKind::kBuffer, kBufferBytes, block::Status::kTooManySectors},
    {"read 1 sector into 511 bytes", Target::kRam0, false, 0, 1, BufferKind::kBuffer, 511,
     block::Status::kBadBufferSize},
    {"read 1 sector into 513 bytes", Target::kRam0, false, 0, 1, BufferKind::kBuffer, 513,
     block::Status::kBadBufferSize},
    {"read 8 sectors into 2048 bytes", Target::kRam0, false, 0, 8, BufferKind::kBuffer, 2048,
     block::Status::kBadBufferSize},
    {"write 4 sectors from 4096 bytes", Target::kRam0, true, 0, 4, BufferKind::kBuffer, 4096,
     block::Status::kBadBufferSize},
    {"read into a null buffer", Target::kRam0, false, 0, 1, BufferKind::kNull, 512,
     block::Status::kBadBuffer},
    {"read into a user-half address (0x400000)", Target::kRam0, false, 0, 1,
     BufferKind::kUserHalf, 512, block::Status::kBadBuffer},
    {"write from a user-half address (0x400000)", Target::kRam0, true, 0, 1,
     BufferKind::kUserHalf, 512, block::Status::kBadBuffer},
    {"read into a buffer that wraps past the top of the address space", Target::kRam0, false, 0,
     1, BufferKind::kWrapping, 512, block::Status::kBadBuffer},
    {"read ram1's sector 0 into ram1's own sector 1", Target::kRam1, false, 0, 1,
     BufferKind::kOwnStorage, kImageSectorSize, block::Status::kBadBuffer},
    {"write sector 0 of the read-only ram1", Target::kRam1, true, 0, 1, BufferKind::kBuffer,
     kImageSectorSize, block::Status::kReadOnly},
    {"write sector 5 of the read-only ram1 (past its end)", Target::kRam1, true, 5, 1,
     BufferKind::kBuffer, kImageSectorSize, block::Status::kReadOnly},
};

Span<uint8_t> refusal_buffer(const Demo& demo, const Refusal& refusal) {
    // The made-up addresses are never dereferenced: the checks refuse the
    // request first (VirtAddr::as_ptr() is where non-memory code gets pointers).
    switch (refusal.m_buffer) {
    case BufferKind::kBuffer:
        VALK_ASSERT(refusal.m_bytes <= kBufferBytes, "blk-demo: refusal buffer too large");
        return Span<uint8_t>{demo.m_buffer.data(), refusal.m_bytes};
    case BufferKind::kNull:
        return Span<uint8_t>{nullptr, refusal.m_bytes};
    case BufferKind::kUserHalf:
        return Span<uint8_t>{mm::VirtAddr{mm::kUserBase}.as_ptr<uint8_t>(), refusal.m_bytes};
    case BufferKind::kWrapping:
        return Span<uint8_t>{mm::VirtAddr{0xFFFF'FFFF'FFFF'FF00}.as_ptr<uint8_t>(),
                             refusal.m_bytes};
    case BufferKind::kOwnStorage:
        return demo.m_image.subspan(kImageSectorSize, refusal.m_bytes);
    }
    return {};
}

void part_refusals(Demo& demo, block::BlockDevice& ram0, block::BlockDevice& ram1) {
    log::info("blk-demo: 3. requests that must be refused");
    const block::Stats ram0_before = ram0.stats();
    const block::Stats ram1_before = ram1.stats();
    uint64_t on_ram0 = 0;
    uint64_t on_ram1 = 0;
    bool untouched = true;
    for (const Refusal& refusal : kRefusals) {
        fill(demo.m_buffer, kPoisonByte);
        block::BlockDevice& device = refusal.m_target == Target::kRam0 ? ram0 : ram1;
        const Span<uint8_t> buffer = refusal_buffer(demo, refusal);
        const block::Status status =
            refusal.m_write ? device.write(refusal.m_lba, refusal.m_count, constant(buffer))
                            : device.read(refusal.m_lba, refusal.m_count, buffer);
        expect(demo, refusal.m_what, status, refusal.m_expected);
        if (!all_bytes(demo.m_buffer, kPoisonByte) || !guards_intact(demo)) {
            untouched = false;
            log::warn("blk-demo: the buffer or its guard bytes changed: %s", refusal.m_what);
        }
        if (refusal.m_target == Target::kRam0) {
            ++on_ram0;
        } else {
            ++on_ram1;
        }
    }
    const block::Stats ram0_after = ram0.stats();
    const block::Stats ram1_after = ram1.stats();
    check(demo, untouched,
          "no refused request changed the buffer or the guard bytes around it");
    log::info("blk-demo: device counters: ram0 refused %u (of %u), ram1 refused %u (of %u); "
              "writes that reached a backend: %u",
              ram0_after.m_refused - ram0_before.m_refused, on_ram0,
              ram1_after.m_refused - ram1_before.m_refused, on_ram1,
              (ram0_after.m_writes - ram0_before.m_writes) + ram1_after.m_writes);
    check(demo,
          ram0_after.m_refused - ram0_before.m_refused == on_ram0 &&
              ram1_after.m_refused - ram1_before.m_refused == on_ram1 &&
              ram0_after.m_writes == ram0_before.m_writes && ram1_after.m_writes == 0 &&
              ram0_after.m_reads == ram0_before.m_reads && ram1_after.m_reads == 0,
          "every refusal was counted, and none reached a backend");

    // The disks' contents: ram0's pattern and zeros, ram1's image.
    block::Status status = ram0.read(kPatternLba, kPatternSectors, demo.m_buffer);
    bool contents = status == block::Status::kOk &&
                    has_pattern(demo.m_buffer, kPatternLba << kDiskShift, kDiskShift);
    status = ram0.read(0, kPatternSectors, demo.m_buffer);
    contents = contents && status == block::Status::kOk && all_bytes(demo.m_buffer, 0);
    contents = contents && has_pattern(demo.m_image, 0, kImageShift);
    check(demo, contents,
          "the disks are unchanged: ram0's pattern and zeros, ram1's image");

    status = ram1.read(1, 1, demo.m_buffer);
    check(demo,
          status == block::Status::kOk &&
              has_pattern(demo.m_buffer, uint64_t{kImageSectorSize}, kImageShift),
          "the read-only ram1 still reads: sector 1 holds the image's bytes");
}

// ---- 4. Volumes: the file-system boundary ---------------------------------------

void part_volume(Demo& demo) {
    log::info("blk-demo: 4. the file-system boundary: volumes over block devices");
    fs::Volume volume;
    Status status = volume.open(demo.m_ram0);
    expect(demo, "open a volume on ram0", status, Status::kOk);
    if (status != Status::kOk) {
        return;
    }
    check(demo,
          volume.size_bytes() == kDiskBytes && volume.sector_size() == kDiskSectorSize &&
              !volume.read_only(),
          "the volume: 1048576 bytes in 512-byte sectors, writable");

    const Span<uint8_t> scratch = demo.m_scratch.subspan(0, kDiskSectorSize);
    const Span<const uint8_t> message{reinterpret_cast<const uint8_t*>(kMessage.data()),
                                      kMessage.size()};
    block::Status io = volume.write_bytes(kMessageOffset, message, scratch);
    expect(demo, "write 39 bytes at byte 500, across sectors 0 and 1", io, block::Status::kOk);
    Span<uint8_t> out = demo.m_buffer.subspan(0, kMessage.size());
    fill(out, 0);
    io = volume.read_bytes(kMessageOffset, out, scratch);
    check(demo, io == block::Status::kOk && same_bytes(out, message),
          "read them back: \"VALKRYIE block layer: across a boundary\"");

    const Span<uint8_t> sectors = demo.m_buffer.subspan(0, 2 * kDiskSectorSize);
    io = volume.read_sectors(0, 2, sectors);
    const size_t message_end = kMessageOffset + kMessage.size();
    check(demo,
          io == block::Status::kOk &&
              same_bytes(sectors.subspan(kMessageOffset, kMessage.size()), message) &&
              all_bytes(sectors.subspan(0, kMessageOffset), 0) &&
              all_bytes(sectors.subspan(message_end, sectors.size() - message_end), 0),
          "as sectors: 12 bytes at the end of sector 0, 27 at the start of sector 1, every "
          "other byte still zero");

    const uint64_t start = (kPatternLba << kDiskShift) + 17;
    out = demo.m_buffer.subspan(0, 3000);
    io = volume.read_bytes(start, out, scratch);
    check(demo, io == block::Status::kOk && has_pattern(out, start, kDiskShift),
          "read 3000 bytes from byte 51217: partial, whole and partial sectors, the pattern");

    out = demo.m_buffer.subspan(0, kVolumeWriteBytes);
    fill_pattern(out, kVolumeWriteOffset, kDiskShift);
    io = volume.write_bytes(kVolumeWriteOffset, constant(out), scratch);
    expect(demo, "write 1536 bytes from byte 102656 (the middle of sector 200)", io,
           block::Status::kOk);
    fill(out, 0);
    io = volume.read_bytes(kVolumeWriteOffset, out, scratch);
    const Span<uint8_t> edges = demo.m_buffer.subspan(kVolumeWriteBytes, 256);
    const block::Status before_edge = volume.read_bytes(kVolumeWriteOffset - 256, edges, scratch);
    const bool front_zero = before_edge == block::Status::kOk && all_bytes(edges, 0);
    const block::Status after_edge =
        volume.read_bytes(kVolumeWriteOffset + kVolumeWriteBytes, edges, scratch);
    check(demo,
          io == block::Status::kOk && has_pattern(out, kVolumeWriteOffset, kDiskShift) &&
              front_zero && after_edge == block::Status::kOk && all_bytes(edges, 0),
          "read them back; the 256 bytes before and after are still zero");

    expect(demo, "read 20 bytes from 10 bytes before the end",
           volume.read_bytes(kDiskBytes - 10, demo.m_buffer.subspan(0, 20), scratch),
           block::Status::kOutOfRange);
    expect(demo, "write 1 byte at the end", volume.write_bytes(kDiskBytes, message.subspan(0, 1),
                                                               scratch),
           block::Status::kOutOfRange);
    expect(demo, "read with a 100-byte scratch sector",
           volume.read_bytes(0, demo.m_buffer.subspan(0, 10), demo.m_scratch.subspan(0, 100)),
           block::Status::kBadBufferSize);

    expect(demo, "destroy ram0 while a volume holds it open", destroy_ram_disk(demo.m_ram0),
           Status::kBusy);
    expect(demo, "unregister ram0 while a volume holds it open", unregister_device(demo.m_ram0),
           Status::kBusy);
    volume.close();

    fs::Volume image_volume;
    status = image_volume.open(demo.m_ram1);
    expect(demo, "open a volume on the read-only ram1", status, Status::kOk);
    if (status != Status::kOk) {
        return;
    }
    expect(demo, "write 1 byte through it",
           image_volume.write_bytes(10, message.subspan(0, 1), demo.m_scratch),
           block::Status::kReadOnly);
    out = demo.m_buffer.subspan(0, 64);
    io = image_volume.read_bytes(kImageSectorSize - 32, out, demo.m_scratch);
    check(demo,
          io == block::Status::kOk && has_pattern(out, kImageSectorSize - 32, kImageShift),
          "read 64 bytes across ram1's two sectors through it");
    image_volume.close();
}

// ---- 5. Stable ids and teardown ------------------------------------------------

void part_teardown(Demo& demo) {
    log::info("blk-demo: 5. stable ids and teardown");
    const DeviceId old_ram0 = demo.m_ram0;
    expect(demo, "the factory destroys only its own disks: ram1", destroy_ram_disk(demo.m_ram1),
           Status::kNotFound);
    expect(demo, "destroy ram0", destroy_ram_disk(old_ram0), Status::kOk);
    demo.m_ram0 = kNoDevice;
    DeviceEntry entry;
    block::BlockDevice* device = nullptr;
    check(demo,
          lookup(old_ram0, entry) == Status::kNotFound &&
              open(old_ram0, device) == Status::kNotFound &&
              lookup(StringView{"ram0"}, entry) == Status::kNotFound,
          "ram0's id and name find nothing now");

    DeviceId fresh = kNoDevice;
    block::Status device_status = block::Status::kOk;
    const Status status = create_ram_disk(uint64_t{64} << 10, kDiskSectorSize, fresh, device_status);
    const bool found = status == Status::kOk && lookup(fresh, entry) == Status::kOk;
    log::info("blk-demo: ids: ram0 was %u, ram1 is %u, the new disk got %u", old_ram0,
              demo.m_ram1, fresh);
    check(demo,
          found && fresh == demo.m_ram1 + 1 && entry.m_name.view() == "ram2",
          "a new 64 KiB RAM disk gets the next id and the name ram2: nothing reused, and the "
          "failed initializations used no id");
    if (status == Status::kOk) {
        expect(demo, "destroy ram2", destroy_ram_disk(fresh), Status::kOk);
    }
    expect(demo, "unregister ram1", unregister_device(demo.m_ram1), Status::kOk);
    demo.m_ram1 = kNoDevice;
    check(demo, device_count() == demo.m_initial_devices && ram_disk_count() == 0,
          "the registry holds what it held before; no RAM disk is left");
}

bool is_registered(const block::BlockDevice& device) {
    DeviceEntry entry;
    for (size_t index = 0; device_at(index, entry); ++index) {
        if (entry.m_device == &device) {
            return true;
        }
    }
    return false;
}

// Releases what an interrupted demonstration left registered.
void clean_up(Demo& demo) {
    if (demo.m_ram0 != kNoDevice) {
        static_cast<void>(destroy_ram_disk(demo.m_ram0));
        demo.m_ram0 = kNoDevice;
    }
    if (demo.m_ram1 != kNoDevice) {
        static_cast<void>(unregister_device(demo.m_ram1));
        demo.m_ram1 = kNoDevice;
    }
}

// The "blk-demo" process's thread.
void run_demo(void*) {
    log::info("blk-demo: block device demonstration (process %u)", proc::current_pid());
    Demo demo;
    demo.m_initial_devices = device_count();
    log::info("blk-demo: %u block devices registered before it (no storage driver yet)",
              demo.m_initial_devices);

    const MemorySnapshot before = snapshot();
    uint8_t* const area = static_cast<uint8_t*>(heap::kmalloc(kAreaBytes));
    uint8_t* const scratch = static_cast<uint8_t*>(heap::kmalloc(block::kMaxSectorSize));
    uint8_t* const image = static_cast<uint8_t*>(heap::kmalloc(kImageBytes, kImageSectorSize));
    if (area == nullptr || scratch == nullptr || image == nullptr) {
        log::warn("blk-demo: no memory for the buffers; not run");
        heap::kfree(area);
        heap::kfree(scratch);
        heap::kfree(image);
        return;
    }
    demo.m_area = Span<uint8_t>{area, kAreaBytes};
    fill(demo.m_area, kGuardByte);
    demo.m_buffer = demo.m_area.subspan(kGuardBytes, kBufferBytes);
    demo.m_scratch = Span<uint8_t>{scratch, block::kMaxSectorSize};
    demo.m_image = Span<uint8_t>{image, kImageBytes};
    // ram1's device: a RAM disk over the image, constructed here and registered
    // by part_registry(); it must be unregistered before this function returns.
    block::RamDisk image_disk{demo.m_image, kImageSectorSize, true};
    demo.m_image_disk = &image_disk;

    if (part_registry(demo)) {
        block::BlockDevice* ram0 = nullptr;
        block::BlockDevice* ram1 = nullptr;
        const bool ram0_open = open(demo.m_ram0, ram0) == Status::kOk;
        const bool ram1_open = open(demo.m_ram1, ram1) == Status::kOk;
        check(demo, ram0_open && ram1_open, "open ram0 and ram1 for I/O");
        if (ram0_open && ram1_open) {
            part_io(demo, *ram0);
            part_refusals(demo, *ram0, *ram1);
            const block::Stats counters = ram0->stats();
            log::info("blk-demo: ram0's counters: %u reads (%u sectors), %u writes (%u sectors), "
                      "%u refused, %u errors",
                      counters.m_reads, counters.m_sectors_read, counters.m_writes,
                      counters.m_sectors_written, counters.m_refused, counters.m_errors);
        }
        if (ram0_open) {
            close(demo.m_ram0);
        }
        if (ram1_open) {
            close(demo.m_ram1);
        }
        part_volume(demo);
        part_teardown(demo);
    }
    clean_up(demo);
    // image_disk lives on this stack: the registry must not keep it.
    VALK_ASSERT(!is_registered(image_disk), "blk-demo: ram1's device is still registered");

    heap::kfree(image);
    heap::kfree(scratch);
    heap::kfree(area);
    ++demo.m_cases;
    if (report_memory(before, snapshot())) {
        ++demo.m_passed;
    }

    const Stats registry_stats = stats();
    log::info("blk-demo: registry: %u registered, %u unregistered, %u failed initializations, "
              "%u refused; %u devices now",
              registry_stats.m_registered, registry_stats.m_unregistered,
              registry_stats.m_init_failures, registry_stats.m_refused, registry_stats.m_devices);
    if (demo.m_passed == demo.m_cases) {
        log::info("blk-demo: all %u checks passed", demo.m_cases);
    } else {
        log::warn("blk-demo: %u of %u checks passed", demo.m_passed, demo.m_cases);
    }
}

}  // namespace

void start_demos() {
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    if (const proc::Status status = proc::spawn("blk-demo", &run_demo, nullptr, pid, thread);
        status != proc::Status::kOk) {
        log::warn("blk-demo: not started: %s", proc::status_name(status));
        return;
    }
    log::info("blk-demo: process %u started (\"blkdemo\" on the command line)", pid);
}

}  // namespace valk::storage
