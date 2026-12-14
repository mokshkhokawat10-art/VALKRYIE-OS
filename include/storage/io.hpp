#pragma once

// The storage I/O manager (ROADMAP 9.3, ARCHITECTURE.md §7): the one way in
// for code that reads and writes block devices: the system services, the
// partition registry (storage/partitions.hpp), file systems to come. It
// works on registered devices by id, through the block layer
// (drivers/block_device.hpp), whose per-request checks still apply, and adds:
//
// - Transfers of any length up to kMaxTransferBytes per call, split into
//   requests of at most kMaxRequestSectors.
// - Byte ranges at any offset. Partial sectors go through a scratch sector
//   of the disk's own (static, one per lock) and are written back by
//   read-modify-write; whole sectors move straight into the caller's buffer.
// - Every argument checked before the first request: a refused call reaches
//   neither the device nor the buffer.
// - A lock per physical device, which its partitions share, held for the
//   whole call: two calls on one disk never interleave, so a read-modify-write
//   cannot lose another thread's bytes. A waiting thread gives up after its
//   timeout (kLockTimeout), and a lock whose holder ended is taken over, so no
//   wait is indefinite. The lock is recursive, and DeviceGuard holds it across
//   several calls. Below it the ATA driver still serializes each channel's
//   commands (ROADMAP 9.2).
// - A Result naming what failed, where and how much was done; per-device
//   counters and the last error.
//
// Not atomic across sectors: a call that fails part way leaves the sectors
// before the failure written (Result::m_done says how many). Not for
// interrupt context: calls may sleep. Nothing here allocates.

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "storage/registry.hpp"

namespace valk::storage::io {

// The most one call moves: bounds how long it holds the disk's lock.
inline constexpr uint64_t kMaxTransferBytes = uint64_t{4} << 20;
// How long a call waits for a disk another thread holds.
inline constexpr uint64_t kLockTimeoutMs = 10'000;

enum class Status : uint8_t {
    kOk,
    kNotReady,       // the registry does not exist yet
    kNotFound,       // no registered device has this id or name
    kZeroLength,     // a call for no sectors or no bytes
    kTooLarge,       // more than kMaxTransferBytes in one call
    kOutOfRange,     // past the end of the device (of the partition, for one)
    kBadBufferSize,  // the buffer is not count * sector size bytes
    kBadBuffer,      // null, outside kernel memory, or wrapping past 2^64
    kReadOnly,       // a write to a read-only device
    kDeviceError,    // the device failed a request: Result::m_device says how
    kLockTimeout,    // another thread held the disk for the whole timeout
};

[[nodiscard]] constexpr lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNotReady:
        return "storage not ready";
    case Status::kNotFound:
        return "no such device";
    case Status::kZeroLength:
        return "zero-length transfer";
    case Status::kTooLarge:
        return "transfer too large";
    case Status::kOutOfRange:
        return "out of range";
    case Status::kBadBufferSize:
        return "buffer size does not match the request";
    case Status::kBadBuffer:
        return "invalid buffer";
    case Status::kReadOnly:
        return "device is read-only";
    case Status::kDeviceError:
        return "device error";
    case Status::kLockTimeout:
        return "device busy (lock timeout)";
    }
    return "unknown status";
}

struct Result {
    Status m_status = Status::kOk;
    // kDeviceError: the device's status (kIoError, kTimeout, ...).
    drivers::block::Status m_device = drivers::block::Status::kOk;
    // kDeviceError: the first sector of the request that failed.
    uint64_t m_lba = 0;
    // Sectors (sector calls) or bytes (byte calls) moved before a failure;
    // the whole length on success.
    uint64_t m_done = 0;

    [[nodiscard]] constexpr bool ok() const { return m_status == Status::kOk; }
};

// One device's counters, since the manager first saw it.
struct Counters {
    uint64_t m_reads = 0;          // read calls that succeeded
    uint64_t m_writes = 0;         // write calls that succeeded
    uint64_t m_flushes = 0;
    uint64_t m_bytes_read = 0;
    uint64_t m_bytes_written = 0;
    uint64_t m_requests = 0;       // block-layer requests issued
    uint64_t m_partial_writes = 0;  // partial sectors written by read-modify-write
    uint64_t m_refused = 0;        // calls refused by the checks
    uint64_t m_errors = 0;         // calls a device error ended
    uint64_t m_lock_timeouts = 0;  // calls that gave up waiting for the disk
};

// A disk's lock (shared by its partitions).
struct LockCounters {
    uint64_t m_acquired = 0;
    uint64_t m_waits = 0;      // acquisitions that found it held by another thread
    uint64_t m_timeouts = 0;
    uint64_t m_takeovers = 0;  // taken from a thread that had ended
};

struct DeviceInfo {
    DeviceId m_id = kNoDevice;
    DeviceName m_name;
    drivers::block::Kind m_kind = drivers::block::Kind::kRam;
    lib::StringView m_model;
    drivers::block::Geometry m_geometry;
    drivers::block::Capabilities m_capabilities = 0;
    drivers::block::Stats m_block;  // the block layer's counters
    // The physical device whose lock this one uses: itself, or a partition's
    // parent; and where a partition starts on it (0 otherwise).
    DeviceId m_disk = kNoDevice;
    DeviceName m_disk_name;
    uint64_t m_disk_start = 0;
    Counters m_counters;
    LockCounters m_lock;  // the disk's lock
    Result m_last_error;  // the last call that failed (refused, device error, timeout)
    uint64_t m_last_error_ms = 0;  // its time since boot (timer::uptime_ms())

    [[nodiscard]] bool is_partition() const { return m_kind == drivers::block::Kind::kPartition; }
};

// The registered devices, in id order (storage/registry.hpp).
[[nodiscard]] size_t device_count();
[[nodiscard]] bool device_at(size_t index, DeviceInfo& out);
[[nodiscard]] Status device_info(DeviceId id, DeviceInfo& out);
[[nodiscard]] Status find(lib::StringView name, DeviceId& id);

// `count` sectors from `lba` into `buffer` (exactly count * sector size bytes).
[[nodiscard]] Result read_sectors(DeviceId id, uint64_t lba, uint64_t count,
                                  lib::Span<uint8_t> buffer);
// `data` (exactly count * sector size bytes) to `count` sectors from `lba`.
[[nodiscard]] Result write_sectors(DeviceId id, uint64_t lba, uint64_t count,
                                   lib::Span<const uint8_t> data);
// `out.size()` bytes from byte `offset` of the device.
[[nodiscard]] Result read_bytes(DeviceId id, uint64_t offset, lib::Span<uint8_t> out);
// `data` at byte `offset`; the rest of a partly covered sector is kept.
[[nodiscard]] Result write_bytes(DeviceId id, uint64_t offset, lib::Span<const uint8_t> data);
// Makes completed writes durable (FLUSH CACHE on an ATA disk).
[[nodiscard]] Result flush(DeviceId id);

// Holds a device's disk lock across several calls of the holding thread, as a
// file system's multi-step update will. The thread's own calls go through
// (the lock is recursive); other threads wait. Holds the device open, so it
// cannot be unregistered meanwhile. A local object: released at scope end.
class DeviceGuard {
public:
    DeviceGuard() = default;
    ~DeviceGuard() { release(); }
    DeviceGuard(const DeviceGuard&) = delete;
    DeviceGuard& operator=(const DeviceGuard&) = delete;

    // kOk, kNotReady, kNotFound or kLockTimeout. The guard must be free.
    [[nodiscard]] Status acquire(DeviceId id, uint64_t timeout_ms = kLockTimeoutMs);
    void release();
    [[nodiscard]] bool held() const { return m_id != kNoDevice; }

private:
    DeviceId m_id = kNoDevice;
    size_t m_lock = 0;
};

}  // namespace valk::storage::io
