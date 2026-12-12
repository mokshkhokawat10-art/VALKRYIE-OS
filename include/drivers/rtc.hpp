#pragma once

// The CMOS real-time clock (ROADMAP 5.6, ARCHITECTURE.md §7): the battery-
// backed date and time behind ports 0x70 (index) and 0x71 (data). Read only,
// polled; the RTC interrupt (IRQ8) is not used.
//
// The decoding is constexpr and separate from the port access, so it can be
// checked at compile time: BCD or binary, 12- or 24-hour, and the century.

#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::drivers::rtc {

struct DateTime {
    uint16_t m_year = 0;  // e.g. 2026
    uint8_t m_month = 0;  // 1-12
    uint8_t m_day = 0;    // 1-31
    uint8_t m_hour = 0;   // 0-23
    uint8_t m_minute = 0;
    uint8_t m_second = 0;
};

// The CMOS registers as read, before decoding.
struct RawTime {
    uint8_t m_second = 0;
    uint8_t m_minute = 0;
    uint8_t m_hour = 0;  // bit 7: PM, in 12-hour mode
    uint8_t m_day = 0;
    uint8_t m_month = 0;
    uint8_t m_year = 0;     // 0-99
    uint8_t m_century = 0;  // register 0x32: not standard; 0 or garbage when absent
    uint8_t m_status_b = 0;

    friend constexpr bool operator==(const RawTime&, const RawTime&) = default;
};

// Status register B.
inline constexpr uint8_t kStatusB24Hour = 1u << 1;
inline constexpr uint8_t kStatusBBinary = 1u << 2;
inline constexpr uint8_t kHourPm = 0x80;

[[nodiscard]] constexpr bool is_bcd(uint8_t value) {
    return (value & 0x0F) <= 9 && (value >> 4) <= 9;
}

[[nodiscard]] constexpr uint8_t bcd_to_binary(uint8_t value) {
    return static_cast<uint8_t>((value >> 4) * 10 + (value & 0x0F));
}

[[nodiscard]] constexpr bool is_leap_year(uint32_t year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

// Precondition: 1 <= month <= 12.
[[nodiscard]] constexpr uint8_t days_in_month(uint32_t year, uint8_t month) {
    constexpr uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month == 2 && is_leap_year(year) ? 29 : kDays[month - 1];
}

[[nodiscard]] constexpr bool is_valid(const DateTime& t) {
    return t.m_month >= 1 && t.m_month <= 12 && t.m_day >= 1 &&
           t.m_day <= days_in_month(t.m_year, t.m_month) && t.m_hour <= 23 &&
           t.m_minute <= 59 && t.m_second <= 59;
}

// The day of the week, 0 = Sunday (Sakamoto's method, Gregorian calendar).
// Precondition: a valid date.
[[nodiscard]] constexpr uint8_t weekday(uint32_t year, uint8_t month, uint8_t day) {
    constexpr uint8_t kOffsets[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 3) {
        --year;
    }
    return static_cast<uint8_t>((year + year / 4 - year / 100 + year / 400 +
                                 kOffsets[month - 1] + day) % 7);
}

// Decodes the registers by the format in status B. The century comes from
// m_century when it holds 19-21 (QEMU and most PCs keep it in register 0x32);
// otherwise the year is taken as 20xx. False if a field is out of range or
// not BCD in BCD mode.
[[nodiscard]] constexpr bool decode(const RawTime& raw, DateTime& out) {
    const bool binary = (raw.m_status_b & kStatusBBinary) != 0;
    const bool hour24 = (raw.m_status_b & kStatusB24Hour) != 0;
    const bool pm = !hour24 && (raw.m_hour & kHourPm) != 0;
    const uint8_t fields[6] = {raw.m_second, raw.m_minute,
                               static_cast<uint8_t>(hour24 ? raw.m_hour : raw.m_hour & 0x7F),
                               raw.m_day, raw.m_month, raw.m_year};
    uint8_t values[6] = {};
    for (int i = 0; i < 6; ++i) {
        if (!binary && !is_bcd(fields[i])) {
            return false;
        }
        values[i] = binary ? fields[i] : bcd_to_binary(fields[i]);
    }
    uint8_t hour = values[2];
    if (!hour24) {
        if (hour < 1 || hour > 12) {
            return false;
        }
        if (pm && hour != 12) {
            hour = static_cast<uint8_t>(hour + 12);
        } else if (!pm && hour == 12) {
            hour = 0;
        }
    }
    uint32_t century = 20;
    const uint8_t raw_century =
        binary ? raw.m_century : (is_bcd(raw.m_century) ? bcd_to_binary(raw.m_century) : 0);
    if (raw_century >= 19 && raw_century <= 21) {
        century = raw_century;
    }
    if (values[5] > 99) {
        return false;
    }
    const DateTime result{static_cast<uint16_t>(century * 100 + values[5]), values[4], values[3],
                          hour, values[1], values[0]};
    if (!is_valid(result)) {
        return false;
    }
    out = result;
    return true;
}

static_assert(bcd_to_binary(0x59) == 59 && is_bcd(0x59) && !is_bcd(0x5A));
static_assert(days_in_month(2024, 2) == 29 && days_in_month(2100, 2) == 28);
static_assert(weekday(2026, 12, 11) == 5, "11 December 2026 is a Friday");
static_assert(weekday(2000, 1, 1) == 6, "1 January 2000 was a Saturday");

enum class Status : uint8_t {
    kOk,
    kNoClock,     // the status registers read as a floating bus
    kUnstable,    // two consecutive reads never agreed
    kInvalidTime, // the registers hold an impossible date or time
};

[[nodiscard]] lib::StringView status_name(Status status);

// Reads the date and time: waits out an update in progress, then reads every
// register until two reads in a row agree, so a second boundary cannot mix
// two times. Interrupts and NMIs are off for each register access. Bounded:
// never hangs on a missing or broken clock.
[[nodiscard]] Status read(DateTime& out);

}  // namespace valk::drivers::rtc
