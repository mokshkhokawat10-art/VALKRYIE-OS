#include "core/log_sinks.hpp"

namespace valk::log {

// ---- SerialSink ------------------------------------------------------------------

bool SerialSink::init() {
    m_state = m_uart.init() ? State::kReady : State::kOff;
    return m_state == State::kReady;
}

void SerialSink::write(Level /*level*/, lib::StringView text) {
    for (const char c : text) {
        if (c == '\n') {
            put('\r');
        }
        put(c);
    }
}

void SerialSink::flush() {
    if (m_state == State::kReady && !m_uart.flush()) {
        m_state = State::kFaulted;
    }
}

void SerialSink::put(char c) {
    if (m_state != State::kReady) {
        return;
    }
    if (!m_uart.write_byte(static_cast<uint8_t>(c))) {
        m_state = State::kFaulted;
    }
}

// ---- ConsoleSink -------------------------------------------------------------------

namespace {

using console::Color;

// The foreground of each level; kInfo uses the console's colours.
Color level_color(Level level, Color info) {
    switch (level) {
    case Level::kDebug:
        return Color::kDarkGray;
    case Level::kInfo:
        return info;
    case Level::kWarn:
        return Color::kYellow;
    case Level::kError:
        return Color::kLightRed;
    }
    return info;
}

}  // namespace

void ConsoleSink::write(Level level, lib::StringView text) {
    if (text.empty()) {
        return;
    }
    if (m_at_line_start && m_console->cursor_column() != 0) {
        m_console->put('\n');
    }
    m_at_line_start = text[text.size() - 1] == '\n';

    const Color base = m_console->foreground();
    const Color fg = level_color(level, base);
    if (fg == base) {
        m_console->write(text);
        return;
    }
    // Text in the level's colour, each '\n' in the console's colours.
    size_t start = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            write_in(fg, text.substr(start, i - start));
            m_console->put('\n');
            start = i + 1;
        }
    }
    write_in(fg, text.substr(start, text.size() - start));
}

void ConsoleSink::write_in(Color fg, lib::StringView text) {
    if (text.empty()) {
        return;
    }
    const Color base = m_console->foreground();
    const Color bg = m_console->background();
    m_console->set_color(fg, bg);
    m_console->write(text);
    m_console->set_color(base, bg);
}

}  // namespace valk::log
