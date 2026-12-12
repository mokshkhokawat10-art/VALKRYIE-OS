#include "drivers/rtc.hpp"

#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/io.hpp"

namespace valk::drivers::rtc {

namespace {

constexpr uint16_t kIndexPort = 0x70;
constexpr uint16_t kDataPort = 0x71;
// Bit 7 of the index port masks NMIs while it is set.
constexpr uint8_t kNmiDisable = 0x80;

constexpr uint8_t kRegSecond = 0x00;
constexpr uint8_t kRegMinute = 0x02;
constexpr uint8_t kRegHour = 0x04;
constexpr uint8_t kRegDay = 0x07;
constexpr uint8_t kRegMonth = 0x08;
constexpr uint8_t kRegYear = 0x09;
constexpr uint8_t kRegStatusA = 0x0A;
constexpr uint8_t kRegStatusB = 0x0B;
constexpr uint8_t kRegStatusD = 0x0D;
constexpr uint8_t kRegCentury = 0x32;

constexpr uint8_t kStatusAUpdateInProgress = 0x80;

// An update takes under 2 ms; a port read takes about 1 µs.
constexpr uint32_t kUpdateWaitLimit = 100'000;
constexpr uint32_t kReadAttempts = 8;

// One register, with interrupts off (an interrupt handler must not get between
// the index and the data access) and NMIs masked by the index port. Reading
// the data port right away leaves the RTC in a defined state.
[[nodiscard]] uint8_t read_register(uint8_t reg) {
    const arch::InterruptGuard guard;
    arch::outb(kIndexPort, static_cast<uint8_t>(kNmiDisable | reg));
    return arch::inb(kDataPort);
}

// Selects a harmless register with bit 7 clear, which unmasks NMIs again.
void unmask_nmi() {
    const arch::InterruptGuard guard;
    arch::outb(kIndexPort, kRegStatusD);
    static_cast<void>(arch::inb(kDataPort));
}

[[nodiscard]] bool wait_for_update() {
    for (uint32_t i = 0; i < kUpdateWaitLimit; ++i) {
        if ((read_register(kRegStatusA) & kStatusAUpdateInProgress) == 0) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] RawTime read_raw() {
    RawTime raw;
    raw.m_second = read_register(kRegSecond);
    raw.m_minute = read_register(kRegMinute);
    raw.m_hour = read_register(kRegHour);
    raw.m_day = read_register(kRegDay);
    raw.m_month = read_register(kRegMonth);
    raw.m_year = read_register(kRegYear);
    raw.m_century = read_register(kRegCentury);
    raw.m_status_b = read_register(kRegStatusB);
    return raw;
}

[[nodiscard]] Status read_stable(RawTime& out) {
    // Without a clock the bus floats: every register reads 0xFF.
    if (read_register(kRegStatusA) == 0xFF && read_register(kRegStatusB) == 0xFF) {
        return Status::kNoClock;
    }
    if (!wait_for_update()) {
        return Status::kUnstable;
    }
    RawTime previous = read_raw();
    for (uint32_t attempt = 0; attempt < kReadAttempts; ++attempt) {
        if (!wait_for_update()) {
            return Status::kUnstable;
        }
        const RawTime current = read_raw();
        if (current == previous) {
            out = current;
            return Status::kOk;
        }
        previous = current;
    }
    return Status::kUnstable;
}

}  // namespace

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNoClock:
        return "no CMOS real-time clock";
    case Status::kUnstable:
        return "the clock kept changing while it was read";
    case Status::kInvalidTime:
        return "the clock holds an invalid date or time";
    }
    return "unknown status";
}

Status read(DateTime& out) {
    RawTime raw;
    const Status status = read_stable(raw);
    unmask_nmi();
    if (status != Status::kOk) {
        return status;
    }
    return decode(raw, out) ? Status::kOk : Status::kInvalidTime;
}

}  // namespace valk::drivers::rtc
