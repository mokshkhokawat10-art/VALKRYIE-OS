#pragma once

// A split virtqueue (ROADMAP 11.4, VIRTIO 1.2 section 2.7): the descriptor
// table, the available ring the driver fills and the used ring the device
// fills, in one block of DMA memory the driver allocated (layout:
// virtio::queue_layout()). The driver owns the descriptors; this class only
// writes them, publishes chains and collects what the device returns.
//
// - Memory order: the descriptors are written, then the available ring's
//   entry, then its index with release order, and a full fence comes before
//   the notification (2.7.13: the device must see the index before it is
//   told). The used index is read with acquire order before its entries.
// - The device's returns are not trusted: next_used() hands back the id and
//   length as the device wrote them; the driver checks the id is a chain it
//   has in flight before it believes it.
// - No interrupt or notification suppression (no EVENT_IDX): every published
//   chain is notified, every used one interrupts.
//
// Not thread-safe: the driver calls it with interrupts off (one CPU).

#include <stddef.h>
#include <stdint.h>

#include "drivers/virtio/virtio.hpp"
#include "lib/span.hpp"

namespace valk::drivers::virtio {

class SplitQueue {
public:
    constexpr SplitQueue() = default;

    // `memory`: at least queue_layout(size).m_bytes of DMA memory at bus
    // address `bus`, 16-byte aligned. Zeroes the rings. Precondition:
    // valid_queue_size(size).
    void init(lib::Span<uint8_t> memory, uint64_t bus, uint16_t size);
    // Empties the rings and the indices, after a device reset (the device has
    // forgotten them too).
    void reset();

    [[nodiscard]] uint16_t size() const { return m_size; }
    [[nodiscard]] uint64_t desc_bus() const { return m_bus + m_layout.m_desc; }
    [[nodiscard]] uint64_t avail_bus() const { return m_bus + m_layout.m_avail; }
    [[nodiscard]] uint64_t used_bus() const { return m_bus + m_layout.m_used; }

    // Descriptor `index`: `length` bytes at bus address `address`, `flags`
    // (kDescNext, kDescWrite), and the next descriptor of the chain.
    void set_descriptor(uint16_t index, uint64_t address, uint32_t length, uint16_t flags,
                        uint16_t next);
    // Makes the chain starting at descriptor `head` available to the device.
    // The caller notifies it afterwards.
    void publish(uint16_t head);
    // The next chain the device has used: its head and the bytes it wrote.
    // False if there is none.
    [[nodiscard]] bool next_used(uint32_t& head, uint32_t& written);

    // Chains published and not yet seen used.
    [[nodiscard]] uint16_t outstanding() const {
        return static_cast<uint16_t>(m_avail_index - m_used_seen);
    }

private:
    struct Descriptor {
        uint64_t m_address;
        uint32_t m_length;
        uint16_t m_flags;
        uint16_t m_next;
    };
    static_assert(sizeof(Descriptor) == kDescriptorSize, "virtq_desc is 16 bytes");

    struct UsedElement {
        uint32_t m_id;
        uint32_t m_length;
    };
    static_assert(sizeof(UsedElement) == kUsedElementSize, "virtq_used_elem is 8 bytes");

    lib::Span<uint8_t> m_memory;
    uint64_t m_bus = 0;
    uint16_t m_size = 0;
    QueueLayout m_layout;
    Descriptor* m_desc = nullptr;
    uint16_t* m_avail = nullptr;    // flags, idx, ring[size], used_event
    uint16_t* m_used = nullptr;     // flags, idx, then the elements
    UsedElement* m_used_ring = nullptr;
    uint16_t m_avail_index = 0;  // the driver's copy of avail->idx
    uint16_t m_used_seen = 0;    // used entries consumed
};

}  // namespace valk::drivers::virtio
