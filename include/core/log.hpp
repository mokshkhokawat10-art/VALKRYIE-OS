#pragma once

// Early kernel log on COM1 (ARCHITECTURE.md §3, §7). Polled and unbuffered, so
// it works from kmain's first line, with interrupts off and inside panic().
// Before init(), and once the port has failed, every call does nothing: the
// log never stops the boot. ROADMAP 1.6 adds the VGA console as a second
// output, 2.1 a format-string front end.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::log {

// Sets up COM1. False if no working UART answers there; the log then stays off.
[[nodiscard]] bool init();

// Each '\n' goes out as CR LF: a terminal in raw mode, as QEMU's
// `-serial stdio` sets up, would otherwise not return to column 0.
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
