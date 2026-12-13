// The ATA/IDE PIO driver (ROADMAP 9.2, drivers/ata.hpp).

#include "drivers/ata.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/io.hpp"
#include "core/assert.hpp"
#include "drivers/ata_identify.hpp"
#include "drivers/block_device.hpp"
#include "drivers/pit.hpp"
#include "lib/span.hpp"

namespace valk::drivers::ata {

namespace {

using block::Status;

// Command block registers, offsets from m_command_base.
constexpr uint16_t kRegData = 0;
constexpr uint16_t kRegError = 1;     // read
constexpr uint16_t kRegFeatures = 1;  // write
constexpr uint16_t kRegSectorCount = 2;
constexpr uint16_t kRegLbaLow = 3;
constexpr uint16_t kRegLbaMid = 4;
constexpr uint16_t kRegLbaHigh = 5;
constexpr uint16_t kRegDevice = 6;
constexpr uint16_t kRegStatus = 7;   // read; reading it acknowledges the interrupt
constexpr uint16_t kRegCommand = 7;  // write

// Device control register (control block, write).
constexpr uint8_t kControlNoInterrupts = 0x02;  // nIEN: the drive asserts no INTRQ
constexpr uint8_t kControlReset = 0x04;         // SRST: resets both drives

// Status register bits.
constexpr uint8_t kStatusErr = 0x01;   // the command failed; see the error register
constexpr uint8_t kStatusDrq = 0x08;   // the drive wants to move a block of data
constexpr uint8_t kStatusDf = 0x20;    // device fault
constexpr uint8_t kStatusDrdy = 0x40;  // the drive accepts commands
constexpr uint8_t kStatusBsy = 0x80;   // the drive owns the registers
// A floating bus (no drive pulls the lines down) reads all ones.
constexpr uint8_t kFloatingBus = 0xFF;

// Commands (ATA/ATAPI-6).
constexpr uint8_t kCmdReadSectors = 0x20;
constexpr uint8_t kCmdWriteSectors = 0x30;
constexpr uint8_t kCmdFlushCache = 0xE7;
constexpr uint8_t kCmdIdentifyDevice = 0xEC;

// The poll-count backstop behind the PIT-measured limits: no port read takes
// less than 10 ns, so 100000 polls take at least 1 ms.
constexpr uint64_t kPollsPerMs = 100'000;

// The reset's pulse and settling time (ATA: SRST for at least 5 µs, then
// 2 ms before the status means anything).
constexpr uint32_t kResetPulseUs = 5;
constexpr uint32_t kResetSettleUs = 2000;

class LockGuard {
public:
    explicit LockGuard(ChannelLock* lock) : m_lock(lock) {
        VALK_ASSERT(m_lock != nullptr, "ata: channel used before set_lock()");
        m_lock->lock();
    }
    ~LockGuard() { m_lock->unlock(); }
    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;

private:
    ChannelLock* m_lock;
};

}  // namespace

// ---- Channel ------------------------------------------------------------------------

void Channel::set_lock(ChannelLock& lock) {
    VALK_ASSERT(m_lock == nullptr, "ata: channel lock set twice");
    m_lock = &lock;
}

uint8_t Channel::alternate_status() const {
    return arch::inb(m_config->m_control_base);
}

// Four reads of the alternate status take at least 400 ns on an ISA-timed
// bus: the time a drive may take to drive the status after a selection or a
// command.
void Channel::delay_400ns() const {
    for (int i = 0; i < 4; ++i) {
        static_cast<void>(alternate_status());
    }
}

void Channel::select(uint8_t device_register) {
    arch::outb(static_cast<uint16_t>(m_config->m_command_base + kRegDevice), device_register);
    delay_400ns();
}

Status Channel::wait(uint8_t mask, uint32_t timeout_ms, uint8_t& status) {
    pit::Stopwatch watch;
    watch.start();
    const uint64_t limit_us = uint64_t{timeout_ms} * 1000;
    const uint64_t max_polls = uint64_t{timeout_ms} * kPollsPerMs;
    for (uint64_t polls = 0;; ++polls) {
        status = alternate_status();
        if ((status & kStatusBsy) == 0) {
            if ((status & (kStatusErr | kStatusDf)) != 0) {
                return Status::kIoError;
            }
            if ((status & mask) == mask) {
                return Status::kOk;
            }
        }
        if (polls >= max_polls || watch.elapsed_us() >= limit_us) {
            ++m_stats.m_timeouts;
            m_needs_reset = true;
            return Status::kTimeout;
        }
    }
}

Status Channel::reset() {
    ++m_stats.m_resets;
    const auto control = m_config->m_control_base;
    arch::outb(control, kControlNoInterrupts | kControlReset);
    pit::Stopwatch watch;
    watch.start();
    for (uint32_t polls = 0; polls < kResetPulseUs * 100 && watch.elapsed_us() < kResetPulseUs;
         ++polls) {
        static_cast<void>(alternate_status());
    }
    arch::outb(control, kControlNoInterrupts);
    watch.start();
    for (uint32_t polls = 0; polls < kResetSettleUs * 100 && watch.elapsed_us() < kResetSettleUs;
         ++polls) {
        static_cast<void>(alternate_status());
    }
    // After a reset ERR may be set (the error register holds the diagnostic
    // code); only BSY matters here.
    uint8_t status = 0;
    if (wait(0, kResetTimeoutMs, status) == Status::kTimeout) {
        return Status::kTimeout;
    }
    m_needs_reset = false;
    return Status::kOk;
}

Status Channel::recover_if_needed() {
    return m_needs_reset ? reset() : Status::kOk;
}

DeviceType Channel::detect(Drive drive) {
    const auto base = m_config->m_command_base;
    select(select_register(drive));
    uint8_t status = alternate_status();
    if (status == kFloatingBus) {
        return DeviceType::kNone;
    }
    if ((status & kStatusBsy) != 0 &&
        wait(0, kReadyTimeoutMs, status) == Status::kTimeout) {
        return DeviceType::kUnknown;  // something that stays busy
    }
    const uint8_t mid = arch::inb(static_cast<uint16_t>(base + kRegLbaMid));
    const uint8_t high = arch::inb(static_cast<uint16_t>(base + kRegLbaHigh));
    const DeviceType type = classify_signature(mid, high);
    // A packet device may report a status of 0 after a reset; trust its signature.
    if (type == DeviceType::kAtapi || type == DeviceType::kSatapi) {
        return type;
    }
    // Nothing drives the bus at this position (an emulator's absent drive).
    if (status == 0) {
        return DeviceType::kNone;
    }
    return type;
}

ChannelState Channel::probe(DeviceType (&types)[kDrivesPerChannel]) {
    LockGuard guard(m_lock);
    types[0] = DeviceType::kNone;
    types[1] = DeviceType::kNone;
    const uint8_t status =
        arch::inb(static_cast<uint16_t>(m_config->m_command_base + kRegStatus));
    if (status == kFloatingBus && alternate_status() == kFloatingBus) {
        m_state = ChannelState::kFloating;
        return m_state;
    }
    if (reset() != Status::kOk) {
        m_state = ChannelState::kFailed;
        return m_state;
    }
    types[0] = detect(Drive::kMaster);
    types[1] = detect(Drive::kSlave);
    m_state = ChannelState::kReady;
    return m_state;
}

Status Channel::prepare(uint8_t device_register) {
    if (const Status status = recover_if_needed(); status != Status::kOk) {
        return status;
    }
    // The registers may be written only while BSY is clear.
    uint8_t status = 0;
    if (wait(0, kReadyTimeoutMs, status) == Status::kTimeout) {
        return Status::kTimeout;
    }
    select(device_register);
    // The selected drive must be ready (DRDY). ERR may remain from its
    // previous command until this one is written, so only BSY, DRDY and DF
    // count here.
    pit::Stopwatch watch;
    watch.start();
    const uint64_t max_polls = uint64_t{kReadyTimeoutMs} * kPollsPerMs;
    for (uint64_t polls = 0;; ++polls) {
        status = alternate_status();
        if ((status & kStatusBsy) == 0) {
            if ((status & kStatusDf) != 0) {
                return Status::kIoError;
            }
            if ((status & kStatusDrdy) != 0) {
                return Status::kOk;
            }
        }
        if (polls >= max_polls || watch.elapsed_us() >= uint64_t{kReadyTimeoutMs} * 1000) {
            ++m_stats.m_timeouts;
            m_needs_reset = true;
            return Status::kTimeout;
        }
    }
}

void Channel::issue(uint8_t command) {
    arch::outb(static_cast<uint16_t>(m_config->m_command_base + kRegCommand), command);
    ++m_stats.m_commands;
    delay_400ns();
}

Status Channel::fail(Status result, uint8_t command, uint8_t status, Drive drive, uint32_t lba) {
    CommandError error;
    error.m_command = command;
    error.m_status = status;
    error.m_error = (status & kStatusErr) != 0
                        ? arch::inb(static_cast<uint16_t>(m_config->m_command_base + kRegError))
                        : 0;
    error.m_drive = drive;
    error.m_lba = lba;
    error.m_result = result;
    m_last_error = error;
    if (result == Status::kIoError) {
        ++m_stats.m_errors;
    }
    return result;
}

Status Channel::identify(Drive drive, uint16_t (&words)[kIdentifyWords], DeviceType& type) {
    LockGuard guard(m_lock);
    const auto base = m_config->m_command_base;
    type = DeviceType::kNone;
    if (const Status status = recover_if_needed(); status != Status::kOk) {
        return status;
    }
    select(select_register(drive));
    uint8_t status = alternate_status();
    if (status == kFloatingBus) {
        return Status::kNotPresent;
    }
    if (wait(0, kReadyTimeoutMs, status) == Status::kTimeout) {
        return fail(Status::kTimeout, kCmdIdentifyDevice, status, drive, 0);
    }
    type = classify_signature(arch::inb(static_cast<uint16_t>(base + kRegLbaMid)),
                              arch::inb(static_cast<uint16_t>(base + kRegLbaHigh)));
    // Status 0: nothing drives the bus here, whatever the signature registers
    // read (an emulator's absent drive reads FF/FF), except a packet device,
    // which may show 0 after a reset.
    if (status == 0 && type != DeviceType::kAtapi && type != DeviceType::kSatapi) {
        type = DeviceType::kNone;
        return Status::kNotPresent;
    }
    if (type != DeviceType::kAta) {
        return Status::kNotPresent;
    }

    arch::outb(static_cast<uint16_t>(base + kRegSectorCount), 0);
    arch::outb(static_cast<uint16_t>(base + kRegLbaLow), 0);
    arch::outb(static_cast<uint16_t>(base + kRegLbaMid), 0);
    arch::outb(static_cast<uint16_t>(base + kRegLbaHigh), 0);
    issue(kCmdIdentifyDevice);
    status = arch::inb(static_cast<uint16_t>(base + kRegStatus));
    if (status == 0) {
        type = DeviceType::kNone;
        return Status::kNotPresent;
    }
    const Status result = wait(kStatusDrq, kDataTimeoutMs, status);
    if (result == Status::kIoError) {
        // A packet device aborts IDENTIFY DEVICE and shows its signature.
        type = classify_signature(arch::inb(static_cast<uint16_t>(base + kRegLbaMid)),
                                  arch::inb(static_cast<uint16_t>(base + kRegLbaHigh)));
        if (type != DeviceType::kAta) {
            return Status::kNotPresent;
        }
    }
    if (result != Status::kOk) {
        return fail(result, kCmdIdentifyDevice, status, drive, 0);
    }
    arch::insw(static_cast<uint16_t>(base + kRegData), words, kIdentifyWords);
    static_cast<void>(arch::inb(static_cast<uint16_t>(base + kRegStatus)));
    return Status::kOk;
}

Status Channel::read_sectors(Drive drive, uint32_t lba, uint32_t count, uint32_t sector_size,
                             lib::Span<uint8_t> buffer) {
    VALK_ASSERT(count >= 1 && count <= kLba28MaxCount, "ata: sector count outside 1-256");
    VALK_ASSERT(uint64_t{lba} + count <= (uint64_t{1} << 28), "ata: request past LBA28");
    VALK_ASSERT(sector_size >= 2 && sector_size <= block::kMaxSectorSize && (sector_size & 1) == 0,
                "ata: bad sector size");
    VALK_ASSERT(buffer.size() == uint64_t{count} * sector_size, "ata: buffer size not checked");
    LockGuard guard(m_lock);
    const auto base = m_config->m_command_base;
    if (const Status status = prepare(lba28_device_register(drive, lba)); status != Status::kOk) {
        return fail(status, kCmdReadSectors, alternate_status(), drive, lba);
    }
    arch::outb(static_cast<uint16_t>(base + kRegFeatures), 0);
    arch::outb(static_cast<uint16_t>(base + kRegSectorCount), lba28_count_register(count));
    arch::outb(static_cast<uint16_t>(base + kRegLbaLow), static_cast<uint8_t>(lba & 0xFF));
    arch::outb(static_cast<uint16_t>(base + kRegLbaMid), static_cast<uint8_t>((lba >> 8) & 0xFF));
    arch::outb(static_cast<uint16_t>(base + kRegLbaHigh),
               static_cast<uint8_t>((lba >> 16) & 0xFF));
    issue(kCmdReadSectors);

    const size_t words = sector_size / 2;
    uint8_t status = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (const Status result = wait(kStatusDrq, kDataTimeoutMs, status);
            result != Status::kOk) {
            return fail(result, kCmdReadSectors, status, drive, lba + i);
        }
        arch::insw(static_cast<uint16_t>(base + kRegData), buffer.data() + size_t{i} * sector_size,
                   words);
    }
    delay_400ns();
    if (const Status result = wait(0, kDataTimeoutMs, status); result != Status::kOk) {
        return fail(result, kCmdReadSectors, status, drive, lba + count - 1);
    }
    static_cast<void>(arch::inb(static_cast<uint16_t>(base + kRegStatus)));
    return Status::kOk;
}

Status Channel::write_sectors(Drive drive, uint32_t lba, uint32_t count, uint32_t sector_size,
                              lib::Span<const uint8_t> data) {
    VALK_ASSERT(count >= 1 && count <= kLba28MaxCount, "ata: sector count outside 1-256");
    VALK_ASSERT(uint64_t{lba} + count <= (uint64_t{1} << 28), "ata: request past LBA28");
    VALK_ASSERT(sector_size >= 2 && sector_size <= block::kMaxSectorSize && (sector_size & 1) == 0,
                "ata: bad sector size");
    VALK_ASSERT(data.size() == uint64_t{count} * sector_size, "ata: buffer size not checked");
    LockGuard guard(m_lock);
    const auto base = m_config->m_command_base;
    if (const Status status = prepare(lba28_device_register(drive, lba)); status != Status::kOk) {
        return fail(status, kCmdWriteSectors, alternate_status(), drive, lba);
    }
    arch::outb(static_cast<uint16_t>(base + kRegFeatures), 0);
    arch::outb(static_cast<uint16_t>(base + kRegSectorCount), lba28_count_register(count));
    arch::outb(static_cast<uint16_t>(base + kRegLbaLow), static_cast<uint8_t>(lba & 0xFF));
    arch::outb(static_cast<uint16_t>(base + kRegLbaMid), static_cast<uint8_t>((lba >> 8) & 0xFF));
    arch::outb(static_cast<uint16_t>(base + kRegLbaHigh),
               static_cast<uint8_t>((lba >> 16) & 0xFF));
    issue(kCmdWriteSectors);

    const auto data_port = static_cast<uint16_t>(base + kRegData);
    uint8_t status = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (const Status result = wait(kStatusDrq, kDataTimeoutMs, status);
            result != Status::kOk) {
            return fail(result, kCmdWriteSectors, status, drive, lba + i);
        }
        // One word at a time, little-endian: the data may be unaligned, and
        // a plain loop leaves the drive time between words (no rep outsw).
        const uint8_t* sector = data.data() + size_t{i} * sector_size;
        for (size_t offset = 0; offset < sector_size; offset += 2) {
            const auto word =
                static_cast<uint16_t>(sector[offset] | (uint32_t{sector[offset + 1]} << 8));
            arch::outw(data_port, word);
        }
    }
    // The drive writes the last sector, then clears BSY; ERR or DF report a failure.
    delay_400ns();
    if (const Status result = wait(0, kDataTimeoutMs, status); result != Status::kOk) {
        return fail(result, kCmdWriteSectors, status, drive, lba + count - 1);
    }
    static_cast<void>(arch::inb(static_cast<uint16_t>(base + kRegStatus)));
    return Status::kOk;
}

Status Channel::flush_cache(Drive drive) {
    LockGuard guard(m_lock);
    if (const Status status = prepare(lba28_device_register(drive, 0)); status != Status::kOk) {
        return fail(status, kCmdFlushCache, alternate_status(), drive, 0);
    }
    issue(kCmdFlushCache);
    uint8_t status = 0;
    if (const Status result = wait(0, kFlushTimeoutMs, status); result != Status::kOk) {
        return fail(result, kCmdFlushCache, status, drive, 0);
    }
    static_cast<void>(arch::inb(static_cast<uint16_t>(m_config->m_command_base + kRegStatus)));
    return Status::kOk;
}

// ---- AtaDevice ----------------------------------------------------------------------

void AtaDevice::attach(Channel& channel, Drive drive, bool read_only) {
    VALK_ASSERT(!initialized(), "ata: attach() after init()");
    m_channel = &channel;
    m_drive = drive;
    m_read_only = read_only;
}

Status AtaDevice::do_init(block::Info& info) {
    VALK_ASSERT(m_channel != nullptr, "ata: init() before attach()");
    DeviceType type = DeviceType::kNone;
    if (const Status status = m_channel->identify(m_drive, m_words, type);
        status != Status::kOk) {
        return status;
    }
    m_identity = parse_identify(m_words);
    if (!m_identity.m_ata) {
        return Status::kNotPresent;
    }
    const uint64_t capacity = lba28_capacity(m_identity);
    const uint32_t sector_size = m_identity.m_logical_sector_size;
    // CHS-only drives (no LBA) and sizes the block layer cannot take.
    if (!m_identity.m_lba || capacity == 0 || !block::is_valid_sector_size(sector_size)) {
        return Status::kBadGeometry;
    }
    info.m_kind = block::Kind::kAtaPio;
    info.m_model = lib::StringView{m_identity.m_model};
    info.m_geometry = block::Geometry{.m_sector_size = sector_size, .m_sector_count = capacity};
    info.m_capabilities = block::kCapabilityRead |
                          (m_read_only ? 0 : block::kCapabilityWrite) |
                          (m_identity.m_flush_cache ? block::kCapabilityFlush : 0) |
                          (m_identity.m_removable ? block::kCapabilityRemovable : 0);
    return Status::kOk;
}

Status AtaDevice::do_read(uint64_t lba, uint32_t count, lib::Span<uint8_t> buffer) {
    if (!lba28_request_ok(lba, count, sector_count())) {
        return Status::kOutOfRange;
    }
    return m_channel->read_sectors(m_drive, static_cast<uint32_t>(lba), count, sector_size(),
                                   buffer);
}

Status AtaDevice::do_write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data) {
    VALK_ASSERT(!m_read_only, "ata: write to a read-only disk not refused");
    if (!lba28_request_ok(lba, count, sector_count())) {
        return Status::kOutOfRange;
    }
    return m_channel->write_sectors(m_drive, static_cast<uint32_t>(lba), count, sector_size(),
                                    data);
}

Status AtaDevice::do_flush() {
    return m_channel->flush_cache(m_drive);
}

}  // namespace valk::drivers::ata
