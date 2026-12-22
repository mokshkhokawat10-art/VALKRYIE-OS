// A split virtqueue (ROADMAP 11.4, include/drivers/virtio/virtqueue.hpp).

#include "drivers/virtio/virtqueue.hpp"

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "drivers/virtio/virtio.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"

namespace valk::drivers::virtio {

void SplitQueue::init(lib::Span<uint8_t> memory, uint64_t bus, uint16_t size) {
    const QueueLayout layout = queue_layout(size);
    VALK_ASSERT(valid_queue_size(size) && memory.size() >= layout.m_bytes && (bus & 0xF) == 0,
                "virtqueue: memory does not fit the queue");
    m_memory = memory;
    m_bus = bus;
    m_size = size;
    m_layout = layout;
    // Typed views of the DMA block: pointer casts, no integer becomes a pointer.
    m_desc = reinterpret_cast<Descriptor*>(memory.data() + layout.m_desc);
    m_avail = reinterpret_cast<uint16_t*>(memory.data() + layout.m_avail);
    m_used = reinterpret_cast<uint16_t*>(memory.data() + layout.m_used);
    m_used_ring = reinterpret_cast<UsedElement*>(memory.data() + layout.m_used + 4);
    reset();
}

void SplitQueue::reset() {
    memset(m_memory.data(), 0, m_layout.m_bytes);
    m_avail_index = 0;
    m_used_seen = 0;
}

void SplitQueue::set_descriptor(uint16_t index, uint64_t address, uint32_t length,
                                uint16_t flags, uint16_t next) {
    VALK_ASSERT(index < m_size && next < m_size, "virtqueue: descriptor out of range");
    Descriptor& d = m_desc[index];
    d.m_address = address;
    d.m_length = length;
    d.m_flags = flags;
    d.m_next = next;
}

void SplitQueue::publish(uint16_t head) {
    VALK_ASSERT(head < m_size, "virtqueue: head out of range");
    // avail->ring[idx % size], then avail->idx: the device reads the entry only
    // once the index covers it.
    m_avail[2 + (m_avail_index & (m_size - 1))] = head;
    ++m_avail_index;
    __atomic_store_n(&m_avail[1], m_avail_index, __ATOMIC_RELEASE);
    // The notification (an MMIO write) must not pass the index: a full fence.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

bool SplitQueue::next_used(uint32_t& head, uint32_t& written) {
    const uint16_t device_index = __atomic_load_n(&m_used[1], __ATOMIC_ACQUIRE);
    if (device_index == m_used_seen) {
        return false;
    }
    const UsedElement& element = m_used_ring[m_used_seen & (m_size - 1)];
    head = __atomic_load_n(&element.m_id, __ATOMIC_RELAXED);
    written = __atomic_load_n(&element.m_length, __ATOMIC_RELAXED);
    ++m_used_seen;
    return true;
}

}  // namespace valk::drivers::virtio
