#pragma once

// The ATA/IDE PIO driver (ROADMAP 9.2, ARCHITECTURE.md §7): legacy IDE
// channels at the standard ports, ATA disks on them as block devices
// (drivers/block_device.hpp). Polled PIO, LBA28, 512- to 4096-byte logical
// sectors; packet devices (ATAPI CD/DVD) are recognized and left alone.
//
// - A Channel owns one channel's registers: the command block (data, error/
//   features, sector count, LBA low/mid/high, device, status/command) and the
//   control block (alternate status, device control). The master and the slave
//   share them, so every command runs under the channel's lock from selection
//   to its last status read. The lock comes from core (storage/ata_disks.hpp:
//   a sleeping lock on the scheduler's wait queues): the driver stays below
//   core (ARCHITECTURE.md §1).
// - Every wait polls the alternate status with a time limit measured on the
//   PIT's counter (drivers/pit.hpp, Stopwatch), which runs with interrupts
//   off, as during the boot-time probe; a poll-count limit backs it up. A
//   device that stops answering costs at most the timeout: the command fails
//   with kTimeout and the channel is reset before its next command.
// - Channel interrupts are disabled (nIEN): completion is polled, and IRQ 14
//   and 15 stay masked at the PIC.
// - An AtaDevice is one disk behind the block device interface. Its hooks
//   check the LBA28 range again (lba28_request_ok()) before a register is
//   written; the block layer has already checked the range, the buffer and
//   read-only devices.
//
// Nothing here allocates: core provides the Channel and AtaDevice objects
// (constinit tables in kernel/storage/ata_disks.cpp).

#include <stddef.h>
#include <stdint.h>

#include "drivers/ata_identify.hpp"
#include "drivers/block_device.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::ata {

// ---- Channel configuration ----------------------------------------------------------

struct ChannelConfig {
    lib::StringView m_name;   // "primary", "secondary"
    uint16_t m_command_base;  // data register; status/command at +7
    uint16_t m_control_base;  // alternate status (read) / device control (write)
    uint8_t m_irq;            // the channel's IRQ line; unused while the driver polls
};

// The legacy (compatibility-mode) ports and IRQs of a PC's two IDE channels.
// More channels (a PCI controller in native mode) are more entries.
inline constexpr size_t kLegacyChannelCount = 2;
inline constexpr ChannelConfig kLegacyChannels[kLegacyChannelCount] = {
    {"primary", 0x1F0, 0x3F6, 14},
    {"secondary", 0x170, 0x376, 15},
};
inline constexpr size_t kDrivesPerChannel = 2;

// Time limits. ATA allows a disk up to 31 s to leave BSY after a reset when it
// must spin up; these are shorter, for a hobby kernel's boot and an emulator.
inline constexpr uint32_t kResetTimeoutMs = 5000;  // BSY clear after a software reset
inline constexpr uint32_t kReadyTimeoutMs = 2000;  // BSY clear and DRDY set, before a command
inline constexpr uint32_t kDataTimeoutMs = 5000;   // DRQ for each sector, the end of a command
inline constexpr uint32_t kFlushTimeoutMs = 15000; // FLUSH CACHE

enum class ChannelState : uint8_t {
    kUnprobed,
    kFloating,  // the status register reads 0xFF: no controller or no drive drives the bus
    kReady,     // reset done, drives classified
    kFailed,    // the reset timed out
};

[[nodiscard]] constexpr lib::StringView channel_state_name(ChannelState state) {
    switch (state) {
    case ChannelState::kUnprobed:
        return "not probed";
    case ChannelState::kFloating:
        return "floating bus (no controller or no drives)";
    case ChannelState::kReady:
        return "ready";
    case ChannelState::kFailed:
        return "reset timed out";
    }
    return "unknown";
}

// The most recent failed command on a channel, for reports.
struct CommandError {
    uint8_t m_command = 0;  // the ATA command code
    uint8_t m_status = 0;   // the status register at the failure
    uint8_t m_error = 0;    // the error register, when ERR was set
    Drive m_drive = Drive::kMaster;
    uint32_t m_lba = 0;
    block::Status m_result = block::Status::kOk;
};

struct ChannelStats {
    uint64_t m_commands = 0;  // commands issued (IDENTIFY, READ, WRITE, FLUSH)
    uint64_t m_errors = 0;    // commands that ended with ERR or DF
    uint64_t m_timeouts = 0;  // waits that ran out of time
    uint64_t m_resets = 0;    // software resets: the probe's, and after a timeout
};

// Serializes the commands on one channel. Core implements it; lock() may
// sleep, so the driver is called from threads, never from interrupt handlers.
class ChannelLock {
public:
    virtual void lock() = 0;
    virtual void unlock() = 0;

protected:
    constexpr ChannelLock() = default;
    ~ChannelLock() = default;
};

class Channel {
public:
    constexpr explicit Channel(const ChannelConfig& config) : m_config(&config) {}
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    [[nodiscard]] const ChannelConfig& config() const { return *m_config; }

    // The lock every command takes. Once, before probe().
    void set_lock(ChannelLock& lock);

    // Finds out what is on the channel: a status of 0xFF means a floating bus
    // (kFloating). Otherwise it disables the channel's interrupts, resets both
    // drives (SRST) and reads each drive's signature into `types`.
    [[nodiscard]] ChannelState probe(DeviceType (&types)[kDrivesPerChannel]);
    [[nodiscard]] ChannelState state() const { return m_state; }

    // IDENTIFY DEVICE: the drive's 256 words. kNotPresent if nothing answers
    // or the drive is not an ATA device (its signature in `type`), kIoError if
    // it refuses the command, kTimeout.
    [[nodiscard]] block::Status identify(Drive drive, uint16_t (&words)[kIdentifyWords],
                                         DeviceType& type);
    // READ SECTORS / WRITE SECTORS (LBA28, PIO): `count` sectors of
    // `sector_size` bytes from `lba`, into or from `buffer`, which holds
    // exactly count * sector_size bytes. Preconditions (asserted): 1 <= count
    // <= 256, lba + count <= 2^28, an even sector size of at most 4096.
    [[nodiscard]] block::Status read_sectors(Drive drive, uint32_t lba, uint32_t count,
                                             uint32_t sector_size, lib::Span<uint8_t> buffer);
    [[nodiscard]] block::Status write_sectors(Drive drive, uint32_t lba, uint32_t count,
                                              uint32_t sector_size,
                                              lib::Span<const uint8_t> data);
    // FLUSH CACHE: the drive's write cache to the medium.
    [[nodiscard]] block::Status flush_cache(Drive drive);

    [[nodiscard]] ChannelStats stats() const { return m_stats; }
    [[nodiscard]] CommandError last_error() const { return m_last_error; }

private:
    // These run with the lock held.
    [[nodiscard]] uint8_t alternate_status() const;
    void delay_400ns() const;
    void select(uint8_t device_register);
    [[nodiscard]] block::Status reset();
    [[nodiscard]] block::Status recover_if_needed();
    [[nodiscard]] DeviceType detect(Drive drive);
    // Polls until BSY is clear and, unless ERR or DF is set, (status & mask)
    // == mask: kOk, kIoError (ERR or DF), or kTimeout.
    [[nodiscard]] block::Status wait(uint8_t mask, uint32_t timeout_ms, uint8_t& status);
    // Selects the drive with `device_register` and waits for it to be ready.
    [[nodiscard]] block::Status prepare(uint8_t device_register);
    void issue(uint8_t command);
    // Records a failure (reading the error register on ERR) and returns `result`.
    [[nodiscard]] block::Status fail(block::Status result, uint8_t command, uint8_t status,
                                     Drive drive, uint32_t lba);

    const ChannelConfig* m_config;
    ChannelLock* m_lock = nullptr;
    ChannelState m_state = ChannelState::kUnprobed;
    bool m_needs_reset = false;  // after a timeout: reset before the next command
    ChannelStats m_stats;
    CommandError m_last_error;
};

// One ATA disk as a block device.
class AtaDevice final : public block::BlockDevice {
public:
    constexpr AtaDevice() = default;

    // Binds the device to `drive` on `channel`. Before init(), which runs
    // IDENTIFY DEVICE. `read_only`: register it without kCapabilityWrite.
    void attach(Channel& channel, Drive drive, bool read_only);
    [[nodiscard]] bool attached() const { return m_channel != nullptr; }

    [[nodiscard]] Channel* channel() const { return m_channel; }
    [[nodiscard]] Drive drive() const { return m_drive; }
    // After init(): what IDENTIFY DEVICE said, and its raw words.
    [[nodiscard]] const Identity& identity() const { return m_identity; }
    [[nodiscard]] lib::Span<const uint16_t> identify_words() const {
        return lib::Span<const uint16_t>{m_words, kIdentifyWords};
    }

private:
    [[nodiscard]] block::Status do_init(block::Info& info) override;
    [[nodiscard]] block::Status do_read(uint64_t lba, uint32_t count,
                                        lib::Span<uint8_t> buffer) override;
    [[nodiscard]] block::Status do_write(uint64_t lba, uint32_t count,
                                         lib::Span<const uint8_t> data) override;
    [[nodiscard]] block::Status do_flush() override;

    Channel* m_channel = nullptr;
    Drive m_drive = Drive::kMaster;
    bool m_read_only = false;
    uint16_t m_words[kIdentifyWords] = {};
    Identity m_identity;
};

}  // namespace valk::drivers::ata
