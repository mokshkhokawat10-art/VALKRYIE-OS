// The block device registry (ROADMAP 9.1, storage/registry.hpp).

#include "storage/registry.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "drivers/block_device.hpp"
#include "lib/string_view.hpp"

namespace valk::storage {

namespace {

namespace block = drivers::block;

enum class SlotState : uint8_t {
    kFree,
    kRegistering,  // reserved while the device's init() runs
    kRegistered,
};

struct Slot {
    SlotState m_state = SlotState::kFree;
    DeviceId m_id = kNoDevice;
    DeviceName m_name;
    block::BlockDevice* m_device = nullptr;
    uint32_t m_users = 0;
};

struct Registry {
    Slot m_slots[kMaxDevices];
    DeviceId m_next_id = 1;
    uint32_t m_next_index[block::kKindCount] = {};  // per kind: the next name's number
    Stats m_stats;
    bool m_ready = false;
};

constinit Registry registry;

// The registered device `id`. With interrupts off.
Slot* find_slot(DeviceId id) {
    if (id == kNoDevice) {
        return nullptr;
    }
    for (Slot& slot : registry.m_slots) {
        if (slot.m_state == SlotState::kRegistered && slot.m_id == id) {
            return &slot;
        }
    }
    return nullptr;
}

// The registered device called `name`. With interrupts off.
Slot* find_slot(lib::StringView name) {
    for (Slot& slot : registry.m_slots) {
        if (slot.m_state == SlotState::kRegistered && slot.m_name.view() == name) {
            return &slot;
        }
    }
    return nullptr;
}

DeviceEntry entry_of(const Slot& slot) {
    DeviceEntry entry;
    entry.m_id = slot.m_id;
    entry.m_name = slot.m_name;
    entry.m_device = slot.m_device;
    entry.m_users = slot.m_users;
    return entry;
}

}  // namespace

void init() {
    const arch::InterruptGuard guard;
    VALK_ASSERT(!registry.m_ready, "storage: registry initialized twice");
    // The table is constant-initialized empty; nothing registers before this.
    registry.m_ready = true;
}

bool ready() {
    return registry.m_ready;
}

Status register_device(block::BlockDevice& device, DeviceId& id, block::Status& device_status) {
    VALK_ASSERT(registry.m_ready, "storage: register_device() before init()");
    id = kNoDevice;
    device_status = block::Status::kOk;

    // Reserve a slot first, so that a second registration of the same device
    // while this one's init() runs is refused too.
    Slot* slot = nullptr;
    Status refusal = Status::kOk;
    {
        const arch::InterruptGuard guard;
        for (Slot& candidate : registry.m_slots) {
            if (candidate.m_state != SlotState::kFree && candidate.m_device == &device) {
                refusal = Status::kAlreadyRegistered;
                break;
            }
            if (slot == nullptr && candidate.m_state == SlotState::kFree) {
                slot = &candidate;
            }
        }
        if (refusal == Status::kOk && slot == nullptr) {
            refusal = Status::kFull;
        }
        if (refusal != Status::kOk) {
            ++registry.m_stats.m_refused;
        } else {
            slot->m_state = SlotState::kRegistering;
            slot->m_device = &device;
        }
    }
    if (refusal != Status::kOk) {
        log::warn("storage: device not registered: %s", status_name(refusal));
        return refusal;
    }

    // The device's own initialization, with interrupts as the caller had them.
    device_status = device.init();

    DeviceName name;
    {
        const arch::InterruptGuard guard;
        if (device_status != block::Status::kOk) {
            *slot = Slot{};
            ++registry.m_stats.m_init_failures;
        } else {
            const size_t kind = static_cast<size_t>(device.info().m_kind);
            VALK_ASSERT(kind < block::kKindCount, "storage: device of an unknown kind");
            slot->m_id = registry.m_next_id++;
            slot->m_name.format("%s%u", block::kind_prefix(device.info().m_kind),
                                registry.m_next_index[kind]++);
            slot->m_users = 0;
            slot->m_state = SlotState::kRegistered;
            ++registry.m_stats.m_registered;
            ++registry.m_stats.m_devices;
            id = slot->m_id;
            name = slot->m_name;
        }
    }
    if (device_status != block::Status::kOk) {
        log::warn("storage: device not registered: init failed: %s",
                  block::status_name(device_status));
        return Status::kInitFailed;
    }

    const block::Info& info = device.info();
    const uint64_t bytes = info.m_geometry.m_sector_count
                           << block::sector_shift(info.m_geometry.m_sector_size);
    log::info("storage: %s registered as device %u: %s \"%s\", %u sectors of %u bytes (%u KiB), "
              "%s",
              name.view(), id, block::kind_name(info.m_kind), info.m_model,
              info.m_geometry.m_sector_count, info.m_geometry.m_sector_size, bytes >> 10,
              device.read_only() ? "read-only" : "read-write");
    return Status::kOk;
}

Status unregister_device(DeviceId id) {
    DeviceName name;
    {
        const arch::InterruptGuard guard;
        Slot* const slot = find_slot(id);
        if (slot == nullptr) {
            return Status::kNotFound;
        }
        if (slot->m_users != 0) {
            return Status::kBusy;
        }
        name = slot->m_name;
        *slot = Slot{};
        ++registry.m_stats.m_unregistered;
        --registry.m_stats.m_devices;
    }
    log::info("storage: %s (device %u) unregistered", name.view(), id);
    return Status::kOk;
}

Status lookup(DeviceId id, DeviceEntry& out) {
    const arch::InterruptGuard guard;
    const Slot* const slot = find_slot(id);
    if (slot == nullptr) {
        return Status::kNotFound;
    }
    out = entry_of(*slot);
    return Status::kOk;
}

Status lookup(lib::StringView name, DeviceEntry& out) {
    const arch::InterruptGuard guard;
    const Slot* const slot = find_slot(name);
    if (slot == nullptr) {
        return Status::kNotFound;
    }
    out = entry_of(*slot);
    return Status::kOk;
}

size_t device_count() {
    const arch::InterruptGuard guard;
    size_t count = 0;
    for (const Slot& slot : registry.m_slots) {
        if (slot.m_state == SlotState::kRegistered) {
            ++count;
        }
    }
    return count;
}

bool device_at(size_t index, DeviceEntry& out) {
    const arch::InterruptGuard guard;
    // Slots are reused, ids are not: the entry with `index` smaller ids.
    for (const Slot& slot : registry.m_slots) {
        if (slot.m_state != SlotState::kRegistered) {
            continue;
        }
        size_t rank = 0;
        for (const Slot& other : registry.m_slots) {
            if (other.m_state == SlotState::kRegistered && other.m_id < slot.m_id) {
                ++rank;
            }
        }
        if (rank == index) {
            out = entry_of(slot);
            return true;
        }
    }
    return false;
}

Status open(DeviceId id, block::BlockDevice*& device) {
    const arch::InterruptGuard guard;
    Slot* const slot = find_slot(id);
    if (slot == nullptr) {
        device = nullptr;
        return Status::kNotFound;
    }
    ++slot->m_users;
    device = slot->m_device;
    return Status::kOk;
}

void close(DeviceId id) {
    const arch::InterruptGuard guard;
    Slot* const slot = find_slot(id);
    // An open device cannot be unregistered, so it is still there.
    VALK_ASSERT(slot != nullptr && slot->m_users != 0, "storage: close() without open()");
    --slot->m_users;
}

Stats stats() {
    const arch::InterruptGuard guard;
    return registry.m_stats;
}

}  // namespace valk::storage
