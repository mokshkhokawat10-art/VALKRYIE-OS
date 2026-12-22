// Asynchronous, interrupt-driven requests of a DMA storage controller (ROADMAP
// 11.6, include/drivers/request_queue.hpp).

#include "drivers/request_queue.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "drivers/block_device.hpp"
#include "drivers/driver.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"

namespace valk::drivers::block {

namespace {

// How long a thread waits for a recovery another thread runs. Longer than any
// backend's recover() can take: a port or device reset with its waits.
constexpr uint32_t kRecoveryWaitMs = 60'000;

}  // namespace

void RequestQueue::init(QueueBackend& backend, PciDevice& device, const DmaBuffer& pool,
                        size_t slots, uint32_t chunk_bytes, uint32_t sector_size,
                        uint32_t timeout_ms) {
    VALK_ASSERT(slots >= 1 && slots <= kMaxSlots && is_valid_sector_size(sector_size) &&
                    chunk_bytes >= sector_size && (chunk_bytes & (sector_size - 1)) == 0 &&
                    pool.m_bytes.size() >= slots * size_t{chunk_bytes} && timeout_ms != 0,
                "request-queue: bad configuration");
    clear();
    const arch::InterruptGuard guard;
    m_backend = &backend;
    m_device = &device;
    m_pool = pool;
    m_slot_count = slots;
    m_chunk_bytes = chunk_bytes;
    m_sector_shift = sector_shift(sector_size);
    m_timeout_ms = timeout_ms;
    m_stats.m_slots = static_cast<uint32_t>(slots);
    m_stats.m_chunk_bytes = chunk_bytes;
}

void RequestQueue::clear() {
    const arch::InterruptGuard guard;
    m_backend = nullptr;
    m_device = nullptr;
    m_pool = DmaBuffer{};
    m_slot_count = 0;
    m_chunk_bytes = 0;
    m_timeout_ms = 0;
    for (Slot& slot : m_slots) {
        slot = Slot{};
    }
    m_recovering = false;
    m_recovery_requested = false;
    m_offline = false;
    m_in_interrupt = false;
    m_woke = false;
    m_stats = QueueStats{};
}

bool RequestQueue::offline() const {
    const arch::InterruptGuard guard;
    return m_offline;
}

Status RequestQueue::read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer) {
    return transfer(Op::kRead, lba, count, buffer.data(), nullptr);
}

Status RequestQueue::write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data) {
    return transfer(Op::kWrite, lba, count, nullptr, data.data());
}

Status RequestQueue::flush(uint32_t timeout_ms) {
    if (!ready()) {
        return Status::kNotInitialized;
    }
    size_t slot = 0;
    if (Status failure = Status::kOk; !reserve(slot, true, failure)) {
        return failure;
    }
    SlotRequest request;
    request.m_op = Op::kFlush;
    if (const Status status = start(slot, request); status != Status::kOk) {
        release(slot);
        return status;
    }
    const Status status = finish(slot, timeout_ms);
    release(slot);
    return status;
}

Status RequestQueue::command(uint8_t code, lib::Span<uint8_t> out, uint32_t timeout_ms) {
    if (!ready()) {
        return Status::kNotInitialized;
    }
    if (out.empty() || out.size() > m_chunk_bytes) {
        return Status::kBadBufferSize;
    }
    size_t slot = 0;
    if (Status failure = Status::kOk; !reserve(slot, true, failure)) {
        return failure;
    }
    // Zeroed first: a device that writes less leaves no stale bytes behind.
    memset(bounce(slot).data(), 0, out.size());
    SlotRequest request;
    request.m_op = Op::kCommand;
    request.m_command = code;
    request.m_bytes = static_cast<uint32_t>(out.size());
    request.m_bus = bounce_bus(slot);
    if (const Status status = start(slot, request); status != Status::kOk) {
        release(slot);
        return status;
    }
    const Status status = finish(slot, timeout_ms);
    if (status == Status::kOk) {
        memcpy(out.data(), bounce(slot).data(), out.size());
    }
    release(slot);
    return status;
}

// Hands out chunks while slots are free, then waits for the oldest: the
// device always has as many of this call's chunks as it can take.
Status RequestQueue::transfer(Op op, uint64_t lba, uint32_t count, uint8_t* into,
                              const uint8_t* from) {
    if (!ready()) {
        return Status::kNotInitialized;
    }
    struct Pending {
        size_t m_slot = 0;
        uint32_t m_first = 0;  // sectors into the request
        uint32_t m_sectors = 0;
    };
    const uint32_t chunk_sectors = m_chunk_bytes >> m_sector_shift;
    Pending pending[kMaxSlots] = {};
    size_t head = 0;
    size_t waiting = 0;
    uint32_t submitted = 0;
    Status result = Status::kOk;
    for (;;) {
        while (result == Status::kOk && submitted < count && waiting < m_slot_count) {
            size_t slot = 0;
            Status failure = Status::kOk;
            if (!reserve(slot, waiting == 0, failure)) {
                // kOk: none free now, and this call's own chunks come back first.
                result = failure;
                break;
            }
            const uint32_t left = count - submitted;
            const uint32_t sectors = left < chunk_sectors ? left : chunk_sectors;
            const uint32_t bytes = sectors << m_sector_shift;
            if (op == Op::kWrite) {
                memcpy(bounce(slot).data(), from + (size_t{submitted} << m_sector_shift), bytes);
            }
            SlotRequest request;
            request.m_op = op;
            request.m_lba = lba + submitted;
            request.m_count = sectors;
            request.m_bytes = bytes;
            request.m_bus = bounce_bus(slot);
            if (const Status started = start(slot, request); started != Status::kOk) {
                release(slot);
                result = started;
                break;
            }
            pending[(head + waiting) % kMaxSlots] = Pending{slot, submitted, sectors};
            ++waiting;
            submitted += sectors;
        }
        if (waiting == 0) {
            return result;  // all done, or the first failure ended the call
        }
        const Pending done = pending[head];
        head = (head + 1) % kMaxSlots;
        --waiting;
        const Status status = finish(done.m_slot, m_timeout_ms);
        if (status == Status::kOk && op == Op::kRead && result == Status::kOk) {
            memcpy(into + (size_t{done.m_first} << m_sector_shift), bounce(done.m_slot).data(),
                   size_t{done.m_sectors} << m_sector_shift);
        }
        release(done.m_slot);
        if (status != Status::kOk && result == Status::kOk) {
            result = status;
        }
    }
}

// A free slot, reserved for the caller: true. With `may_wait`, waits for one
// (at most a timeout); without, false with `failure` kOk if none is free now.
// False with `failure` kOffline or kTimeout otherwise. A recovery that was
// asked for and that nobody runs, the caller runs first.
bool RequestQueue::reserve(size_t& slot, bool may_wait, Status& failure) {
    failure = Status::kOk;
    for (;;) {
        bool run_recovery = false;
        bool recovery_running = false;
        {
            const arch::InterruptGuard guard;
            if (m_offline) {
                failure = Status::kOffline;
                return false;
            }
            if (m_recovering) {
                recovery_running = true;
            } else if (m_recovery_requested) {
                run_recovery = true;
            } else {
                for (size_t i = 0; i < m_slot_count; ++i) {
                    if (m_slots[i].m_state == SlotState::kFree) {
                        m_slots[i].m_state = SlotState::kReserved;
                        slot = i;
                        return true;
                    }
                }
            }
        }
        if (run_recovery) {
            recover(Status::kIoError);
            continue;
        }
        if (recovery_running) {
            static_cast<void>(m_device->wait_until(&recovery_over, this, kRecoveryWaitMs));
            continue;
        }
        if (!may_wait) {
            return false;
        }
        if (!m_device->wait_until(&slot_free, this, m_timeout_ms)) {
            // Every slot stayed with the device a whole timeout: their callers
            // time out too and recover it. This one gives up.
            const arch::InterruptGuard guard;
            ++m_stats.m_timeouts;
            failure = Status::kTimeout;
            return false;
        }
    }
}

// Hands slot `slot` (reserved) to the device, once no recovery is due.
Status RequestQueue::start(size_t slot, const SlotRequest& request) {
    for (;;) {
        bool run_recovery = false;
        {
            const arch::InterruptGuard guard;
            VALK_ASSERT(m_slots[slot].m_state == SlotState::kReserved,
                        "request-queue: start() of a slot not reserved");
            if (m_offline) {
                return Status::kOffline;
            }
            if (!m_recovering && !m_recovery_requested) {
                if (!m_backend->issue(slot, request)) {
                    return Status::kOffline;
                }
                m_slots[slot] = Slot{SlotState::kInFlight, Status::kOk};
                ++m_stats.m_submitted;
                ++m_stats.m_in_flight;
                if (m_stats.m_in_flight > m_stats.m_max_in_flight) {
                    m_stats.m_max_in_flight = m_stats.m_in_flight;
                }
                return Status::kOk;
            }
            run_recovery = !m_recovering;
        }
        if (run_recovery) {
            recover(Status::kIoError);
        } else {
            static_cast<void>(m_device->wait_until(&recovery_over, this, kRecoveryWaitMs));
        }
    }
}

// Waits for slot `slot` (in flight) to come back; recovers the device after a
// timeout or when a recovery was asked for. The slot's result.
Status RequestQueue::finish(size_t slot, uint32_t timeout_ms) {
    Wait wait{this, slot};
    for (;;) {
        const bool met = m_device->wait_until(&slot_done, &wait, timeout_ms);
        Status reason = Status::kIoError;
        {
            const arch::InterruptGuard guard;
            if (m_slots[slot].m_state == SlotState::kDone) {
                return m_slots[slot].m_result;
            }
            if (!met) {
                ++m_stats.m_timeouts;
                reason = Status::kTimeout;
            }
        }
        // Ends with every slot in flight done, unless another thread's
        // recovery runs: then it waits for that one and the loop looks again.
        recover(reason);
    }
}

void RequestQueue::release(size_t slot) {
    {
        const arch::InterruptGuard guard;
        VALK_ASSERT(m_slots[slot].m_state == SlotState::kReserved ||
                        m_slots[slot].m_state == SlotState::kDone,
                    "request-queue: release() of a slot the device has");
        m_slots[slot] = Slot{};
    }
    m_device->wake_waiters();  // a thread may wait for a free slot
}

void RequestQueue::recover(Status reason) {
    bool mine = false;
    {
        const arch::InterruptGuard guard;
        if (m_offline) {
            return;
        }
        if (!m_recovering) {
            m_recovering = true;
            m_recovery_requested = false;
            mine = true;
        }
    }
    if (!mine) {
        static_cast<void>(m_device->wait_until(&recovery_over, this, kRecoveryWaitMs));
        return;
    }
    const bool ok = m_backend->recover(reason);
    {
        const arch::InterruptGuard guard;
        ++m_stats.m_recoveries;
        // The device has stopped and touches none of these any more.
        for (size_t i = 0; i < m_slot_count; ++i) {
            if (m_slots[i].m_state == SlotState::kInFlight) {
                m_slots[i] = Slot{SlotState::kDone, reason};
                ++m_stats.m_failed;
            }
        }
        m_stats.m_in_flight = 0;
        if (!ok) {
            m_offline = true;
        }
        m_recovering = false;
        m_recovery_requested = false;
    }
    m_device->wake_waiters();
}

void RequestQueue::poll() {
    m_woke = false;
    m_backend->reap();
    if (m_woke) {
        m_device->wake_waiters();  // what it found may be another thread's
    }
}

void RequestQueue::complete(size_t slot, Status result) {
    if (m_recovering || slot >= m_slot_count || m_slots[slot].m_state != SlotState::kInFlight) {
        ++m_stats.m_bogus;
        return;
    }
    m_slots[slot] = Slot{SlotState::kDone, result};
    --m_stats.m_in_flight;
    ++m_stats.m_completed;
    if (m_in_interrupt) {
        ++m_stats.m_by_interrupt;
    } else {
        ++m_stats.m_by_polling;
    }
    if (result != Status::kOk) {
        ++m_stats.m_failed;
    }
    m_woke = true;
}

bool RequestQueue::in_flight(size_t slot) const {
    return slot < m_slot_count && m_slots[slot].m_state == SlotState::kInFlight;
}

void RequestQueue::request_recovery() {
    m_recovery_requested = true;
    m_woke = true;
}

void RequestQueue::interrupt() {
    if (m_backend == nullptr) {
        return;
    }
    m_in_interrupt = true;
    m_backend->reap();
    m_in_interrupt = false;
    m_device->wake_waiters();
}

QueueStats RequestQueue::stats() const {
    const arch::InterruptGuard guard;
    QueueStats s = m_stats;
    s.m_offline = m_offline;
    return s;
}

bool RequestQueue::idle() const {
    const arch::InterruptGuard guard;
    for (size_t i = 0; i < m_slot_count; ++i) {
        if (m_slots[i].m_state != SlotState::kFree) {
            return false;
        }
    }
    return true;
}

lib::Span<uint8_t> RequestQueue::bounce(size_t slot) const {
    return m_pool.m_bytes.subspan(slot * m_chunk_bytes, m_chunk_bytes);
}

uint64_t RequestQueue::bounce_bus(size_t slot) const {
    return m_pool.m_bus_address + uint64_t{slot} * m_chunk_bytes;
}

bool RequestQueue::slot_done(void* context) {
    const Wait& wait = *static_cast<const Wait*>(context);
    RequestQueue& q = *wait.m_queue;
    if (q.m_slots[wait.m_slot].m_state == SlotState::kInFlight && !q.m_recovering) {
        q.poll();
    }
    return q.m_slots[wait.m_slot].m_state == SlotState::kDone || q.m_offline ||
           (q.m_recovery_requested && !q.m_recovering);
}

bool RequestQueue::slot_free(void* context) {
    const RequestQueue& q = *static_cast<const RequestQueue*>(context);
    if (q.m_offline || q.m_recovery_requested) {
        return true;
    }
    if (q.m_recovering) {
        return false;
    }
    for (size_t i = 0; i < q.m_slot_count; ++i) {
        if (q.m_slots[i].m_state == SlotState::kFree) {
            return true;
        }
    }
    return false;
}

bool RequestQueue::recovery_over(void* context) {
    const RequestQueue& q = *static_cast<const RequestQueue*>(context);
    return q.m_offline || !q.m_recovering;
}

}  // namespace valk::drivers::block
