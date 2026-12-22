// The storage driver demonstration runner (ROADMAP 11, storage/demos.hpp):
// the VirtIO block and AHCI drivers through the block layer, the storage I/O
// manager, the device registry and the file services.
//
// It writes only to
// - a scratch disk: one whose sector 0 begins with kScratchSignature (the
//   demonstration script makes these images): its run record in sector 1, a
//   1 MiB pattern from sector kPatternLba, a byte range after it, the last
//   sector;
// - FAT32 volumes mounted from VirtIO or SATA disks, under /mnt/<device>/P11DEMO.
// An error disk (kErrorSignature, made to fail reads of sector kBadLba by
// QEMU's blkdebug) is only read.

#include <stddef.h>
#include <stdint.h>

#include "core/log.hpp"
#include "devices/manager.hpp"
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
#include "storage/demos.hpp"
#include "storage/io.hpp"
#include "storage/registry.hpp"
#include "sys/fs.hpp"
#include "sys/types.hpp"
#include "time/timer.hpp"

namespace valk::storage {

namespace {

namespace block = drivers::block;
using lib::Span;
using lib::StringView;

constexpr StringView kScratchSignature = "VALKRYIE-SCRATCH v1";
constexpr StringView kErrorSignature = "VALKRYIE-ERROR v1";
constexpr StringView kRecordMagic = "VALKRYIE disk-demo record v1";
constexpr size_t kRecordRun = 32;
constexpr size_t kRecordSeed = 36;

constexpr uint64_t kRecordLba = 1;
constexpr uint64_t kPatternLba = 2048;
constexpr size_t kPatternBytes = size_t{1} << 20;  // 1 MiB: 16 requests of 64 KiB at 512 B
constexpr size_t kWorkers = 4;
constexpr size_t kWorkerBytes = kPatternBytes / kWorkers;
constexpr size_t kRangeOffset = 100;   // into the sector after the pattern
constexpr size_t kRangeBytes = 1500;   // across three 512-byte sectors
constexpr uint64_t kBadLba = 1000;     // blkdebug's sector on the error disk
constexpr uint64_t kWorkerTimeoutMs = 60'000;
constexpr size_t kFileBytes = 96 * 1024;  // a FAT32 file over many clusters
constexpr size_t kMaxDisks = 8;

struct Disk {
    DeviceId m_id = kNoDevice;
    DeviceName m_name;
    block::Kind m_kind = block::Kind::kRam;
    uint32_t m_sector_size = 0;
    uint64_t m_sectors = 0;
    bool m_scratch = false;
    bool m_error = false;
};

struct Demo {
    size_t m_cases = 0;
    size_t m_passed = 0;
    Disk m_disks[kMaxDisks];
    size_t m_disk_count = 0;
    Span<uint8_t> m_a;  // kPatternBytes each
    Span<uint8_t> m_b;
};

template <typename... Args>
void check(Demo& demo, bool ok, lib::FormatString<Args...> format, const Args&... args) {
    lib::FixedString<140> text;
    text.format(format, args...);
    ++demo.m_cases;
    if (ok) {
        ++demo.m_passed;
        log::info("disk-demo: [ok]   %s", text.view());
    } else {
        log::warn("disk-demo: [FAIL] %s", text.view());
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

uint8_t pattern(uint32_t seed, uint64_t index) {
    uint64_t x = (uint64_t{seed} * 0x9E37'79B9'7F4A'7C15) ^ (index * 0xD1B5'4A32'D192'ED03);
    x ^= x >> 29;
    x *= 0xBF58'476D'1CE4'E5B9;
    x ^= x >> 32;
    return static_cast<uint8_t>(x);
}

void fill_pattern(Span<uint8_t> bytes, uint32_t seed, uint64_t first) {
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = pattern(seed, first + i);
    }
}

bool has_pattern(Span<const uint8_t> bytes, uint32_t seed, uint64_t first) {
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] != pattern(seed, first + i)) {
            return false;
        }
    }
    return true;
}

void put_le32(Span<uint8_t> bytes, size_t at, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) {
        bytes[at + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

uint32_t get_le32(Span<const uint8_t> bytes, size_t at) {
    uint32_t value = 0;
    for (size_t i = 0; i < 4; ++i) {
        value |= uint32_t{bytes[at + i]} << (8 * i);
    }
    return value;
}

// The device's queue counters; zeroes if it has none.
block::QueueStats queue_of(DeviceId id) {
    block::QueueStats stats;
    block::BlockDevice* device = nullptr;
    if (open(id, device) == Status::kOk) {
        static_cast<void>(device->queue_stats(stats));
        close(id);
    }
    return stats;
}

[[nodiscard]] bool is_dma_kind(block::Kind kind) {
    return kind == block::Kind::kVirtio || kind == block::Kind::kAhci;
}

// ---- 1. The disks ----------------------------------------------------------------------

void inventory(Demo& demo) {
    io::DeviceInfo info;
    size_t virtio = 0;
    size_t sata = 0;
    for (size_t i = 0; io::device_at(i, info); ++i) {
        if (!is_dma_kind(info.m_kind) || demo.m_disk_count == kMaxDisks) {
            continue;
        }
        Disk& disk = demo.m_disks[demo.m_disk_count++];
        disk.m_id = info.m_id;
        disk.m_name = info.m_name;
        disk.m_kind = info.m_kind;
        disk.m_sector_size = info.m_geometry.m_sector_size;
        disk.m_sectors = info.m_geometry.m_sector_count;
        (info.m_kind == block::Kind::kVirtio ? virtio : sata) += 1;
        const block::Capabilities caps = info.m_capabilities;
        check(demo,
              (caps & block::kCapabilityDma) != 0 && (caps & block::kCapabilityInterrupts) != 0 &&
                  (caps & block::kCapabilityRead) != 0,
              "%s: %s \"%s\", %u sectors of %u bytes; DMA, interrupts%s", info.m_name.view(),
              block::kind_name(info.m_kind), info.m_model, disk.m_sectors, disk.m_sector_size,
              (caps & block::kCapabilityWrite) != 0 ? StringView{", writable"} : ", read-only");
        // Its record in the device registry: under the PCI function whose
        // driver registered it.
        bool recorded = false;
        dev::DeviceInfo record;
        for (size_t r = 0; dev::info(r, record); ++r) {
            if (record.m_bus != dev::Bus::kStorage || StringView{record.m_name} != info.m_name.view()) {
                continue;
            }
            dev::DeviceInfo parent;
            recorded = record.m_state == dev::State::kBound && dev::find(record.m_parent, parent) &&
                       parent.m_bus == dev::Bus::kPci && parent.m_state == dev::State::kBound &&
                       StringView{parent.m_driver} ==
                           (info.m_kind == block::Kind::kVirtio ? StringView{"virtio-blk"}
                                                                : StringView{"ahci"}) &&
                       record.m_interrupt_mode == parent.m_interrupt_mode;
            if (recorded) {
                log::info("disk-demo: %s is device %u under %s (%s, %s), %u interrupts so far",
                          info.m_name.view(), record.m_id, StringView{parent.m_name},
                          StringView{parent.m_driver},
                          dev::interrupt_mode_name(parent.m_interrupt_mode), parent.m_interrupts);
            }
            break;
        }
        check(demo, recorded,
              "%s: in the device registry under its controller, bound, with its interrupt",
              info.m_name.view());
        const block::QueueStats queue = queue_of(info.m_id);
        check(demo, queue.m_slots >= 1 && queue.m_chunk_bytes >= disk.m_sector_size &&
                        !queue.m_offline,
              "%s: request queue of %u slots of %u KiB", info.m_name.view(), queue.m_slots,
              queue.m_chunk_bytes >> 10);
        // What sector 0 says decides what this run may do with the disk.
        uint8_t* const sector = demo.m_a.data();
        const io::Result first = io::read_sectors(info.m_id, 0, 1,
                                                  Span<uint8_t>{sector, disk.m_sector_size});
        if (first.ok()) {
            const Span<const uint8_t> bytes{sector, disk.m_sector_size};
            disk.m_scratch = starts_with(bytes, kScratchSignature) &&
                             (caps & block::kCapabilityWrite) != 0 &&
                             disk.m_sectors > kPatternLba + (kPatternBytes >> 9) + 64;
            disk.m_error = starts_with(bytes, kErrorSignature);
        }
        log::info("disk-demo: %s: sector 0 %s: %s", info.m_name.view(),
                  first.ok() ? StringView{"read"} : io::status_name(first.m_status),
                  disk.m_scratch ? StringView{"scratch disk, will be written"}
                  : disk.m_error ? StringView{"error disk, read only"}
                                 : StringView{"not a scratch disk, not written"});
    }
    check(demo, virtio + sata != 0, "%u VirtIO and %u SATA disks found", virtio, sata);
}

// ---- 2. A scratch disk -------------------------------------------------------------------

struct Worker {
    DeviceId m_id = kNoDevice;
    uint64_t m_lba = 0;
    uint32_t m_count = 0;
    uint32_t m_seed = 0;
    uint64_t m_first = 0;  // the pattern index of its first byte
    Span<uint8_t> m_buffer;
    block::Status m_status = block::Status::kOk;
    bool m_matches = false;
    bool m_done = false;  // set last, with release order
};

constinit Worker g_workers[kWorkers];

// Reads its quarter of the pattern straight through the block layer (no I/O
// manager lock): the four run against the device at the same time.
void run_worker(void* arg) {
    Worker& w = *static_cast<Worker*>(arg);
    block::BlockDevice* device = nullptr;
    if (open(w.m_id, device) != Status::kOk) {
        w.m_status = block::Status::kNotPresent;
    } else {
        const uint32_t shift = block::sector_shift(device->sector_size());
        uint32_t done = 0;
        while (done < w.m_count && w.m_status == block::Status::kOk) {
            const uint32_t left = w.m_count - done;
            const uint32_t n = left < block::kMaxRequestSectors ? left : block::kMaxRequestSectors;
            w.m_status = device->read(w.m_lba + done, n,
                                      w.m_buffer.subspan(size_t{done} << shift, size_t{n} << shift));
            done += n;
        }
        close(w.m_id);
        w.m_matches = w.m_status == block::Status::kOk &&
                      has_pattern(view(w.m_buffer), w.m_seed, w.m_first);
    }
    __atomic_store_n(&w.m_done, true, __ATOMIC_RELEASE);
}

void scratch_disk(Demo& demo, const Disk& disk) {
    const uint32_t shift = block::sector_shift(disk.m_sector_size);
    const StringView name = disk.m_name.view();
    const uint64_t pattern_lba = kPatternLba;
    const uint64_t pattern_sectors = kPatternBytes >> shift;

    // a. The previous run's record and pattern.
    const Span<uint8_t> record = demo.m_b.subspan(0, disk.m_sector_size);
    uint32_t run = 1;
    const io::Result got = io::read_sectors(disk.m_id, kRecordLba, 1, record);
    if (got.ok() && starts_with(view(record), kRecordMagic)) {
        const uint32_t previous = get_le32(view(record), kRecordRun);
        const uint32_t seed = get_le32(view(record), kRecordSeed);
        const io::Result old = io::read_sectors(disk.m_id, pattern_lba, pattern_sectors, demo.m_a);
        check(demo, old.ok() && has_pattern(view(demo.m_a), seed, 0),
              "%s: run %u's 1 MiB pattern is still on the disk (seed 0x%X)", name, previous, seed);
        run = previous + 1;
    } else {
        log::info("disk-demo: %s: no record of an earlier run", name);
    }
    const uint32_t seed = 0x1100'0000u + run * 0x101u + static_cast<uint32_t>(disk.m_id);

    // b. 1 MiB written and read back through the I/O manager: block requests
    //    of 128 sectors, each split into chunks that are in flight together.
    const block::QueueStats before = queue_of(disk.m_id);
    fill_pattern(demo.m_a, seed, 0);
    const uint64_t t0 = timer::uptime_ms();
    const io::Result write = io::write_sectors(disk.m_id, pattern_lba, pattern_sectors, view(demo.m_a));
    const uint64_t t1 = timer::uptime_ms();
    memset(demo.m_b.data(), 0, kPatternBytes);
    const io::Result read = io::read_sectors(disk.m_id, pattern_lba, pattern_sectors, demo.m_b);
    const uint64_t t2 = timer::uptime_ms();
    const block::QueueStats after = queue_of(disk.m_id);
    check(demo, write.ok() && write.m_done == pattern_sectors,
          "%s: run %u: 1 MiB written in %u requests (%u ms)", name, run,
          after.m_submitted - before.m_submitted, t1 - t0);
    check(demo, read.ok() && has_pattern(view(demo.m_b), seed, 0),
          "%s: 1 MiB read back, every byte as written (%u ms)", name, t2 - t1);
    check(demo, after.m_max_in_flight >= 2,
          "%s: a long transfer keeps several requests in flight: at most %u of %u slots", name,
          after.m_max_in_flight, after.m_slots);
    check(demo,
          after.m_by_interrupt > before.m_by_interrupt && after.m_failed == before.m_failed &&
              after.m_timeouts == before.m_timeouts,
          "%s: %u completions, %u by interrupt, %u polled; no failure, no timeout", name,
          after.m_completed - before.m_completed, after.m_by_interrupt - before.m_by_interrupt,
          after.m_by_polling - before.m_by_polling);

    // c. Four threads read their quarters at once, past the I/O manager's
    //    per-disk lock: their requests share the device's slots.
    const block::QueueStats before_threads = queue_of(disk.m_id);
    size_t started = 0;
    for (size_t i = 0; i < kWorkers; ++i) {
        Worker& w = g_workers[i];
        w.m_id = disk.m_id;
        w.m_lba = pattern_lba + ((i * kWorkerBytes) >> shift);
        w.m_count = static_cast<uint32_t>(kWorkerBytes >> shift);
        w.m_seed = seed;
        w.m_first = i * kWorkerBytes;
        w.m_buffer = demo.m_b.subspan(i * kWorkerBytes, kWorkerBytes);
        w.m_status = block::Status::kOk;
        w.m_matches = false;
        __atomic_store_n(&w.m_done, false, __ATOMIC_RELAXED);
        lib::FixedString<23> thread;
        thread.format("disk-demo-%u", i);
        sched::ThreadId id = 0;
        if (sched::spawn(thread.view(), &run_worker, &w, id)) {
            ++started;
        } else {
            __atomic_store_n(&w.m_done, true, __ATOMIC_RELEASE);
        }
    }
    const uint64_t start = timer::uptime_ms();
    for (;;) {
        bool all = true;
        for (const Worker& w : g_workers) {
            all = all && __atomic_load_n(&w.m_done, __ATOMIC_ACQUIRE);
        }
        if (all || timer::uptime_ms() - start > kWorkerTimeoutMs) {
            break;
        }
        sched::sleep_ms(5);
    }
    size_t good = 0;
    for (const Worker& w : g_workers) {
        good += __atomic_load_n(&w.m_done, __ATOMIC_ACQUIRE) && w.m_matches ? 1 : 0;
    }
    const block::QueueStats after_threads = queue_of(disk.m_id);
    check(demo, started == kWorkers && good == kWorkers,
          "%s: %u threads read 256 KiB each at once, %u of them correct (%u ms)", name, started,
          good, timer::uptime_ms() - start);
    check(demo, after_threads.m_max_in_flight >= before_threads.m_max_in_flight &&
                    after_threads.m_max_in_flight >= 4,
          "%s: with four threads: %u requests in flight at most (%u slots)", name,
          after_threads.m_max_in_flight, after_threads.m_slots);

    // d. A byte range across sector boundaries (read-modify-write of the
    //    partial sectors), the bytes around it unchanged.
    const uint64_t range = ((pattern_lba + pattern_sectors) << shift) + kRangeOffset;
    const Span<uint8_t> around = demo.m_a.subspan(0, size_t{4} << shift);
    const io::Result before_range =
        io::read_sectors(disk.m_id, pattern_lba + pattern_sectors, 4, around);
    // The new bytes, from the buffer's upper half (not on the stack).
    uint8_t* const text = demo.m_a.data() + kPatternBytes / 2;
    for (size_t i = 0; i < kRangeBytes; ++i) {
        text[i] = static_cast<uint8_t>('A' + (i + run) % 26);
    }
    const io::Result range_write =
        io::write_bytes(disk.m_id, range, Span<const uint8_t>{text, kRangeBytes});
    const Span<uint8_t> after_range = demo.m_b.subspan(0, size_t{4} << shift);
    const io::Result range_read =
        io::read_sectors(disk.m_id, pattern_lba + pattern_sectors, 4, after_range);
    bool range_ok = before_range.ok() && range_write.ok() && range_read.ok();
    for (size_t i = 0; range_ok && i < after_range.size(); ++i) {
        const bool inside = i >= kRangeOffset && i < kRangeOffset + kRangeBytes;
        range_ok = after_range[i] == (inside ? text[i - kRangeOffset] : around[i]);
    }
    check(demo, range_ok, "%s: %u bytes at byte %u written across sectors, neighbours kept", name,
          kRangeBytes, range);

    // e. The last sector, and f. a flush.
    const Span<uint8_t> last = demo.m_a.subspan(0, disk.m_sector_size);
    fill_pattern(last, seed ^ 0x5A5A, 0);
    const io::Result last_write = io::write_sectors(disk.m_id, disk.m_sectors - 1, 1, view(last));
    const Span<uint8_t> last_back = demo.m_b.subspan(0, disk.m_sector_size);
    const io::Result last_read = io::read_sectors(disk.m_id, disk.m_sectors - 1, 1, last_back);
    check(demo, last_write.ok() && last_read.ok() && same(view(last), view(last_back)),
          "%s: the last sector (%u) written and read back", name, disk.m_sectors - 1);
    const io::Result flushed = io::flush(disk.m_id);
    check(demo, flushed.ok(), "%s: flush: %s", name, io::status_name(flushed.m_status));

    // g. Requests the checks refuse never reach the driver.
    const block::QueueStats before_refusals = queue_of(disk.m_id);
    const io::Result past = io::read_sectors(disk.m_id, disk.m_sectors, 1, last_back);
    const io::Result across = io::read_sectors(disk.m_id, disk.m_sectors - 1, 2,
                                               demo.m_b.subspan(0, size_t{2} << shift));
    block::Status zero = block::Status::kOk;
    block::Status beyond = block::Status::kOk;
    block::BlockDevice* device = nullptr;
    if (open(disk.m_id, device) == Status::kOk) {
        zero = device->read(0, 0, Span<uint8_t>{});
        beyond = device->read(disk.m_sectors, 1, last_back);
        close(disk.m_id);
    }
    const block::QueueStats after_refusals = queue_of(disk.m_id);
    check(demo,
          past.m_status == io::Status::kOutOfRange && across.m_status == io::Status::kOutOfRange &&
              zero == block::Status::kZeroCount && beyond == block::Status::kOutOfRange &&
              after_refusals.m_submitted == before_refusals.m_submitted,
          "%s: past the end, across it, zero sectors: refused before the driver", name);

    // h. This run's record, for the next boot.
    memset(record.data(), 0, record.size());
    memcpy(record.data(), kRecordMagic.data(), kRecordMagic.size());
    put_le32(record, kRecordRun, run);
    put_le32(record, kRecordSeed, seed);
    const io::Result saved = io::write_sectors(disk.m_id, kRecordLba, 1, view(record));
    check(demo, saved.ok() && io::flush(disk.m_id).ok(), "%s: run %u recorded in sector %u", name,
          run, kRecordLba);
}

// ---- 3. FAT32 on the DMA disks ---------------------------------------------------------------

sys::Status put_file(StringView path, StringView data) {
    sys::Handle handle = 0;
    if (const sys::Status status =
            sys::open(path, sys::kOpenWrite | sys::kOpenCreate | sys::kOpenTruncate, handle);
        status != sys::Status::kOk) {
        return status;
    }
    size_t written = 0;
    sys::Status status = sys::write(handle, data, written);
    if (status == sys::Status::kOk && written != data.size()) {
        status = sys::Status::kIoError;
    }
    static_cast<void>(sys::close(handle));
    return status;
}

sys::Status get_file(StringView path, Span<char> out, size_t& size) {
    size = 0;
    sys::Handle handle = 0;
    if (const sys::Status status = sys::open(path, sys::kOpenRead, handle);
        status != sys::Status::kOk) {
        return status;
    }
    sys::Status status = sys::Status::kOk;
    while (size < out.size()) {
        size_t count = 0;
        status = sys::read(handle, out.subspan(size, out.size() - size), count);
        if (status != sys::Status::kOk || count == 0) {
            break;
        }
        size += count;
    }
    static_cast<void>(sys::close(handle));
    return status;
}

// Whether the device `name` is a VirtIO or SATA disk or a partition of one.
bool on_dma_disk(StringView name) {
    DeviceId id = kNoDevice;
    io::DeviceInfo info;
    if (io::find(name, id) != io::Status::kOk || io::device_info(id, info) != io::Status::kOk) {
        return false;
    }
    if (info.is_partition()) {
        io::DeviceInfo disk;
        return io::device_info(info.m_disk, disk) == io::Status::kOk && is_dma_kind(disk.m_kind);
    }
    return is_dma_kind(info.m_kind);
}

void fat32_volumes(Demo& demo) {
    lib::FixedString<sys::kMaxPath> first_data;
    sys::MountInfo mount;
    size_t volumes = 0;
    for (size_t i = 0; sys::mount_info(i, mount) == sys::Status::kOk; ++i) {
        const StringView device{mount.m_device};
        if (!on_dma_disk(device) || mount.m_read_only) {
            continue;
        }
        if (mount.m_has_capacity && mount.m_free_bytes < 4 * kFileBytes) {
            log::info("disk-demo: %s on %s: %u KiB free, too little for the files; left alone",
                      device, StringView{mount.m_path}, mount.m_free_bytes >> 10);
            continue;
        }
        ++volumes;
        lib::FixedString<sys::kMaxPath> dir;
        dir.format("%s/P11DEMO", StringView{mount.m_path});
        const sys::Status made = sys::make_directory(dir.view());
        lib::FixedString<sys::kMaxPath> run_path;
        run_path.format("%s/RUN.TXT", dir.view());
        // The previous run's file, if any: "disk-demo run N on <device>".
        char* const text = reinterpret_cast<char*>(demo.m_a.data());
        size_t size = 0;
        uint32_t run = 1;
        constexpr StringView kRunPrefix = "disk-demo run ";
        if (get_file(run_path.view(), Span<char>{text, 64}, size) == sys::Status::kOk &&
            size > kRunPrefix.size()) {
            const StringView found{text, size};
            uint32_t previous = 0;
            for (size_t c = kRunPrefix.size(); c < size && text[c] >= '0' && text[c] <= '9'; ++c) {
                previous = previous * 10 + static_cast<uint32_t>(text[c] - '0');
            }
            check(demo, found.substr(0, kRunPrefix.size()) == kRunPrefix && previous != 0,
                  "%s: run %u's RUN.TXT is there: \"%s\"", device, previous,
                  found.substr(0, size - 1));
            run = previous + 1;
        }
        lib::FixedString<64> line;
        line.format("disk-demo run %u on %s\n", run, device);
        check(demo,
              (made == sys::Status::kOk || made == sys::Status::kExists) &&
                  put_file(run_path.view(), line.view()) == sys::Status::kOk,
              "%s: %s written", device, run_path.view());
        // A file of many clusters: written in one call, read back whole.
        char* const data = reinterpret_cast<char*>(demo.m_b.data());
        for (size_t c = 0; c < kFileBytes; ++c) {
            data[c] = static_cast<char>('a' + (c * 7 + run) % 26);
            if (c % 64 == 63) {
                data[c] = '\n';
            }
        }
        lib::FixedString<sys::kMaxPath> data_path;
        data_path.format("%s/DATA.TXT", dir.view());
        const sys::Status put = put_file(data_path.view(), StringView{data, kFileBytes});
        memset(text, 0, kFileBytes);
        const sys::Status got = get_file(data_path.view(), Span<char>{text, kFileBytes}, size);
        check(demo,
              put == sys::Status::kOk && got == sys::Status::kOk && size == kFileBytes &&
                  memcmp(text, data, kFileBytes) == 0,
              "%s: DATA.TXT, %u KiB, written and read back through FAT32", device,
              kFileBytes >> 10);
        if (first_data.view().empty()) {
            first_data.append(data_path.view());
        } else {
            // From one DMA volume to another, through the file services.
            size_t copied = 0;
            const sys::Status from = get_file(first_data.view(), Span<char>{data, kFileBytes}, copied);
            lib::FixedString<sys::kMaxPath> copy_path;
            copy_path.format("%s/COPY.TXT", dir.view());
            const sys::Status to = put_file(copy_path.view(), StringView{data, copied});
            const sys::Status back = get_file(copy_path.view(), Span<char>{text, kFileBytes}, size);
            check(demo,
                  from == sys::Status::kOk && to == sys::Status::kOk && back == sys::Status::kOk &&
                      size == copied && memcmp(text, data, size) == 0,
                  "%s copied to %s (%u KiB), identical", first_data.view(), copy_path.view(),
                  copied >> 10);
        }
    }
    check(demo, sys::sync(0) == sys::Status::kOk, "%u FAT32 volumes on DMA disks used; synced",
          volumes);
}

// ---- 4. An error disk ------------------------------------------------------------------

void error_disk(Demo& demo, const Disk& disk) {
    const StringView name = disk.m_name.view();
    const block::QueueStats before = queue_of(disk.m_id);
    const Span<uint8_t> sector = demo.m_a.subspan(0, disk.m_sector_size);
    const io::Result bad = io::read_sectors(disk.m_id, kBadLba, 1, sector);
    const block::QueueStats after = queue_of(disk.m_id);
    check(demo,
          bad.m_status == io::Status::kDeviceError && bad.m_device == block::Status::kIoError &&
              bad.m_lba == kBadLba,
          "%s: sector %u, which QEMU fails: %s (device: %s) at sector %u", name, kBadLba,
          io::status_name(bad.m_status), block::status_name(bad.m_device), bad.m_lba);
    check(demo, after.m_failed > before.m_failed && after.m_timeouts == before.m_timeouts,
          "%s: the failure came back as an error, not a timeout (%u failed, %u resets)", name,
          after.m_failed - before.m_failed, after.m_recoveries - before.m_recoveries);
    const io::Result next = io::read_sectors(disk.m_id, kBadLba + 1, 1, sector);
    const io::Result again = io::read_sectors(disk.m_id, 0, 1, sector);
    check(demo,
          next.ok() && again.ok() && starts_with(view(sector), kErrorSignature) &&
              !queue_of(disk.m_id).m_offline,
          "%s: the next reads work: the device is still in service", name);
}

// ---- The run -------------------------------------------------------------------------

// Static: about 500 bytes, near the stack-object limit.
constinit Demo g_demo;

void run_demo(void*) {
    Demo& demo = g_demo;
    demo.m_cases = 0;
    demo.m_passed = 0;
    demo.m_disk_count = 0;
    log::info("disk-demo: the VirtIO block and AHCI drivers (ROADMAP 11)");
    void* a = heap::kmalloc(kPatternBytes, 64);
    void* b = heap::kmalloc(kPatternBytes, 64);
    if (a == nullptr || b == nullptr) {
        check(demo, false, "memory for the demonstration's buffers");
    } else {
        demo.m_a = Span<uint8_t>{static_cast<uint8_t*>(a), kPatternBytes};
        demo.m_b = Span<uint8_t>{static_cast<uint8_t*>(b), kPatternBytes};
        inventory(demo);
        for (size_t i = 0; i < demo.m_disk_count; ++i) {
            if (demo.m_disks[i].m_scratch) {
                scratch_disk(demo, demo.m_disks[i]);
            }
        }
        fat32_volumes(demo);
        for (size_t i = 0; i < demo.m_disk_count; ++i) {
            if (demo.m_disks[i].m_error) {
                error_disk(demo, demo.m_disks[i]);
            }
        }
        for (size_t i = 0; i < demo.m_disk_count; ++i) {
            const Disk& disk = demo.m_disks[i];
            const block::QueueStats q = queue_of(disk.m_id);
            log::info("disk-demo: %s queue: %u requests, %u by interrupt, %u polled, %u failed, "
                      "%u timeouts, %u resets, at most %u in flight",
                      disk.m_name.view(), q.m_completed, q.m_by_interrupt, q.m_by_polling,
                      q.m_failed, q.m_timeouts, q.m_recoveries, q.m_max_in_flight);
        }
    }
    heap::kfree(b);
    heap::kfree(a);
    if (demo.m_passed == demo.m_cases) {
        log::info("disk-demo: %u of %u checks passed", demo.m_passed, demo.m_cases);
    } else {
        log::warn("disk-demo: %u of %u checks passed", demo.m_passed, demo.m_cases);
    }
}

}  // namespace

void start_disk_demo() {
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    if (const proc::Status status = proc::spawn("disk-demo", &run_demo, nullptr, pid, thread);
        status != proc::Status::kOk) {
        log::warn("disk-demo: not started: %s", proc::status_name(status));
        return;
    }
    log::info("disk-demo: process %u started (\"diskdemo\" on the command line)", pid);
}

}  // namespace valk::storage
