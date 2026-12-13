// Console output (ROADMAP 8.5B, user/console.hpp).

#include "user/console.hpp"

#include <stddef.h>
#include <stdint.h>

#include "lib/format.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/result.hpp"
#include "user/unistd.hpp"

namespace valk::ulib {

Result<size_t> write(lib::StringView text) {
    size_t done = 0;
    while (done < text.size()) {
        size_t chunk = text.size() - done;
        if (chunk > syscall::kMaxWriteLength) {
            chunk = syscall::kMaxWriteLength;
        }
        const Result<size_t> written = write(syscall::kChannelConsole, text.data() + done, chunk);
        if (!written.ok()) {
            return written.error();
        }
        if (written.value() == 0) {
            return Error::kBadResult;  // no progress: the kernel broke its promise
        }
        done += written.value();
    }
    return done;
}

ConsoleBuffer::~ConsoleBuffer() {
    write_out();
}

void ConsoleBuffer::append(lib::StringView text) {
    for (const char c : text) {
        if (m_size == kCapacity) {
            write_out();
        }
        m_data[m_size++] = c;
    }
}

void ConsoleBuffer::vappend_format(lib::StringView format, lib::Span<const lib::FormatArg> args) {
    lib::format_to(*this, format, args);
}

Result<size_t> ConsoleBuffer::flush() {
    write_out();
    const Result<size_t> result = m_failed ? Result<size_t>{m_error} : Result<size_t>{m_written};
    m_written = 0;
    m_error = Error{};
    m_failed = false;
    return result;
}

void ConsoleBuffer::write_out() {
    if (m_size == 0) {
        return;
    }
    const Result<size_t> written = write(lib::StringView{m_data, m_size});
    if (written.ok()) {
        m_written += written.value();
    } else if (!m_failed) {
        m_error = written.error();
        m_failed = true;
    }
    m_size = 0;
}

void vprint(lib::StringView format, lib::Span<const lib::FormatArg> args, bool newline) {
    ConsoleBuffer line;
    line.vappend_format(format, args);
    if (newline) {
        line.append("\n");
    }
    static_cast<void>(line.flush());
}

}  // namespace valk::ulib
