#pragma once

// Early kernel log (ARCHITECTURE.md §3, §7) on two outputs: COM1 and, once
// attached, the VGA text display. Both get the same text. Polled and
// unbuffered, so it works from kmain's first line, with interrupts off and
// inside panic(). Each output that is not set up, or whose device has failed,
// drops the text: the log never stops the boot. ROADMAP 2.1 adds a
// format-string front end and generalizes the outputs.

#include <stddef.h>
#include <stdint.h>

#include "drivers/vga_text.hpp"
#include "lib/string_view.hpp"

namespace valk::log {

// Sets up COM1. False if no working UART answers there; serial output then stays off.
[[nodiscard]] bool init();

// Initializes the VGA text display on `buffer`, which the caller has mapped
// (drivers do not translate addresses: ARCHITECTURE.md §7), and sends all later
// output to it as well.
void attach_vga(volatile drivers::vga::TextBuffer& buffer);

// Colours of the text that follows on VGA. Serial has no colours.
void set_vga_color(drivers::vga::Color fg, drivers::vga::Color bg);

// On serial each '\n' goes out as CR LF: a terminal in raw mode, as QEMU's
// `-serial stdio` sets up, would otherwise not return to column 0. VGA gets '\n'.
void write(lib::StringView text);

// 0x-prefixed uppercase hexadecimal, zero-padded to at least min_digits digits.
void write_hex(uint64_t value, size_t min_digits = 1);

void write_dec(uint64_t value);

// Ends the current line unless the last character written was '\n' (or
// nothing has been written).
void ensure_line_start();

// Waits until every byte written so far has left the UART.
void flush();

}  // namespace valk::log
