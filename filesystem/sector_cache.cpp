// The sector cache of disk file systems (ROADMAP 9.5, fs/sector_cache.hpp).

#include "fs/sector_cache.hpp"

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "drivers/block_device.hpp"
#include "lib/span.hpp"

namespace valk::fs {

void SectorCache::init(Backend& backend, uint32_t sector_size) {
    VALK_ASSERT(drivers::block::is_valid_sector_size(sector_size),
                "sector cache: invalid sector size");
    m_backend = &backend;
    m_sector_size = sector_size;
    m_slot_count = static_cast<uint32_t>(kBytes / sector_size);
    m_clock = 0;
    m_stats = Stats{};
    for (Slot& slot : m_slots) {
        slot = Slot{};
    }
}

SectorCache::Slot* SectorCache::find(uint64_t lba) {
    for (uint32_t i = 0; i < m_slot_count; ++i) {
        if (m_slots[i].m_valid && m_slots[i].m_lba == lba) {
            return &m_slots[i];
        }
    }
    return nullptr;
}

uint8_t* SectorCache::data_of(const Slot& slot) {
    const auto index = static_cast<size_t>(&slot - m_slots);
    return m_data + index * m_sector_size;
}

Status SectorCache::store(Slot& slot) {
    if (const Status status = m_backend->store_sector(
            slot.m_lba, lib::Span<const uint8_t>{data_of(slot), m_sector_size});
        status != Status::kOk) {
        return status;  // still dirty: a later flush tries again
    }
    slot.m_dirty = false;
    ++m_stats.m_stores;
    return Status::kOk;
}

Status SectorCache::get(uint64_t lba, uint8_t*& data) {
    VALK_ASSERT(m_backend != nullptr, "sector cache: not initialized");
    if (Slot* const slot = find(lba); slot != nullptr) {
        ++m_stats.m_hits;
        slot->m_used = ++m_clock;
        data = data_of(*slot);
        return Status::kOk;
    }
    ++m_stats.m_misses;
    // A free slot, or else the least recently used one.
    Slot* victim = &m_slots[0];
    for (uint32_t i = 0; i < m_slot_count; ++i) {
        Slot& slot = m_slots[i];
        if (!slot.m_valid) {
            victim = &slot;
            break;
        }
        if (slot.m_used < victim->m_used) {
            victim = &slot;
        }
    }
    if (victim->m_valid) {
        if (victim->m_dirty) {
            if (const Status status = store(*victim); status != Status::kOk) {
                return status;
            }
        }
        ++m_stats.m_replaced;
    }
    victim->m_valid = false;
    if (const Status status =
            m_backend->load_sector(lba, lib::Span<uint8_t>{data_of(*victim), m_sector_size});
        status != Status::kOk) {
        return status;
    }
    victim->m_lba = lba;
    victim->m_valid = true;
    victim->m_dirty = false;
    victim->m_used = ++m_clock;
    data = data_of(*victim);
    return Status::kOk;
}

Status SectorCache::write_through(uint64_t lba) {
    Slot* const slot = find(lba);
    VALK_ASSERT(slot != nullptr, "sector cache: write-through of a sector not cached");
    const Status status = store(*slot);
    if (status != Status::kOk) {
        // The caller is told that the change failed, so the cache must not go
        // on serving it (ROADMAP 9.6). What the device stored is unknown: the
        // next get() reads it.
        slot->m_valid = false;
        slot->m_dirty = false;
        ++m_stats.m_invalidated;
    }
    return status;
}

void SectorCache::mark_dirty(uint64_t lba) {
    Slot* const slot = find(lba);
    VALK_ASSERT(slot != nullptr, "sector cache: dirty mark on a sector not cached");
    slot->m_dirty = true;
}

Status SectorCache::flush() {
    for (uint32_t i = 0; i < m_slot_count; ++i) {
        Slot& slot = m_slots[i];
        if (slot.m_valid && slot.m_dirty) {
            if (const Status status = store(slot); status != Status::kOk) {
                return status;
            }
        }
    }
    return Status::kOk;
}

void SectorCache::invalidate(uint64_t first, uint64_t count) {
    for (uint32_t i = 0; i < m_slot_count; ++i) {
        Slot& slot = m_slots[i];
        if (slot.m_valid && slot.m_lba >= first && slot.m_lba - first < count) {
            VALK_ASSERT(!slot.m_dirty, "sector cache: a dirty sector invalidated");
            slot.m_valid = false;
            ++m_stats.m_invalidated;
        }
    }
}

Status SectorCache::invalidate_all() {
    if (const Status status = flush(); status != Status::kOk) {
        return status;
    }
    for (uint32_t i = 0; i < m_slot_count; ++i) {
        if (m_slots[i].m_valid) {
            m_slots[i].m_valid = false;
            ++m_stats.m_invalidated;
        }
    }
    return Status::kOk;
}

void SectorCache::discard() {
    for (uint32_t i = 0; i < m_slot_count; ++i) {
        if (m_slots[i].m_valid) {
            m_slots[i].m_valid = false;
            m_slots[i].m_dirty = false;
            ++m_stats.m_invalidated;
        }
    }
}

SectorCache::Stats SectorCache::stats() const {
    Stats out = m_stats;
    out.m_slots = m_slot_count;
    out.m_used = 0;
    out.m_dirty = 0;
    for (uint32_t i = 0; i < m_slot_count; ++i) {
        if (m_slots[i].m_valid) {
            ++out.m_used;
            if (m_slots[i].m_dirty) {
                ++out.m_dirty;
            }
        }
    }
    return out;
}

}  // namespace valk::fs
