#pragma once

// Machine reset and power-off (ROADMAP 5.3), the mechanisms that need no
// firmware tables. Real ACPI (the FADT and the \_S5 sleep type from the DSDT)
// is P2.

namespace valk::drivers::power {

// Pulses the CPU reset line through the 8042 keyboard controller (command
// 0xFE). Returns only if the machine is still running a moment later.
void reset_via_keyboard_controller();

// Resets by a triple fault: an empty IDT, then an exception. Never returns.
[[noreturn]] void reset_via_triple_fault();

// Writes the "sleep state S5" command to the ACPI power-management control
// port that QEMU (0x604), Bochs and old QEMU (0xB004) and VirtualBox (0x4004)
// use. Returns only if none of them powered the machine off.
void power_off_emulator();

}  // namespace valk::drivers::power
