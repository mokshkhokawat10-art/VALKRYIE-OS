#pragma once

// The log's sinks for the boot output devices (ARCHITECTURE.md §7): COM1 and
// the console. They adapt a driver and the console to log::Sink, so they live
// in core, above what they use. kmain owns the instances and registers them.

#include <stdint.h>

#include "console/console.hpp"
#include "core/log.hpp"
#include "drivers/uart16550.hpp"
#include "lib/string_view.hpp"

namespace valk::log {

// A 16550 UART. Each '\n' goes out as CR LF: a terminal in raw mode, as QEMU's
// `-serial stdio` sets up, would otherwise not return to column 0. No colours.
class SerialSink final : public Sink {
public:
    // Port base of the UART. Touches no hardware.
    constexpr explicit SerialSink(uint16_t port) : m_uart(port) {}

    // Sets up the UART. False if no working UART answers; the sink then drops
    // all text. After one transmit timeout it drops all text too, so a dead
    // UART costs one bounded wait, not one per byte.
    [[nodiscard]] bool init();

    void write(Level level, lib::StringView text) override;
    void flush() override;

private:
    enum class State : uint8_t {
        kOff,      // before init(), or no UART
        kReady,
        kFaulted,  // the UART stopped taking bytes
    };

    void put(char c);

    drivers::Uart16550 m_uart;
    State m_state = State::kOff;
};

// A console (console/console.hpp), whichever screen it shows. Raw text and
// kInfo messages use the console's colours; kDebug is dark grey, kWarn yellow
// and kError light red, on the console's background. Line ends are always
// written in the console's colours: when a '\n' scrolls the screen, the new row
// takes the colours in effect, and the screen should not depend on the level
// of the line that scrolled it.
//
// Other code may write to the same console. When the log starts a line and
// that output has left the cursor inside a row, the sink starts a new row
// first, so log lines always begin at column 0.
class ConsoleSink final : public Sink {
public:
    constexpr explicit ConsoleSink(console::Console& console) : m_console(&console) {}

    void write(Level level, lib::StringView text) override;
    void flush() override {}

private:
    void write_in(console::Color fg, lib::StringView text);

    console::Console* m_console;
    bool m_at_line_start = true;  // the last log text this sink wrote ended a line
};

}  // namespace valk::log
