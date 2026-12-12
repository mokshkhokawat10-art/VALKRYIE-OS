#pragma once

// A fixed-size single-producer, single-consumer queue (ARCHITECTURE.md §2):
// how an IRQ handler hands work to normal kernel code. The producer (the
// handler) only calls push(), the consumer only pop() and empty(). On one CPU
// that needs no lock: each index has one writer, and the atomic loads and
// stores keep the compiler from caching an index or reordering an element's
// copy past the index that publishes it.

#include <stddef.h>
#include <stdint.h>

namespace valk::lib {

template <typename T, size_t kCapacity>
class RingBuffer {
    static_assert(kCapacity >= 2 && (kCapacity & (kCapacity - 1)) == 0,
                  "the capacity is a power of two: indices wrap with a mask");

public:
    constexpr RingBuffer() = default;

    RingBuffer(const RingBuffer&) = delete;
    RingBuffer& operator=(const RingBuffer&) = delete;

    // Producer. False, and the element dropped (and counted), if the queue is
    // full: a handler cannot wait for room.
    [[nodiscard]] bool push(const T& value) {
        const size_t head = m_head;  // only the producer writes it
        const size_t tail = __atomic_load_n(&m_tail, __ATOMIC_ACQUIRE);
        if (head - tail == kCapacity) {
            ++m_dropped;
            return false;
        }
        m_items[head & (kCapacity - 1)] = value;
        __atomic_store_n(&m_head, head + 1, __ATOMIC_RELEASE);
        return true;
    }

    // Consumer. False if the queue is empty.
    [[nodiscard]] bool pop(T& out) {
        const size_t tail = m_tail;  // only the consumer writes it
        const size_t head = __atomic_load_n(&m_head, __ATOMIC_ACQUIRE);
        if (head == tail) {
            return false;
        }
        out = m_items[tail & (kCapacity - 1)];
        __atomic_store_n(&m_tail, tail + 1, __ATOMIC_RELEASE);
        return true;
    }

    // Consumer.
    [[nodiscard]] bool empty() const {
        return __atomic_load_n(&m_head, __ATOMIC_ACQUIRE) == m_tail;
    }

    // Elements push() has dropped since construction.
    [[nodiscard]] size_t dropped() const { return __atomic_load_n(&m_dropped, __ATOMIC_RELAXED); }

private:
    // Free-running counts: they wrap at 2^N, and head - tail stays the fill level.
    T m_items[kCapacity] = {};
    size_t m_head = 0;  // next slot to fill
    size_t m_tail = 0;  // next slot to read
    size_t m_dropped = 0;
};

}  // namespace valk::lib
