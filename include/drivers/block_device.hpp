#pragma once

// The block device interface (ROADMAP 9.1, ARCHITECTURE.md §7): what every
// storage backend implements: the RAM disk (drivers/ram_disk.hpp), ATA/IDE
// PIO disks (drivers/ata.hpp, 9.2), partitions of them (drivers/partition.hpp,
// 9.3), VirtIO block disks (drivers/virtio_blk.hpp, 11.5) and SATA disks behind
// AHCI (drivers/ahci.hpp, 11.9). A device is an array of
// equal-sized sectors addressed by a 64-bit LBA; a request moves whole sectors
// between the device and a buffer its caller owns.
//
// The public calls (init, read, write, flush) are not virtual. They check each
// request here, once for every backend, before the backend's do_*() hook sees
// it: the device is initialized and present, a write is not aimed at a
// read-only device, the sectors lie inside the device (check_request()), and
// the buffer is exactly count * sector size bytes of kernel memory that does
// not wrap around the address space and that the backend accepts (the RAM disk
// refuses its own storage). A backend therefore never sees a request it could
// turn into an access outside its device or outside the caller's buffer.
//
// Synchronous: a call returns when the transfer is over. The counters change
// with interrupts off; whether a device takes requests from several threads at
// once is its backend's business: the ATA driver serializes each channel's
// commands (ROADMAP 9.2), the RAM disk copies memory and leaves overlapping
// writes to its callers (ARCHITECTURE.md §7). The DMA backends of ROADMAP 11
// (VirtIO block, AHCI) are asynchronous underneath: a call becomes several
// requests in flight at once, the calling thread sleeps until their
// interrupts, and other threads' calls are served meanwhile
// (drivers/request_queue.hpp). Nothing here allocates.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::block {

enum class Status : uint8_t {
    kOk,
    kNotInitialized,  // init() has not succeeded
    kNotPresent,      // init(): no device behind the backend
    kBadGeometry,     // init(): a sector size or count the interface cannot take
    kOffline,         // the device was available and is no longer (removed, failed)
    kZeroCount,       // a request for no sectors
    kTooManySectors,  // more than kMaxRequestSectors in one request
    kOutOfRange,      // a sector past the end of the device
    kBadBufferSize,   // the buffer is not exactly count * sector size bytes
    kBadBuffer,       // null, outside kernel memory, wrapping, or refused by the backend
    kReadOnly,        // a write to a read-only device
    kIoError,         // the device reported a failure
    kTimeout,         // the device did not answer in time
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNotInitialized:
        return "device not initialized";
    case Status::kNotPresent:
        return "no device present";
    case Status::kBadGeometry:
        return "unsupported sector size or count";
    case Status::kOffline:
        return "device offline";
    case Status::kZeroCount:
        return "request for zero sectors";
    case Status::kTooManySectors:
        return "too many sectors in one request";
    case Status::kOutOfRange:
        return "sector out of range";
    case Status::kBadBufferSize:
        return "buffer size does not match the request";
    case Status::kBadBuffer:
        return "invalid buffer";
    case Status::kReadOnly:
        return "device is read-only";
    case Status::kIoError:
        return "I/O error";
    case Status::kTimeout:
        return "device timeout";
    }
    return "unknown status";
}

// The backend families: kRam (9.1), kAtaPio (9.2), kPartition (9.3), kVirtio
// (11.5) and kAhci (11.9). The registry names a device after its kind (ram0,
// ata0, vblk0, sata0) unless it is registered under a name of its own, as
// partitions are (ata0p1).
enum class Kind : uint8_t {
    kRam,
    kAtaPio,
    kAhci,
    kVirtio,
    kPartition,  // a window of another device (drivers/partition.hpp)
};

inline constexpr size_t kKindCount = 5;

[[nodiscard]] constexpr lib::StringView kind_name(Kind kind) {
    switch (kind) {
    case Kind::kRam:
        return "RAM disk";
    case Kind::kAtaPio:
        return "ATA/IDE (PIO)";
    case Kind::kAhci:
        return "AHCI/SATA";
    case Kind::kVirtio:
        return "VirtIO block";
    case Kind::kPartition:
        return "partition";
    }
    return "unknown";
}

// The prefix of the registry's device names.
[[nodiscard]] constexpr lib::StringView kind_prefix(Kind kind) {
    switch (kind) {
    case Kind::kRam:
        return "ram";
    case Kind::kAtaPio:
        return "ata";
    case Kind::kAhci:
        return "sata";
    case Kind::kVirtio:
        return "vblk";
    case Kind::kPartition:
        return "part";
    }
    return "blk";
}

// What a device can do, as a bit set. A device without kCapabilityWrite is
// read-only: write() refuses every request before the backend sees it.
using Capabilities = uint32_t;
inline constexpr Capabilities kCapabilityRead = 1u << 0;
inline constexpr Capabilities kCapabilityWrite = 1u << 1;
inline constexpr Capabilities kCapabilityFlush = 1u << 2;       // a write cache that flush() empties
inline constexpr Capabilities kCapabilityRemovable = 1u << 3;   // the medium can go (available())
inline constexpr Capabilities kCapabilityDma = 1u << 4;         // transfers by DMA, not the CPU
inline constexpr Capabilities kCapabilityInterrupts = 1u << 5;  // completion by IRQ, not polling

// Sector sizes: powers of two from 512 (ATA, VirtIO) to 4096 (4Kn disks).
inline constexpr uint32_t kMinSectorSize = 512;
inline constexpr uint32_t kMaxSectorSize = 4096;
// LBA48's limit. With at most 4096-byte sectors a byte offset stays below 2^60.
inline constexpr uint64_t kMaxSectorCount = uint64_t{1} << 48;
// Sectors in one request: at most 512 KiB moved by one call, which bounds the
// time a call takes and the bounce buffer a DMA backend needs.
inline constexpr uint32_t kMaxRequestSectors = 128;

struct Geometry {
    uint32_t m_sector_size = 0;   // bytes; is_valid_sector_size()
    uint64_t m_sector_count = 0;  // 1 to kMaxSectorCount
};

[[nodiscard]] constexpr bool is_valid_sector_size(uint32_t size) {
    return size >= kMinSectorSize && size <= kMaxSectorSize && (size & (size - 1)) == 0;
}

[[nodiscard]] constexpr bool is_valid(const Geometry& geometry) {
    return is_valid_sector_size(geometry.m_sector_size) && geometry.m_sector_count != 0 &&
           geometry.m_sector_count <= kMaxSectorCount;
}

// log2 of a valid sector size: byte counts are shifts, never divisions (a
// 64-bit division calls a libgcc helper on i686; CLAUDE.md).
[[nodiscard]] constexpr uint32_t sector_shift(uint32_t sector_size) {
    return static_cast<uint32_t>(__builtin_ctz(sector_size));
}

// Whether a request for `count` sectors from `lba` with a buffer of
// `buffer_bytes` fits `geometry` (which is_valid()). kOk, kZeroCount,
// kTooManySectors, kOutOfRange (overflow-safe: lba + count is never
// computed) or kBadBufferSize.
[[nodiscard]] constexpr Status check_request(const Geometry& geometry, uint64_t lba,
                                             uint64_t count, uint64_t buffer_bytes) {
    if (count == 0) {
        return Status::kZeroCount;
    }
    if (count > kMaxRequestSectors) {
        return Status::kTooManySectors;
    }
    if (lba >= geometry.m_sector_count || count > geometry.m_sector_count - lba) {
        return Status::kOutOfRange;
    }
    if (buffer_bytes != count << sector_shift(geometry.m_sector_size)) {
        return Status::kBadBufferSize;
    }
    return Status::kOk;
}

// What init() learns about a device.
struct Info {
    Kind m_kind = Kind::kRam;
    lib::StringView m_model;  // static text, such as the ATA model string
    Geometry m_geometry;
    Capabilities m_capabilities = 0;
};

// Counters of one device's requests since init().
struct Stats {
    uint64_t m_reads = 0;            // read requests served
    uint64_t m_writes = 0;           // write requests served
    uint64_t m_sectors_read = 0;
    uint64_t m_sectors_written = 0;
    uint64_t m_refused = 0;          // requests the checks refused before the backend
    uint64_t m_errors = 0;           // requests the backend failed
};

// The request queue of a backend that serves requests asynchronously, by DMA
// and interrupts (ROADMAP 11.6, drivers/request_queue.hpp): the VirtIO block
// and AHCI drivers. Kept by the queue; queue_stats() returns a copy.
struct QueueStats {
    uint64_t m_submitted = 0;     // slots handed to the device
    uint64_t m_completed = 0;     // completions accepted
    uint64_t m_by_interrupt = 0;  // of them, found by the interrupt handler
    uint64_t m_by_polling = 0;    // found by a waiting thread (at boot, or a lost interrupt)
    uint64_t m_failed = 0;        // slots that ended with an error
    uint64_t m_timeouts = 0;      // waits that ran out of time
    uint64_t m_recoveries = 0;    // the backend's recover(): resets
    uint64_t m_bogus = 0;         // completions for no slot in flight, ignored
    uint32_t m_in_flight = 0;
    uint32_t m_max_in_flight = 0;
    uint32_t m_slots = 0;
    uint32_t m_chunk_bytes = 0;
    bool m_offline = false;
};

class BlockDevice {
public:
    BlockDevice(const BlockDevice&) = delete;
    BlockDevice& operator=(const BlockDevice&) = delete;

    // Brings the device up through the backend's do_init(): probes the
    // hardware, or checks the RAM disk's memory, and learns the geometry.
    // kOk at once if it is up already; may be tried again after a failure.
    [[nodiscard]] Status init();

    [[nodiscard]] bool initialized() const { return m_initialized; }
    // Initialized, and the backend still reports the device present.
    [[nodiscard]] bool available() const;

    // Valid after init().
    [[nodiscard]] const Info& info() const { return m_info; }
    [[nodiscard]] uint32_t sector_size() const { return m_info.m_geometry.m_sector_size; }
    [[nodiscard]] uint64_t sector_count() const { return m_info.m_geometry.m_sector_count; }
    [[nodiscard]] Capabilities capabilities() const { return m_info.m_capabilities; }
    [[nodiscard]] bool has(Capabilities capability) const {
        return (m_info.m_capabilities & capability) == capability;
    }
    [[nodiscard]] bool read_only() const { return !has(kCapabilityWrite); }
    // A copy of the counters, taken with interrupts off.
    [[nodiscard]] Stats stats() const;
    // The backend's request queue, if it has one (VirtIO, AHCI; a partition
    // answers for its disk): false otherwise.
    [[nodiscard]] bool queue_stats(QueueStats& out) const { return do_queue_stats(out); }

    // Copies `count` sectors from `lba` into `buffer`, which must be exactly
    // count * sector_size() bytes. On any status but kOk from the checks the
    // buffer is untouched; after kIoError or kTimeout its contents are undefined.
    [[nodiscard]] Status read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer);
    // Copies `data`, exactly count * sector_size() bytes, to `count` sectors from `lba`.
    [[nodiscard]] Status write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data);
    // Makes every completed write durable. kOk at once without kCapabilityFlush.
    [[nodiscard]] Status flush();

protected:
    constexpr BlockDevice() = default;
    // Not virtual: devices are never destroyed through a BlockDevice pointer.
    ~BlockDevice() = default;

    // The backend's hooks. do_init() fills `info`; the others are called only
    // with requests the checks above passed.
    [[nodiscard]] virtual Status do_init(Info& info) = 0;
    [[nodiscard]] virtual Status do_read(uint64_t lba, uint32_t count,
                                         lib::Span<uint8_t> buffer) = 0;
    [[nodiscard]] virtual Status do_write(uint64_t lba, uint32_t count,
                                          lib::Span<const uint8_t> data) = 0;
    [[nodiscard]] virtual Status do_flush() { return Status::kOk; }
    // Whether the medium is there: a removable or hot-unplugged device says no.
    [[nodiscard]] virtual bool do_present() const { return true; }
    // Whether the backend can use the buffer at [start, start + size), which
    // the checks found in kernel memory. The RAM disk refuses its own storage.
    [[nodiscard]] virtual bool do_accepts_buffer(uintptr_t start, size_t size) const {
        static_cast<void>(start);
        static_cast<void>(size);
        return true;
    }
    [[nodiscard]] virtual bool do_queue_stats(QueueStats& out) const {
        static_cast<void>(out);
        return false;
    }

private:
    // The checks every read and write passes before its hook.
    [[nodiscard]] Status check(uint64_t lba, uint32_t count, const void* buffer, size_t size,
                               bool write) const;

    Info m_info;
    Stats m_stats;
    bool m_initialized = false;
};

}  // namespace valk::drivers::block
