#include "core/log.hpp"

#include "arch/x86/cpu.hpp"

namespace valk::log {

namespace {

// Registered sinks in registration order; nullptr marks a free slot.
constinit Sink* sinks[kMaxSinks] = {};
constinit Level threshold = kDefaultMinLevel;
constinit bool at_line_start = true;
constinit OutputHook output_hook = nullptr;

// Every piece of output goes through here, with interrupts off: the sinks
// (the console above all) are not safe against a thread switch or an
// interrupt handler's log line in the middle of a write (ROADMAP 7.2).
void emit(Level level, lib::StringView text) {
    if (text.empty()) {
        return;
    }
    const arch::InterruptGuard guard;
    if (output_hook != nullptr) {
        output_hook(true, text);
    }
    for (Sink* const sink : sinks) {
        if (sink != nullptr) {
            sink->write(level, text);
        }
    }
    at_line_start = text[text.size() - 1] == '\n';
    if (output_hook != nullptr) {
        output_hook(false, text);
    }
}

// The formatter's output for text at one level.
class LevelOutput {
public:
    constexpr explicit LevelOutput(Level level) : m_level(level) {}

    void operator()(lib::StringView text) const { emit(m_level, text); }

private:
    Level m_level;
};

}  // namespace

bool add_sink(Sink& sink) {
    Sink** free_slot = nullptr;
    for (Sink*& slot : sinks) {
        if (slot == &sink) {
            return true;
        }
        if (slot == nullptr && free_slot == nullptr) {
            free_slot = &slot;
        }
    }
    if (free_slot == nullptr) {
        return false;
    }
    *free_slot = &sink;
    return true;
}

void remove_sink(Sink& sink) {
    for (Sink*& slot : sinks) {
        if (slot == &sink) {
            slot = nullptr;
        }
    }
}

void set_output_hook(OutputHook hook) {
    const arch::InterruptGuard guard;
    output_hook = hook;
}

void set_min_level(Level level) {
    threshold = level;
}

Level min_level() {
    return threshold;
}

bool enabled(Level level) {
    return static_cast<uint8_t>(level) >= static_cast<uint8_t>(threshold);
}

namespace detail {

void vmessage(Level level, lib::StringView format, lib::Span<const lib::FormatArg> args) {
    ensure_line_start();
    emit(level, level_tag(level));
    LevelOutput out{level};
    lib::format_to(out, format, args);
    ensure_line_start();
}

void vprint(lib::StringView format, lib::Span<const lib::FormatArg> args) {
    LevelOutput out{Level::kInfo};
    lib::format_to(out, format, args);
}

}  // namespace detail

void write(lib::StringView text) {
    emit(Level::kInfo, text);
}

void write(Level level, lib::StringView text) {
    emit(level, text);
}

void ensure_line_start() {
    if (!at_line_start) {
        emit(Level::kInfo, "\n");
    }
}

void flush() {
    for (Sink* const sink : sinks) {
        if (sink != nullptr) {
            sink->flush();
        }
    }
}

}  // namespace valk::log
