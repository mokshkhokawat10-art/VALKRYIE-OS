#pragma once

// Asynchronous, interrupt-driven requests of a DMA storage controller (ROADMAP
// 11.6, ARCHITECTURE.md §7): the part that the VirtIO block driver (11.5) and
// the AHCI driver (11.9) share. The block layer above stays synchronous
// (drivers/block_device.hpp); this is how such a backend serves it.
//
// - A controller has a few request slots (at most kMaxSlots), each with a DMA
//   bounce buffer of `chunk` bytes that the driver allocated below 4 GiB. A
//   block-layer request is split into chunks, and transfer() hands the device
//   as many chunks as there are free slots before it waits for the first: a
//   long transfer keeps several requests in flight, and threads that use the
//   device at the same time each have slots of their own.
// - The driver's QueueBackend starts a slot (descriptors and a notification,
//   or a command header and PxCI) and reports finished ones with complete(),
//   from its interrupt handler (interrupt()) or when the waiting thread looks
//   (reap()). The thread sleeps in PciDevice::wait_until() meanwhile; at boot,
//   with interrupts off, the same wait polls.
// - Memory ownership: the device is only ever given the bounce buffers, never
//   the caller's buffer. A device that finishes late, or never, cannot write
//   into memory its caller has freed; data is copied in before a write and
//   out after a read. A slot belongs to its caller from reserve to release;
//   the device has it in between, and the caller waits for it to come back.
// - Timeouts and errors: a slot that does not finish in time, or an error after
//   which the device has stopped (an AHCI task-file error: request_recovery()),
//   leads to the backend's recover(): it stops the device, so that it touches no
//   slot's memory any more, and starts it again. Every slot still in flight
//   then fails with the reason (kTimeout, kIoError). If recovery fails the queue
//   goes offline: every later request answers kOffline.
// - Completions are checked: one for a slot that is not in flight is counted
//   (m_bogus) and ignored, as are completions while a recovery runs.
//
// One CPU: the slot table changes with interrupts off. Not for interrupt
// context, except complete(), request_recovery() and interrupt().

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "drivers/driver.hpp"
#include "lib/span.hpp"

namespace valk::drivers::block {

enum class Op : uint8_t {
    kRead,
    kWrite,
    kFlush,
    kCommand,  // a driver-defined data-in command (IDENTIFY DEVICE, GET_ID)
};

// What a slot asks of the device.
struct SlotRequest {
    Op m_op = Op::kRead;
    uint8_t m_command = 0;  // kCommand: the driver's own code
    uint64_t m_lba = 0;     // in the device's logical sectors
    uint32_t m_count = 0;   // sectors, kRead and kWrite
    uint32_t m_bytes = 0;   // bytes of the bounce buffer the transfer uses
    uint64_t m_bus = 0;     // the bounce buffer's bus address
};

// The queue's counters: block::QueueStats (drivers/block_device.hpp), which a
// backend's BlockDevice reports through queue_stats().

class QueueBackend {
public:
    // Starts `request` in slot `slot`. Interrupts off. False if the device
    // cannot take it (it is stopped): the request fails with kOffline.
    [[nodiscard]] virtual bool issue(size_t slot, const SlotRequest& request) = 0;
    // Looks for finished slots and reports each with RequestQueue::complete();
    // clears the device's interrupt condition. Interrupts off; any context.
    virtual void reap() = 0;
    // Stops the device, so that it no longer touches the slots' memory, and
    // starts it again. `reason`: kTimeout or kIoError. In a thread or at boot,
    // interrupts as the caller has them; may wait. False: the device is lost.
    [[nodiscard]] virtual bool recover(Status reason) = 0;

protected:
    constexpr QueueBackend() = default;
    ~QueueBackend() = default;
};

class RequestQueue {
public:
    static constexpr size_t kMaxSlots = 8;

    constexpr RequestQueue() = default;
    RequestQueue(const RequestQueue&) = delete;
    RequestQueue& operator=(const RequestQueue&) = delete;

    // Before use. `pool`: `slots` * `chunk_bytes` of DMA memory, slot i's
    // bounce buffer at i * chunk_bytes. `chunk_bytes` a multiple of
    // `sector_size`. `timeout_ms` bounds one slot's wait.
    void init(QueueBackend& backend, PciDevice& device, const DmaBuffer& pool, size_t slots,
              uint32_t chunk_bytes, uint32_t sector_size, uint32_t timeout_ms);
    // Forgets everything: before init() again, and after the driver let go.
    void clear();

    [[nodiscard]] bool ready() const { return m_backend != nullptr; }
    [[nodiscard]] bool offline() const;

    // `count` sectors from `lba`: `buffer` holds exactly count * sector size
    // bytes (the block layer checked it). The first failure's status; after
    // one, the chunks not yet started are not started.
    [[nodiscard]] Status read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer);
    [[nodiscard]] Status write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data);
    [[nodiscard]] Status flush(uint32_t timeout_ms);
    // A data-in command of out.size() bytes (at most one chunk) into `out`.
    [[nodiscard]] Status command(uint8_t code, lib::Span<uint8_t> out, uint32_t timeout_ms);

    // ---- For the backend ----
    // Slot `slot` finished with `result`. Interrupts off.
    void complete(size_t slot, Status result);
    // Whether `slot` is in flight: a completion for it is expected.
    [[nodiscard]] bool in_flight(size_t slot) const;
    // The device stopped after an error: the waiting threads recover it
    // (QueueBackend::recover(kIoError)). Interrupts off.
    void request_recovery();
    [[nodiscard]] bool recovering() const { return m_recovering; }
    // The driver's interrupt handler, once it knows the interrupt is the
    // device's: reap(), then wake the waiting threads.
    void interrupt();

    [[nodiscard]] QueueStats stats() const;
    // No slot reserved or in flight.
    [[nodiscard]] bool idle() const;

private:
    enum class SlotState : uint8_t {
        kFree,
        kReserved,  // its caller fills it
        kInFlight,  // the device has it
        kDone,      // finished: m_result; its caller releases it
    };

    struct Slot {
        SlotState m_state = SlotState::kFree;
        Status m_result = Status::kOk;
    };

    struct Wait {
        RequestQueue* m_queue = nullptr;
        size_t m_slot = 0;
    };

    [[nodiscard]] Status transfer(Op op, uint64_t lba, uint32_t count, uint8_t* into,
                                  const uint8_t* from);
    [[nodiscard]] bool reserve(size_t& slot, bool may_wait, Status& failure);
    [[nodiscard]] Status start(size_t slot, const SlotRequest& request);
    [[nodiscard]] Status finish(size_t slot, uint32_t timeout_ms);
    void release(size_t slot);
    void recover(Status reason);
    // A reap() by a waiting thread, which wakes the others if it found theirs.
    void poll();
    [[nodiscard]] lib::Span<uint8_t> bounce(size_t slot) const;
    [[nodiscard]] uint64_t bounce_bus(size_t slot) const;

    static bool slot_done(void* context);
    static bool slot_free(void* context);
    static bool recovery_over(void* context);

    QueueBackend* m_backend = nullptr;
    PciDevice* m_device = nullptr;
    DmaBuffer m_pool;
    size_t m_slot_count = 0;
    uint32_t m_chunk_bytes = 0;
    uint32_t m_sector_shift = 9;
    uint32_t m_timeout_ms = 0;
    Slot m_slots[kMaxSlots] = {};
    bool m_recovering = false;
    bool m_recovery_requested = false;
    bool m_offline = false;
    bool m_in_interrupt = false;  // interrupt() runs: completions count as m_by_interrupt
    bool m_woke = false;          // poll() completed a slot
    QueueStats m_stats;
};

}  // namespace valk::drivers::block
