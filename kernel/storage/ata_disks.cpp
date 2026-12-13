// The ATA disks (ROADMAP 9.2, storage/ata_disks.hpp): the legacy channels,
// their locks and drive objects, the boot-time probe and its log.

#include "storage/ata_disks.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "drivers/ata.hpp"
#include "drivers/ata_identify.hpp"
#include "drivers/block_device.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "process/scheduler.hpp"
#include "storage/registry.hpp"

namespace valk::storage {

namespace {

namespace ata = drivers::ata;
namespace block = drivers::block;
using lib::StringView;

// A sleeping lock: a thread that finds the channel busy waits on the
// scheduler's wait queue until the holder unlocks, instead of spinning (a
// PIO command can take milliseconds). Its state changes with interrupts off,
// the kernel's mutual exclusion on one CPU (ARCHITECTURE.md §2). Before the
// scheduler runs only kmain runs, so the boot-time probe never waits.
class SleepLock final : public ata::ChannelLock {
public:
    constexpr SleepLock() = default;

    void lock() override {
        arch::InterruptGuard guard;
        ++m_stats.m_acquired;
        if (m_held) {
            ++m_stats.m_contended;
            VALK_ASSERT(sched::running(), "ata: channel lock held before scheduling");
            do {
                sched::wait(m_waiters);
            } while (m_held);
        }
        m_held = true;
    }

    void unlock() override {
        arch::InterruptGuard guard;
        VALK_ASSERT(m_held, "ata: channel lock released without lock()");
        m_held = false;
        sched::wake_all(m_waiters);
    }

    [[nodiscard]] ChannelLockStats stats() const {
        arch::InterruptGuard guard;
        return m_stats;
    }

private:
    sched::WaitQueue m_waiters;
    bool m_held = false;
    ChannelLockStats m_stats;
};

constinit SleepLock g_locks[ata::kLegacyChannelCount];
constinit ata::Channel g_channels[ata::kLegacyChannelCount] = {
    ata::Channel{ata::kLegacyChannels[0]},
    ata::Channel{ata::kLegacyChannels[1]},
};
constinit ata::AtaDevice g_disks[kAtaPositions];
constinit AtaPosition g_positions[kAtaPositions];
constinit size_t g_registered = 0;
constinit bool g_started = false;

// "ATA-7": the highest standard word 80 claims, or "ATA" without one.
lib::FixedString<12> standard_name(uint16_t major_version) {
    lib::FixedString<12> name;
    name.append("ATA");
    for (uint32_t bit = 15; bit >= 1; --bit) {
        if ((major_version >> bit) & 1) {
            name.append_format("-%u", bit);
            break;
        }
    }
    return name;
}

void log_identity(const DeviceEntry& entry, const ata::AtaDevice& disk) {
    const ata::Identity& id = disk.identity();
    log::info("ata: %s: serial \"%s\", firmware \"%s\", %s, %u-byte logical sectors",
              entry.m_name.view(), StringView{id.m_serial}, StringView{id.m_firmware},
              standard_name(id.m_major_version).view(), id.m_logical_sector_size);
    lib::FixedString<64> features;
    features.append(id.m_lba ? "LBA28" : "no LBA");
    if (id.m_lba48) {
        features.append_format(", LBA48 (%u sectors; driver uses LBA28)", id.m_lba48_sectors);
    }
    features.append(id.m_dma ? ", DMA (unused)" : "");
    log::info("ata: %s: addressing %s; LBA28 capacity %u sectors", entry.m_name.view(),
              features.view(), id.m_lba28_sectors);
    log::info("ata: %s: write cache %s, FLUSH CACHE %s, IDENTIFY checksum %s",
              entry.m_name.view(),
              StringView{id.m_write_cache ? (id.m_write_cache_enabled ? "on" : "off")
                                          : "not reported"},
              StringView{id.m_flush_cache ? "supported" : "not supported"},
              StringView{id.m_checksum_present ? (id.m_checksum_ok ? "ok" : "BAD") : "absent"});
}

void probe_channel(size_t index, bool read_only) {
    ata::Channel& channel = g_channels[index];
    const ata::ChannelConfig& config = channel.config();
    channel.set_lock(g_locks[index]);
    ata::DeviceType types[ata::kDrivesPerChannel] = {};
    const ata::ChannelState state = channel.probe(types);
    if (state == ata::ChannelState::kReady) {
        log::info("ata: %s channel (ports 0x%X, 0x%X; IRQ %u, unused: polled): master: %s, "
                  "slave: %s",
                  config.m_name, config.m_command_base, config.m_control_base, config.m_irq,
                  ata::device_type_name(types[0]), ata::device_type_name(types[1]));
    } else {
        log::info("ata: %s channel (ports 0x%X, 0x%X): %s", config.m_name, config.m_command_base,
                  config.m_control_base, ata::channel_state_name(state));
    }

    for (size_t d = 0; d < ata::kDrivesPerChannel; ++d) {
        const size_t position = index * ata::kDrivesPerChannel + d;
        const auto drive = static_cast<ata::Drive>(d);
        AtaPosition& record = g_positions[position];
        record.m_channel = config.m_name;
        record.m_drive = drive;
        record.m_channel_state = state;
        record.m_type = types[d];
        if (types[d] == ata::DeviceType::kNone) {
            continue;
        }
        if (types[d] != ata::DeviceType::kAta) {
            log::info("ata: %s %s: %s, not supported; left alone", config.m_name,
                      ata::drive_name(drive), ata::device_type_name(types[d]));
            continue;
        }
        ata::AtaDevice& disk = g_disks[position];
        disk.attach(channel, drive, read_only);
        DeviceId id = kNoDevice;
        block::Status device_status = block::Status::kOk;
        record.m_registry_status = register_device(disk, id, device_status);
        record.m_init_status = device_status;
        if (record.m_registry_status != Status::kOk) {
            log::warn("ata: %s %s: ATA disk not registered: %s (%s)", config.m_name,
                      ata::drive_name(drive), status_name(record.m_registry_status),
                      block::status_name(device_status));
            continue;
        }
        record.m_id = id;
        record.m_device = &disk;
        ++g_registered;
        DeviceEntry entry;
        if (lookup(id, entry) == Status::kOk) {
            log_identity(entry, disk);
        }
    }
}

}  // namespace

void start_ata(bool read_only) {
    VALK_ASSERT(!g_started, "ata: start_ata() twice");
    VALK_ASSERT(ready(), "ata: start_ata() before storage::init()");
    g_started = true;
    for (size_t index = 0; index < ata::kLegacyChannelCount; ++index) {
        probe_channel(index, read_only);
    }
    size_t packet = 0;
    size_t empty = 0;
    for (const AtaPosition& record : g_positions) {
        if (record.m_type == ata::DeviceType::kNone) {
            ++empty;
        } else if (record.m_type != ata::DeviceType::kAta) {
            ++packet;
        }
    }
    log::info("ata: %u ATA disk%s registered%s; %u other device%s left alone, %u position%s empty",
              g_registered, StringView{g_registered == 1 ? "" : "s"},
              StringView{read_only && g_registered != 0 ? " read-only (\"ataro\")" : ""}, packet,
              StringView{packet == 1 ? "" : "s"}, empty, StringView{empty == 1 ? "" : "s"});
}

bool ata_started() {
    return g_started;
}

size_t ata_disk_count() {
    return g_registered;
}

bool ata_position(size_t index, AtaPosition& out) {
    if (index >= kAtaPositions) {
        return false;
    }
    out = g_positions[index];
    return true;
}

ata::ChannelStats ata_channel_stats(size_t index) {
    VALK_ASSERT(index < ata::kLegacyChannelCount, "ata: no such channel");
    arch::InterruptGuard guard;
    return g_channels[index].stats();
}

ata::CommandError ata_last_error(size_t index) {
    VALK_ASSERT(index < ata::kLegacyChannelCount, "ata: no such channel");
    arch::InterruptGuard guard;
    return g_channels[index].last_error();
}

ChannelLockStats ata_lock_stats(size_t index) {
    VALK_ASSERT(index < ata::kLegacyChannelCount, "ata: no such channel");
    return g_locks[index].stats();
}

}  // namespace valk::storage
