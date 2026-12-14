// The storage I/O manager (ROADMAP 9.3, storage/io.hpp).

#include "storage/io.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "drivers/block_device.hpp"
#include "drivers/partition.hpp"
#include "interrupts/irq.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/layout.hpp"
#include "process/scheduler.hpp"
#include "storage/registry.hpp"
#include "time/timer.hpp"

namespace valk::storage::io {

namespace {

namespace block = drivers::block;

// How often a waiting thread checks that the holder still exists.
constexpr uint64_t kOwnerCheckMs = 100;
// DeviceGuards one thread may hold at once on one disk.
constexpr size_t kMaxGuards = 4;
// Partitions of partitions do not exist; the walk to the disk stops here.
constexpr size_t kMaxNesting = 4;

// A physical device's lock, and the scratch sector that partial-sector
// transfers on it use while holding it. A slot is bound to a device on first
// use and freed for another once that device has gone.
struct DiskLock {
    const block::BlockDevice* m_device = nullptr;  // nullptr: free
    sched::ThreadId m_owner = 0;
    uint32_t m_depth = 0;    // 0: not held
    uint32_t m_waiting = 0;  // threads waiting for it
    sched::WaitQueue m_waiters;
    DeviceId m_guards[kMaxGuards] = {};  // devices the holder's DeviceGuards keep open
    uint32_t m_guard_count = 0;
    LockCounters m_counters;
    alignas(64) uint8_t m_scratch[block::kMaxSectorSize] = {};
};

// One device's counters, kept by id.
struct Record {
    DeviceId m_id = kNoDevice;
    Counters m_counters;
    Result m_last_error;
    uint64_t m_last_error_ms = 0;
};

struct Manager {
    DiskLock m_locks[kMaxDevices];
    Record m_records[kMaxDevices];
};

constinit Manager manager;

enum class Op : uint8_t {
    kRead,
    kWrite,
    kFlush,
    kGuard,  // DeviceGuard::acquire()
};

lib::StringView op_name(Op op) {
    switch (op) {
    case Op::kRead:
        return "read";
    case Op::kWrite:
        return "write";
    case Op::kFlush:
        return "flush";
    case Op::kGuard:
        return "guard";
    }
    return "?";
}

// The physical device under `device` (itself unless it is a partition) and
// where `device` starts on it. Only drivers::block::Partition reports
// Kind::kPartition, so the cast is to its real type.
const block::BlockDevice* disk_of(const block::BlockDevice& device, uint64_t& start) {
    start = 0;
    const block::BlockDevice* current = &device;
    for (size_t depth = 0; depth < kMaxNesting; ++depth) {
        if (current->info().m_kind != block::Kind::kPartition) {
            return current;
        }
        const auto* const partition = static_cast<const block::Partition*>(current);
        VALK_ASSERT(partition->parent() != nullptr, "storage-io: a partition without a parent");
        start += partition->start();
        current = partition->parent();
    }
    VALK_ASSERT(false, "storage-io: partitions nested too deep");
    return current;
}

// Whether `disk` is the physical device of a registered device. With
// interrupts off: no device can go meanwhile.
bool disk_in_use(const block::BlockDevice* disk) {
    DeviceEntry entry;
    for (size_t i = 0; storage::device_at(i, entry); ++i) {
        uint64_t start = 0;
        if (disk_of(*entry.m_device, start) == disk) {
            return true;
        }
    }
    return false;
}

// The lock of `device`'s disk; binds a slot on first use. With interrupts off.
size_t lock_index(const block::BlockDevice& device) {
    uint64_t start = 0;
    const block::BlockDevice* const disk = disk_of(device, start);
    size_t free_slot = kMaxDevices;
    for (size_t i = 0; i < kMaxDevices; ++i) {
        const DiskLock& lock = manager.m_locks[i];
        if (lock.m_device == disk) {
            return i;
        }
        if (free_slot == kMaxDevices && lock.m_device == nullptr) {
            free_slot = i;
        }
    }
    if (free_slot == kMaxDevices) {
        // Every slot is bound: take one whose disk has gone.
        for (size_t i = 0; i < kMaxDevices && free_slot == kMaxDevices; ++i) {
            const DiskLock& lock = manager.m_locks[i];
            if (lock.m_depth == 0 && lock.m_waiting == 0 && !disk_in_use(lock.m_device)) {
                free_slot = i;
            }
        }
    }
    // At most kMaxDevices disks are registered, and this one is among them.
    VALK_ASSERT(free_slot != kMaxDevices, "storage-io: no lock slot left");
    DiskLock& lock = manager.m_locks[free_slot];
    lock.m_device = disk;
    lock.m_counters = LockCounters{};
    return free_slot;
}

// The lock of `device`'s disk if it has one, or nullptr. With interrupts off.
const DiskLock* find_lock(const block::BlockDevice& device) {
    uint64_t start = 0;
    const block::BlockDevice* const disk = disk_of(device, start);
    for (const DiskLock& lock : manager.m_locks) {
        if (lock.m_device == disk) {
            return &lock;
        }
    }
    return nullptr;
}

// The record of `id`, bound on first use to a free slot or one whose device
// has gone. With interrupts off.
Record& record_of(DeviceId id) {
    Record* reusable = nullptr;
    for (Record& record : manager.m_records) {
        if (record.m_id == id) {
            return record;
        }
        if (reusable == nullptr) {
            DeviceEntry entry;
            if (record.m_id == kNoDevice ||
                storage::lookup(record.m_id, entry) != storage::Status::kOk) {
                reusable = &record;
            }
        }
    }
    VALK_ASSERT(reusable != nullptr, "storage-io: no record slot left");
    *reusable = Record{};
    reusable->m_id = id;
    return *reusable;
}

bool thread_alive(sched::ThreadId id) {
    sched::ThreadInfo info;
    for (size_t i = 0; sched::thread_info(i, info); ++i) {
        if (info.m_id == id) {
            return info.m_state != sched::ThreadState::kTerminated;
        }
    }
    return false;
}

// Frees a lock whose holder ended without releasing it (a thread that left
// with a DeviceGuard, or one its process's end stopped): closes the devices
// its guards kept open. With interrupts off.
void take_over(DiskLock& lock) {
    log::warn("storage-io: disk lock taken over from thread %u, which ended holding it "
              "(%u guards)",
              lock.m_owner, lock.m_guard_count);
    for (uint32_t i = 0; i < lock.m_guard_count; ++i) {
        storage::close(lock.m_guards[i]);
    }
    lock.m_guard_count = 0;
    lock.m_depth = 0;
    ++lock.m_counters.m_takeovers;
}

// Takes `lock` for the calling thread: at once if it is free or the thread
// holds it, else after waiting at most `timeout_ms`. False on timeout. With
// interrupts off.
bool take(DiskLock& lock, uint64_t timeout_ms) {
    VALK_ASSERT(!irq::in_interrupt(), "storage-io: I/O in an interrupt handler");
    const sched::ThreadId self = sched::current_id();
    if (lock.m_depth != 0 && lock.m_owner == self) {
        ++lock.m_depth;
        return true;
    }
    if (lock.m_depth != 0) {
        ++lock.m_counters.m_waits;
        // Thread 0, and every thread before scheduling starts, cannot wait.
        const bool can_wait = sched::running() && self != 0;
        const uint64_t start = timer::uptime_ms();
        while (lock.m_depth != 0) {
            if (!thread_alive(lock.m_owner)) {
                take_over(lock);
                break;
            }
            const uint64_t waited = timer::uptime_ms() - start;
            if (!can_wait || waited >= timeout_ms) {
                ++lock.m_counters.m_timeouts;
                return false;
            }
            const uint64_t left = timeout_ms - waited;
            ++lock.m_waiting;
            const uint64_t slice = left < kOwnerCheckMs ? left : kOwnerCheckMs;
            static_cast<void>(sched::wait_for(lock.m_waiters, slice));
            --lock.m_waiting;
        }
    }
    lock.m_owner = self;
    lock.m_depth = 1;
    ++lock.m_counters.m_acquired;
    return true;
}

// Releases one level of `lock`. With interrupts off.
void give(DiskLock& lock) {
    VALK_ASSERT(lock.m_depth != 0 && lock.m_owner == sched::current_id(),
                "storage-io: disk lock released by a thread that does not hold it");
    if (--lock.m_depth == 0) {
        sched::wake_all(lock.m_waiters);
    }
}

bool buffer_ok(const void* buffer, size_t size) {
    // A pointer-to-integer cast, as in the block layer's own check.
    return buffer != nullptr && mm::is_kernel_range(reinterpret_cast<uintptr_t>(buffer), size);
}

// The checks of a sector call, in the block layer's order.
Status check_sectors(const block::BlockDevice& device, uint64_t lba, uint64_t count,
                     const void* buffer, size_t buffer_bytes, bool write) {
    if (write && device.read_only()) {
        return Status::kReadOnly;
    }
    if (count == 0) {
        return Status::kZeroLength;
    }
    const uint32_t shift = block::sector_shift(device.sector_size());
    if (count > (kMaxTransferBytes >> shift)) {
        return Status::kTooLarge;
    }
    if (lba >= device.sector_count() || count > device.sector_count() - lba) {
        return Status::kOutOfRange;
    }
    if (buffer_bytes != count << shift) {
        return Status::kBadBufferSize;
    }
    if (!buffer_ok(buffer, buffer_bytes)) {
        return Status::kBadBuffer;
    }
    return Status::kOk;
}

// The checks of a byte call.
Status check_bytes(const block::BlockDevice& device, uint64_t offset, const void* buffer,
                   size_t size, bool write) {
    if (write && device.read_only()) {
        return Status::kReadOnly;
    }
    if (size == 0) {
        return Status::kZeroLength;
    }
    if (size > kMaxTransferBytes) {
        return Status::kTooLarge;
    }
    const uint64_t total = device.sector_count() << block::sector_shift(device.sector_size());
    if (offset >= total || size > total - offset) {
        return Status::kOutOfRange;
    }
    if (!buffer_ok(buffer, size)) {
        return Status::kBadBuffer;
    }
    return Status::kOk;
}

// A failed block-layer request as a Result. The checks above leave the device
// nothing to refuse but a buffer it cannot use (a RAM disk's own storage).
Result device_failure(block::Status status, uint64_t lba, uint64_t done) {
    Result result;
    result.m_status = status == block::Status::kBadBuffer ? Status::kBadBuffer
                                                          : Status::kDeviceError;
    result.m_device = status;
    result.m_lba = lba;
    result.m_done = done;
    return result;
}

// What one call did, for the counters.
struct Work {
    uint64_t m_bytes = 0;
    uint64_t m_requests = 0;
    uint64_t m_partial_writes = 0;
};

// `count` sectors from `lba` into `out`, in requests of at most
// kMaxRequestSectors. m_done: the sectors read.
Result read_run(block::BlockDevice& device, uint64_t lba, uint64_t count, uint8_t* out,
                Work& work) {
    const uint32_t shift = block::sector_shift(device.sector_size());
    uint64_t done = 0;
    while (done < count) {
        const uint64_t left = count - done;
        const auto chunk = static_cast<uint32_t>(left < block::kMaxRequestSectors
                                                     ? left
                                                     : block::kMaxRequestSectors);
        ++work.m_requests;
        const block::Status status = device.read(
            lba + done, chunk, lib::Span<uint8_t>{out + (done << shift), size_t{chunk} << shift});
        if (status != block::Status::kOk) {
            return device_failure(status, lba + done, done);
        }
        done += chunk;
    }
    Result result;
    result.m_done = done;
    return result;
}

Result write_run(block::BlockDevice& device, uint64_t lba, uint64_t count, const uint8_t* data,
                 Work& work) {
    const uint32_t shift = block::sector_shift(device.sector_size());
    uint64_t done = 0;
    while (done < count) {
        const uint64_t left = count - done;
        const auto chunk = static_cast<uint32_t>(left < block::kMaxRequestSectors
                                                     ? left
                                                     : block::kMaxRequestSectors);
        ++work.m_requests;
        const block::Status status = device.write(
            lba + done, chunk,
            lib::Span<const uint8_t>{data + (done << shift), size_t{chunk} << shift});
        if (status != block::Status::kOk) {
            return device_failure(status, lba + done, done);
        }
        done += chunk;
    }
    Result result;
    result.m_done = done;
    return result;
}

// `out.size()` bytes from byte `offset`: whole sectors straight into `out`,
// partial ones through `scratch`. m_done: the bytes read.
Result read_range(block::BlockDevice& device, uint8_t* scratch, uint64_t offset,
                  lib::Span<uint8_t> out, Work& work) {
    const uint32_t size = device.sector_size();
    const uint32_t shift = block::sector_shift(size);
    size_t done = 0;
    while (done < out.size()) {
        const uint64_t position = offset + done;
        const uint64_t lba = position >> shift;
        const size_t within = static_cast<size_t>(position & (size - 1));
        const size_t left = out.size() - done;
        if (within == 0 && left >= size) {
            Result run = read_run(device, lba, left >> shift, out.data() + done, work);
            done += static_cast<size_t>(run.m_done << shift);
            if (!run.ok()) {
                run.m_done = done;
                return run;
            }
            continue;
        }
        ++work.m_requests;
        const block::Status status = device.read(lba, 1, lib::Span<uint8_t>{scratch, size});
        if (status != block::Status::kOk) {
            return device_failure(status, lba, done);
        }
        const size_t piece = size - within < left ? size - within : left;
        memcpy(out.data() + done, scratch + within, piece);
        done += piece;
    }
    Result result;
    result.m_done = done;
    return result;
}

// `data` at byte `offset`: whole sectors straight from `data`, partial ones
// by reading the sector into `scratch`, changing it and writing it back.
Result write_range(block::BlockDevice& device, uint8_t* scratch, uint64_t offset,
                   lib::Span<const uint8_t> data, Work& work) {
    const uint32_t size = device.sector_size();
    const uint32_t shift = block::sector_shift(size);
    size_t done = 0;
    while (done < data.size()) {
        const uint64_t position = offset + done;
        const uint64_t lba = position >> shift;
        const size_t within = static_cast<size_t>(position & (size - 1));
        const size_t left = data.size() - done;
        if (within == 0 && left >= size) {
            Result run = write_run(device, lba, left >> shift, data.data() + done, work);
            done += static_cast<size_t>(run.m_done << shift);
            if (!run.ok()) {
                run.m_done = done;
                return run;
            }
            continue;
        }
        ++work.m_requests;
        block::Status status = device.read(lba, 1, lib::Span<uint8_t>{scratch, size});
        if (status != block::Status::kOk) {
            return device_failure(status, lba, done);
        }
        const size_t piece = size - within < left ? size - within : left;
        memcpy(scratch + within, data.data() + done, piece);
        ++work.m_requests;
        status = device.write(lba, 1, lib::Span<const uint8_t>{scratch, size});
        if (status != block::Status::kOk) {
            return device_failure(status, lba, done);
        }
        ++work.m_partial_writes;
        done += piece;
    }
    Result result;
    result.m_done = done;
    return result;
}

// Counts a finished call against `id`.
void account(DeviceId id, Op op, const Result& result, const Work& work) {
    bool log_failure = false;
    {
        const arch::InterruptGuard guard;
        Record& record = record_of(id);
        Counters& counters = record.m_counters;
        counters.m_requests += work.m_requests;
        counters.m_partial_writes += work.m_partial_writes;
        if (op == Op::kRead) {
            counters.m_bytes_read += work.m_bytes;
        } else if (op == Op::kWrite) {
            counters.m_bytes_written += work.m_bytes;
        }
        switch (result.m_status) {
        case Status::kOk:
            if (op == Op::kRead) {
                ++counters.m_reads;
            } else if (op == Op::kWrite) {
                ++counters.m_writes;
            } else if (op == Op::kFlush) {
                ++counters.m_flushes;
            }
            break;
        case Status::kDeviceError:
            ++counters.m_errors;
            log_failure = true;
            break;
        case Status::kLockTimeout:
            ++counters.m_lock_timeouts;
            log_failure = true;
            break;
        default:
            ++counters.m_refused;
            break;
        }
        if (result.m_status != Status::kOk) {
            record.m_last_error = result;
            record.m_last_error_ms = timer::uptime_ms();
        }
    }
    if (log_failure) {
        log::warn("storage-io: device %u: %s failed: %s (device: %s), sector %u, %u done", id,
                  op_name(op), status_name(result.m_status), block::status_name(result.m_device),
                  result.m_lba, result.m_done);
    }
}

// One call's hold on a device: the registry handle (so that it cannot be
// unregistered meanwhile) and its disk's lock. Released at scope end.
class Hold {
public:
    Hold() = default;
    ~Hold() {
        if (m_lock != nullptr) {
            const arch::InterruptGuard guard;
            give(*m_lock);
        }
        if (m_device != nullptr) {
            storage::close(m_id);
        }
    }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;

    // Opens `id`: kOk, kNotReady or kNotFound.
    [[nodiscard]] Status open(DeviceId id) {
        if (!storage::ready()) {
            return Status::kNotReady;
        }
        block::BlockDevice* device = nullptr;
        if (storage::open(id, device) != storage::Status::kOk) {
            return Status::kNotFound;
        }
        m_id = id;
        m_device = device;
        return Status::kOk;
    }

    // Takes the disk's lock: kOk or kLockTimeout.
    [[nodiscard]] Status lock(uint64_t timeout_ms) {
        const arch::InterruptGuard guard;
        DiskLock& lock = manager.m_locks[lock_index(*m_device)];
        if (!take(lock, timeout_ms)) {
            return Status::kLockTimeout;
        }
        m_lock = &lock;
        return Status::kOk;
    }

    [[nodiscard]] block::BlockDevice& device() const { return *m_device; }
    [[nodiscard]] uint8_t* scratch() const { return m_lock->m_scratch; }

private:
    DeviceId m_id = kNoDevice;
    block::BlockDevice* m_device = nullptr;
    DiskLock* m_lock = nullptr;
};

Result refused(Status status) {
    Result result;
    result.m_status = status;
    return result;
}

}  // namespace

size_t device_count() {
    return storage::device_count();
}

bool device_at(size_t index, DeviceInfo& out) {
    DeviceEntry entry;
    if (!storage::ready() || !storage::device_at(index, entry)) {
        return false;
    }
    return device_info(entry.m_id, out) == Status::kOk;
}

Status device_info(DeviceId id, DeviceInfo& out) {
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    DeviceEntry entry;
    if (storage::lookup(id, entry) != storage::Status::kOk) {
        return Status::kNotFound;
    }
    Hold hold;
    if (const Status status = hold.open(id); status != Status::kOk) {
        return status;
    }
    const block::BlockDevice& device = hold.device();
    out = DeviceInfo{};
    out.m_id = id;
    out.m_name = entry.m_name;
    out.m_kind = device.info().m_kind;
    out.m_model = device.info().m_model;
    out.m_geometry = device.info().m_geometry;
    out.m_capabilities = device.capabilities();
    out.m_block = device.stats();
    const block::BlockDevice* const disk = disk_of(device, out.m_disk_start);
    DeviceEntry candidate;
    for (size_t i = 0; storage::device_at(i, candidate); ++i) {
        if (candidate.m_device == disk) {
            out.m_disk = candidate.m_id;
            out.m_disk_name = candidate.m_name;
            break;
        }
    }
    const arch::InterruptGuard guard;
    for (const Record& record : manager.m_records) {
        if (record.m_id == id) {
            out.m_counters = record.m_counters;
            out.m_last_error = record.m_last_error;
            out.m_last_error_ms = record.m_last_error_ms;
            break;
        }
    }
    if (const DiskLock* const lock = find_lock(device)) {
        out.m_lock = lock->m_counters;
    }
    return Status::kOk;
}

Status find(lib::StringView name, DeviceId& id) {
    id = kNoDevice;
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    DeviceEntry entry;
    if (storage::lookup(name, entry) != storage::Status::kOk) {
        return Status::kNotFound;
    }
    id = entry.m_id;
    return Status::kOk;
}

Result read_sectors(DeviceId id, uint64_t lba, uint64_t count, lib::Span<uint8_t> buffer) {
    Hold hold;
    if (const Status status = hold.open(id); status != Status::kOk) {
        return refused(status);
    }
    Work work;
    Result result = refused(check_sectors(hold.device(), lba, count, buffer.data(),
                                          buffer.size(), false));
    if (result.ok()) {
        result = refused(hold.lock(kLockTimeoutMs));
    }
    if (result.ok()) {
        result = read_run(hold.device(), lba, count, buffer.data(), work);
        work.m_bytes = result.m_done << block::sector_shift(hold.device().sector_size());
    }
    account(id, Op::kRead, result, work);
    return result;
}

Result write_sectors(DeviceId id, uint64_t lba, uint64_t count, lib::Span<const uint8_t> data) {
    Hold hold;
    if (const Status status = hold.open(id); status != Status::kOk) {
        return refused(status);
    }
    Work work;
    Result result = refused(check_sectors(hold.device(), lba, count, data.data(), data.size(),
                                          true));
    if (result.ok()) {
        result = refused(hold.lock(kLockTimeoutMs));
    }
    if (result.ok()) {
        result = write_run(hold.device(), lba, count, data.data(), work);
        work.m_bytes = result.m_done << block::sector_shift(hold.device().sector_size());
    }
    account(id, Op::kWrite, result, work);
    return result;
}

Result read_bytes(DeviceId id, uint64_t offset, lib::Span<uint8_t> out) {
    Hold hold;
    if (const Status status = hold.open(id); status != Status::kOk) {
        return refused(status);
    }
    Work work;
    Result result = refused(check_bytes(hold.device(), offset, out.data(), out.size(), false));
    if (result.ok()) {
        result = refused(hold.lock(kLockTimeoutMs));
    }
    if (result.ok()) {
        result = read_range(hold.device(), hold.scratch(), offset, out, work);
        work.m_bytes = result.m_done;
    }
    account(id, Op::kRead, result, work);
    return result;
}

Result write_bytes(DeviceId id, uint64_t offset, lib::Span<const uint8_t> data) {
    Hold hold;
    if (const Status status = hold.open(id); status != Status::kOk) {
        return refused(status);
    }
    Work work;
    Result result = refused(check_bytes(hold.device(), offset, data.data(), data.size(), true));
    if (result.ok()) {
        result = refused(hold.lock(kLockTimeoutMs));
    }
    if (result.ok()) {
        result = write_range(hold.device(), hold.scratch(), offset, data, work);
        work.m_bytes = result.m_done;
    }
    account(id, Op::kWrite, result, work);
    return result;
}

Result flush(DeviceId id) {
    Hold hold;
    if (const Status status = hold.open(id); status != Status::kOk) {
        return refused(status);
    }
    Work work;
    Result result = refused(hold.lock(kLockTimeoutMs));
    if (result.ok()) {
        ++work.m_requests;
        if (const block::Status status = hold.device().flush(); status != block::Status::kOk) {
            result = device_failure(status, 0, 0);
        }
    }
    account(id, Op::kFlush, result, work);
    return result;
}

Status DeviceGuard::acquire(DeviceId id, uint64_t timeout_ms) {
    VALK_ASSERT(!held(), "storage-io: DeviceGuard acquired twice");
    if (!storage::ready()) {
        return Status::kNotReady;
    }
    block::BlockDevice* device = nullptr;
    if (storage::open(id, device) != storage::Status::kOk) {
        return Status::kNotFound;
    }
    bool taken = false;
    {
        const arch::InterruptGuard guard;
        const size_t index = lock_index(*device);
        DiskLock& lock = manager.m_locks[index];
        taken = take(lock, timeout_ms);
        if (taken) {
            VALK_ASSERT(lock.m_guard_count < kMaxGuards,
                        "storage-io: DeviceGuards nested too deep");
            lock.m_guards[lock.m_guard_count++] = id;
            m_id = id;
            m_lock = index;
        }
    }
    if (!taken) {
        storage::close(id);
        Result result;
        result.m_status = Status::kLockTimeout;
        account(id, Op::kGuard, result, Work{});
        return Status::kLockTimeout;
    }
    return Status::kOk;
}

void DeviceGuard::release() {
    if (!held()) {
        return;
    }
    {
        const arch::InterruptGuard guard;
        DiskLock& lock = manager.m_locks[m_lock];
        for (uint32_t i = lock.m_guard_count; i-- > 0;) {
            if (lock.m_guards[i] == m_id) {
                for (uint32_t j = i; j + 1 < lock.m_guard_count; ++j) {
                    lock.m_guards[j] = lock.m_guards[j + 1];
                }
                --lock.m_guard_count;
                break;
            }
        }
        give(lock);
    }
    storage::close(m_id);
    m_id = kNoDevice;
}

}  // namespace valk::storage::io
