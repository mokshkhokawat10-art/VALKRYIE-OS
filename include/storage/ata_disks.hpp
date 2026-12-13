#pragma once

// The ATA disks (ROADMAP 9.2, ARCHITECTURE.md §7): core's side of the ATA PIO
// driver (drivers/ata.hpp). It owns the two legacy channels, a sleeping lock
// for each, and one device object per drive position; start_ata() probes the
// four positions at boot and registers every ATA disk with the block device
// registry, which names them ata0, ata1, ... in probe order (primary master,
// primary slave, secondary master, secondary slave). Packet devices (ATAPI
// CD/DVD drives) are reported and left alone.

#include <stddef.h>
#include <stdint.h>

#include "drivers/ata.hpp"
#include "drivers/ata_identify.hpp"
#include "drivers/block_device.hpp"
#include "lib/string_view.hpp"
#include "storage/registry.hpp"

namespace valk::storage {

inline constexpr size_t kAtaPositions =
    drivers::ata::kLegacyChannelCount * drivers::ata::kDrivesPerChannel;

// What the probe found at one drive position.
struct AtaPosition {
    lib::StringView m_channel;  // "primary", "secondary"
    drivers::ata::Drive m_drive = drivers::ata::Drive::kMaster;
    drivers::ata::ChannelState m_channel_state = drivers::ata::ChannelState::kUnprobed;
    drivers::ata::DeviceType m_type = drivers::ata::DeviceType::kNone;
    // For an ATA disk: the registration, and its init() (IDENTIFY DEVICE).
    Status m_registry_status = Status::kNotFound;
    drivers::block::Status m_init_status = drivers::block::Status::kNotPresent;
    DeviceId m_id = kNoDevice;
    const drivers::ata::AtaDevice* m_device = nullptr;  // when registered
};

struct ChannelLockStats {
    uint64_t m_acquired = 0;   // lock() calls
    uint64_t m_contended = 0;  // of them, how many found the channel busy and slept
};

// Probes the legacy channels and registers every ATA disk found. Once, from
// kmain, after storage::init() and the PIT (the driver's waits use its
// counter); interrupts may be off. `read_only`: register the disks without
// write capability (kernel command line "ataro").
void start_ata(bool read_only);

[[nodiscard]] bool ata_started();

// ATA disks registered by start_ata().
[[nodiscard]] size_t ata_disk_count();

// Position `index`: 0 primary master, 1 primary slave, 2 secondary master,
// 3 secondary slave. False past the last.
[[nodiscard]] bool ata_position(size_t index, AtaPosition& out);

// Channel `index` (0 primary, 1 secondary): the driver's counters, its last
// failed command, and its lock's counters.
[[nodiscard]] drivers::ata::ChannelStats ata_channel_stats(size_t index);
[[nodiscard]] drivers::ata::CommandError ata_last_error(size_t index);
[[nodiscard]] ChannelLockStats ata_lock_stats(size_t index);

}  // namespace valk::storage
