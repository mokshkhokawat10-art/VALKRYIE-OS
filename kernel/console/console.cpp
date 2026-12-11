#include "console/console.hpp"

namespace valk::console {

namespace {

// The formatter's output: one type, so format_to is instantiated once.
class ConsoleOutput {
public:
    constexpr explicit ConsoleOutput(Console& console) : m_console(&console) {}

    void operator()(lib::StringView text) const { m_console->write(text); }

private:
    Console* m_console;
};

}  // namespace

void Console::vprint(lib::StringView format, lib::Span<const lib::FormatArg> args) {
    ConsoleOutput out{*this};
    lib::format_to(out, format, args);
}

}  // namespace valk::console
