#pragma once

// Hardware information for applications (ROADMAP 10.9, ARCHITECTURE.md §9):
// the kernel's device registry and a summary of the machine, read-only,
// through system calls 22 (device_info) and 23 (hardware_info).
//
//     syscall::DeviceRecord device{};
//     for (size_t i = 0; ulib::device_info(i, device).value_or(false); ++i) {
//         ulib::println("%s: %s", ulib::field(device.m_name), ulib::field(device.m_description));
//     }
//
// The records are the ABI's (syscall/abi.hpp), filled by the kernel into the
// caller's own memory; the names below turn their numbers into words.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/result.hpp"

namespace valk::ulib {

// Device `index` of the registry (0 first, in id order) into `out`: true, or
// false past the last.
[[nodiscard]] Result<bool> device_info(size_t index, syscall::DeviceRecord& out);

// The machine as a whole into `out`.
[[nodiscard]] Result<Done> hardware_info(syscall::HardwareRecord& out);

// A record's NUL-terminated text field, bounded by its size.
template <size_t N>
[[nodiscard]] constexpr lib::StringView field(const char (&text)[N]) {
    size_t n = 0;
    while (n < N && text[n] != '\0') {
        ++n;
    }
    return lib::StringView{text, n};
}

[[nodiscard]] constexpr lib::StringView device_bus_name(uint8_t bus) {
    constexpr lib::StringView kNames[] = {"root", "platform", "ACPI", "PCI", "storage"};
    return bus < sizeof(kNames) / sizeof(kNames[0]) ? kNames[bus] : lib::StringView{"?"};
}

[[nodiscard]] constexpr lib::StringView device_state_name(uint8_t state) {
    constexpr lib::StringView kNames[] = {"bound",    "no driver", "unsupported", "failed",
                                          "detached", "not used",  "absent"};
    return state < sizeof(kNames) / sizeof(kNames[0]) ? kNames[state] : lib::StringView{"?"};
}

[[nodiscard]] constexpr lib::StringView device_class_name(uint8_t device_class) {
    constexpr lib::StringView kNames[] = {
        "unknown", "system",  "bridge",     "processor", "interrupt controller", "timer",
        "power",   "storage", "network",    "display",   "multimedia",           "input",
        "serial",  "serial bus", "memory",  "other",
    };
    static_assert(sizeof(kNames) / sizeof(kNames[0]) == syscall::kDeviceClassCount);
    return device_class < syscall::kDeviceClassCount ? kNames[device_class]
                                                     : lib::StringView{"?"};
}

[[nodiscard]] constexpr lib::StringView interrupt_mode_name(uint8_t mode) {
    constexpr lib::StringView kNames[] = {"none", "IRQ", "INTx", "MSI", "MSI-X", "polled"};
    return mode < sizeof(kNames) / sizeof(kNames[0]) ? kNames[mode] : lib::StringView{"?"};
}

[[nodiscard]] constexpr lib::StringView resource_kind_name(uint8_t kind) {
    constexpr lib::StringView kNames[] = {"none", "I/O", "memory", "IRQ", "vector", "buses"};
    return kind < sizeof(kNames) / sizeof(kNames[0]) ? kNames[kind] : lib::StringView{"?"};
}

}  // namespace valk::ulib
