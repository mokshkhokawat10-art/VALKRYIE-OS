#pragma once

// Kernel log (ARCHITECTURE.md §7): formatted messages with a level, fanned out
// to registered sinks. Polled and unbuffered, with no allocation: it works from
// kmain's first line, with interrupts off and inside panic(). Without sinks the
// text is dropped and the boot goes on.
//
//   log::info("pmm: %u frames free", count);      one line, at a level
//   log::print("%-8s%08X", name, value);          raw text, no line end
//
// A message is one line: its level tag (none for kInfo), the formatted text and
// a line end. It starts on a fresh line and ends with '\n' unless its text
// already did. Messages below the minimum level are dropped before their
// arguments are formatted. Format strings are checked against their arguments
// at compile time (lib/format.hpp lists the conversions).
//
// Not yet safe against interrupts: once IRQ handlers log (ROADMAP 2.7), each
// message needs an InterruptGuard so that lines do not interleave.

#include <stddef.h>
#include <stdint.h>

#include "lib/format.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::log {

enum class Level : uint8_t {
    kDebug,
    kInfo,
    kWarn,
    kError,
};

inline constexpr Level kDefaultMinLevel = Level::kInfo;

// Written before a message's text, on every sink (ARCHITECTURE.md §7).
[[nodiscard]] constexpr lib::StringView level_tag(Level level) {
    switch (level) {
    case Level::kDebug:
        return "DEBUG: ";
    case Level::kInfo:
        return "";
    case Level::kWarn:
        return "WARN: ";
    case Level::kError:
        return "ERROR: ";
    }
    return "";
}

// An output device of the log. A message reaches it as several write() calls
// (tag, literal runs, arguments, line end), each with the message's level;
// raw text comes as kInfo. A sink may style text by level (VGA colours) but
// must not change it, so that every sink shows the same lines. It must not log.
class Sink {
public:
    virtual void write(Level level, lib::StringView text) = 0;

    // Returns once all text written so far has left the device.
    virtual void flush() = 0;

    Sink(const Sink&) = delete;
    Sink& operator=(const Sink&) = delete;

protected:
    constexpr Sink() = default;
    // Not virtual: sinks are never deleted through a Sink pointer (there is no heap).
    ~Sink() = default;
};

inline constexpr size_t kMaxSinks = 4;

// Registers `sink`; it gets all output from now on, after the sinks registered
// before it. True if it is registered, also if it already was; false if all
// kMaxSinks slots are taken. The log keeps a pointer: the sink must stay alive.
[[nodiscard]] bool add_sink(Sink& sink);

// Unregisters `sink`, if registered.
void remove_sink(Sink& sink);

// A function called around every piece of output, with interrupts off: with
// `before` true just before the sinks get `text`, then with false just after.
// The console services use it to take a line being edited off the screen while
// other output is written, and to put it back below (ROADMAP 9.8). It must not
// write to the log.
using OutputHook = void (*)(bool before, lib::StringView text);
void set_output_hook(OutputHook hook);

// Messages below `level` are dropped. Raw output is never dropped.
void set_min_level(Level level);
[[nodiscard]] Level min_level();
[[nodiscard]] bool enabled(Level level);

namespace detail {

// The non-template back ends of message() and print(). vmessage does not
// check the level: message() has.
void vmessage(Level level, lib::StringView format, lib::Span<const lib::FormatArg> args);
void vprint(lib::StringView format, lib::Span<const lib::FormatArg> args);

}  // namespace detail

template <typename... Args>
void message(Level level, lib::FormatString<Args...> format, const Args&... args) {
    if (!enabled(level)) {
        return;
    }
    if constexpr (sizeof...(Args) == 0) {
        detail::vmessage(level, format.view(), {});
    } else {
        const lib::FormatArg packed[] = {lib::make_format_arg(args)...};
        detail::vmessage(level, format.view(), packed);
    }
}

template <typename... Args>
void debug(lib::FormatString<Args...> format, const Args&... args) {
    message(Level::kDebug, format, args...);
}

template <typename... Args>
void info(lib::FormatString<Args...> format, const Args&... args) {
    message(Level::kInfo, format, args...);
}

template <typename... Args>
void warn(lib::FormatString<Args...> format, const Args&... args) {
    message(Level::kWarn, format, args...);
}

template <typename... Args>
void error(lib::FormatString<Args...> format, const Args&... args) {
    message(Level::kError, format, args...);
}

// Raw formatted text: no tag, no line end, never dropped. For lines built in
// parts, the banner and panic().
template <typename... Args>
void print(lib::FormatString<Args...> format, const Args&... args) {
    if constexpr (sizeof...(Args) == 0) {
        detail::vprint(format.view(), {});
    } else {
        const lib::FormatArg packed[] = {lib::make_format_arg(args)...};
        detail::vprint(format.view(), packed);
    }
}

// Raw text, written as it is: '%' has no meaning here.
void write(lib::StringView text);

// Raw text at `level`: never dropped and without a tag, but the sinks style it
// as that level (ConsoleSink's colours). panic() writes its headline at kError.
void write(Level level, lib::StringView text);

// Ends the current line unless the last character written was '\n' (or
// nothing has been written).
void ensure_line_start();

// Flushes every sink.
void flush();

}  // namespace valk::log
