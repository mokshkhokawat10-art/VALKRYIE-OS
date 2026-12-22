#pragma once

// A partition as a block device (ROADMAP 9.3, ARCHITECTURE.md §7): a window
// of `count` sectors from sector `start` of a parent device. Its geometry is
// the window, so the block layer's checks (drivers/block_device.hpp) refuse a
// request that leaves the partition before do_read() or do_write() runs.
// Those check the window once more, add `start`, and hand the request to the
// parent's public read() or write(), which checks it against the parent
// again: a partition-relative request cannot reach a sector outside the
// partition, and a buffer is checked twice.
//
// No hardware and no core services: core (storage/partitions.hpp) finds the
// windows in partition tables, owns the objects and keeps the parent
// registered (open) for as long as a partition of it exists.

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::block {

class Partition final : public BlockDevice {
public:
    constexpr Partition() = default;

    // The window and its parent, before init(). The parent must be
    // initialized; `model` is static text (the partition type's name).
    // `read_only`: no write capability even on a writable parent.
    void attach(BlockDevice& parent, uint64_t start, uint64_t count, bool read_only,
                lib::StringView model);

    [[nodiscard]] BlockDevice* parent() const { return m_parent; }
    [[nodiscard]] uint64_t start() const { return m_start; }
    [[nodiscard]] uint64_t count() const { return m_count; }

private:
    [[nodiscard]] Status do_init(Info& info) override;
    [[nodiscard]] Status do_read(uint64_t lba, uint32_t count,
                                 lib::Span<uint8_t> buffer) override;
    [[nodiscard]] Status do_write(uint64_t lba, uint32_t count,
                                  lib::Span<const uint8_t> data) override;
    [[nodiscard]] Status do_flush() override;
    [[nodiscard]] bool do_present() const override;
    // The disk's queue (ROADMAP 11.6): a partition has none of its own.
    [[nodiscard]] bool do_queue_stats(QueueStats& out) const override {
        return m_parent != nullptr && m_parent->queue_stats(out);
    }

    BlockDevice* m_parent = nullptr;
    uint64_t m_start = 0;
    uint64_t m_count = 0;
    bool m_read_only = false;
    lib::StringView m_model;
};

}  // namespace valk::drivers::block
