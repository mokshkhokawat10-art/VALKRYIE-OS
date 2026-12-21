#pragma once

// The sleep types in a definition block's AML (ROADMAP 10.6): the values that
// put the machine into sleep state Sx, from the \_Sx objects of the DSDT or an
// SSDT. constexpr, no hardware access; checked in kernel/acpi/acpi_checks.cpp.
//
// The kernel has no AML interpreter. It recognises the encoding firmware uses
// for these objects (ACPI 6.5, 20.2.5 and 20.2.6):
//
//   NameOp (0x08) ['\'] '_' 'S' digit '_'  PackageOp (0x12) PkgLength NumElements
//   then SLP_TYPa, SLP_TYPb, ... each ZeroOp, OneOp, OnesOp or a Byte/Word/DWord/QWord constant
//
// as QEMU, SeaBIOS and OVMF emit `Name (_S5, Package (0x04) {Zero, Zero, Zero, Zero})`.
// An \_Sx defined by a method, or inside a conditional that only an
// interpreter can evaluate, is not found: the state then counts as absent,
// and power-off falls back to the kernel's other mechanisms.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"

namespace valk::acpi {

struct SleepType {
    uint8_t m_a = 0;  // SLP_TYPa: PM1a control, bits 10-12
    uint8_t m_b = 0;  // SLP_TYPb: PM1b control
};

namespace detail {

inline constexpr uint8_t kAmlNameOp = 0x08;
inline constexpr uint8_t kAmlRootChar = '\\';
inline constexpr uint8_t kAmlPackageOp = 0x12;
inline constexpr uint8_t kAmlZeroOp = 0x00;
inline constexpr uint8_t kAmlOneOp = 0x01;
inline constexpr uint8_t kAmlOnesOp = 0xFF;
inline constexpr uint8_t kAmlBytePrefix = 0x0A;
inline constexpr uint8_t kAmlWordPrefix = 0x0B;
inline constexpr uint8_t kAmlDWordPrefix = 0x0C;
inline constexpr uint8_t kAmlQWordPrefix = 0x0E;

// An integer data object at `at`; advances `at` past it. False for anything
// else or if it runs past the bytes.
[[nodiscard]] constexpr bool aml_integer(lib::Span<const uint8_t> b, size_t& at, uint64_t& value) {
    if (at >= b.size()) {
        return false;
    }
    const uint8_t op = b[at];
    size_t width = 0;
    switch (op) {
    case kAmlZeroOp:
        value = 0;
        ++at;
        return true;
    case kAmlOneOp:
        value = 1;
        ++at;
        return true;
    case kAmlOnesOp:
        value = ~uint64_t{0};
        ++at;
        return true;
    case kAmlBytePrefix:
        width = 1;
        break;
    case kAmlWordPrefix:
        width = 2;
        break;
    case kAmlDWordPrefix:
        width = 4;
        break;
    case kAmlQWordPrefix:
        width = 8;
        break;
    default:
        return false;
    }
    if (b.size() - at - 1 < width) {
        return false;
    }
    value = 0;
    for (size_t i = 0; i < width; ++i) {
        value |= uint64_t{b[at + 1 + i]} << (8 * i);
    }
    at += 1 + width;
    return true;
}

}  // namespace detail

// Finds \_S<state>_ (state 0-5) in `aml`, a definition block's bytes after its
// 36-byte header, and stores its two sleep types. False if there is none in
// the form above.
[[nodiscard]] constexpr bool find_sleep_type(lib::Span<const uint8_t> aml, uint8_t state,
                                             SleepType& out) {
    using namespace detail;
    if (state > 5 || aml.size() < 8) {
        return false;
    }
    const auto digit = static_cast<uint8_t>('0' + state);
    for (size_t i = 1; i + 4 < aml.size(); ++i) {
        if (aml[i] != '_' || aml[i + 1] != 'S' || aml[i + 2] != digit || aml[i + 3] != '_') {
            continue;
        }
        const bool named = aml[i - 1] == kAmlNameOp ||
                           (i >= 2 && aml[i - 1] == kAmlRootChar && aml[i - 2] == kAmlNameOp);
        size_t at = i + 4;
        if (!named || at >= aml.size() || aml[at] != kAmlPackageOp) {
            continue;
        }
        ++at;
        if (at >= aml.size()) {
            return false;
        }
        // PkgLength: the lead byte's bits 6-7 count the bytes that follow it.
        at += 1 + (aml[at] >> 6);
        if (at >= aml.size()) {
            return false;
        }
        const uint8_t elements = aml[at++];
        uint64_t a = 0;
        if (elements == 0 || !aml_integer(aml, at, a)) {
            continue;
        }
        uint64_t b = a;
        if (elements >= 2 && !aml_integer(aml, at, b)) {
            continue;
        }
        out = SleepType{static_cast<uint8_t>(a & 0x7), static_cast<uint8_t>(b & 0x7)};
        return true;
    }
    return false;
}

}  // namespace valk::acpi
