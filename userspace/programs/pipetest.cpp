// pipetest (ROADMAP 9.8): pipes and inherited streams from ring 3, without the
// shell. It makes a pipe, makes the write end its standard output, starts
// /bin/seq, which inherits that stream, gives its own output back to the console
// and closes its copy of the write end. Then it reads what seq wrote from the
// read end, until the end of the pipe, which comes when seq has ended, and
// checks it. Last, a write into a pipe whose read end is closed: kBrokenPipe.
// Exit code 0 if all of it holds.
//
//     pipetest [count]     (default 5 numbers)

#include "user/ulib.hpp"

using namespace valk;

namespace {

void fail(const char* step, ulib::Error error) {
    ulib::println("pipetest: %s: %s", step, ulib::error_name(error));
    ulib::exit(1);
}

// The value; the program ends on an error. Not [[nodiscard]]: for Done there is none.
template <typename T>
T value_or_fail(const ulib::Result<T>& result, const char* step) {
    if (!result.ok()) {
        fail(step, result.error());
    }
    return result.value();
}

}  // namespace

int main() {
    uint64_t count = 5;
    if (ulib::argc() == 2 && (!ulib::parse_unsigned(ulib::arg(1), count) || count == 0 ||
                              count > 1000)) {
        ulib::println("usage: pipetest [count] (1 to 1000)");
        return 2;
    }
    const ulib::Pipe pipe = value_or_fail(ulib::pipe(), "pipe");
    ulib::println("pipetest: pipe made: read end %u, write end %u", pipe.m_read, pipe.m_write);

    // The child's standard output: the write end, from this process's own.
    value_or_fail(ulib::set_stream(ulib::StandardStream::kOutput, pipe.m_write),
                  "set_stream(output, write end)");
    char number[8] = {};  // count, at most 1000, in decimal
    size_t length = 0;
    for (uint64_t rest = count; rest > 0; rest /= 10) {
        ++length;
    }
    for (uint64_t rest = count, at = length; at > 0; rest /= 10) {
        number[--at] = static_cast<char>('0' + rest % 10);
    }
    const char* const arguments[] = {number};
    const ulib::Result<ulib::ProcessId> child = ulib::spawn("/bin/seq", arguments);
    // The console again, before anything is printed, whatever spawn() said.
    value_or_fail(ulib::set_stream(ulib::StandardStream::kOutput, ulib::kDefaultStream),
                  "set_stream(output, console)");
    const ulib::ProcessId pid = value_or_fail(child, "spawn /bin/seq");
    value_or_fail(ulib::close(pipe.m_write), "close the write end");
    ulib::println("pipetest: started /bin/seq %s as process %u with its output in the pipe",
                  lib::StringView{number}, pid);

    // What seq wrote: "1\n2\n...". Checked as it comes.
    uint64_t expected = 1;
    uint64_t current = 0;
    uint64_t bytes = 0;
    for (;;) {
        char buffer[128];
        const size_t got = value_or_fail(ulib::read(pipe.m_read, buffer, sizeof(buffer)),
                                         "read the pipe");
        if (got == 0) {
            break;  // the end: seq has ended and no writer is left
        }
        bytes += got;
        for (size_t i = 0; i < got; ++i) {
            const char c = buffer[i];
            if (c >= '0' && c <= '9') {
                current = current * 10 + static_cast<uint64_t>(c - '0');
            } else if (c == '\n') {
                if (current != expected) {
                    ulib::println("pipetest: read %u where %u was expected", current, expected);
                    return 1;
                }
                ++expected;
                current = 0;
            }
        }
    }
    const ulib::ExitStatus status = value_or_fail(ulib::wait(pid), "wait for seq");
    if (expected - 1 != count || !status.success()) {
        ulib::println("pipetest: %u numbers of %u, seq exit code %d", expected - 1, count,
                      status.m_code);
        return 1;
    }
    ulib::println("pipetest: read %u numbers (%u bytes) from the pipe until its end; seq exited "
                  "with code %d",
                  count, bytes, status.m_code);
    value_or_fail(ulib::close(pipe.m_read), "close the read end");

    // A pipe nobody reads.
    const ulib::Pipe second = value_or_fail(ulib::pipe(), "second pipe");
    value_or_fail(ulib::close(second.m_read), "close its read end");
    const ulib::Result<size_t> written = ulib::write(second.m_write, lib::StringView{"lost\n"});
    if (written.ok() || written.error() != ulib::Error::kBrokenPipe) {
        ulib::println("pipetest: a write without a reader was not refused as a broken pipe");
        return 1;
    }
    ulib::println("pipetest: a write without a reader is refused: %s",
                  ulib::error_name(written.error()));
    value_or_fail(ulib::close(second.m_write), "close its write end");
    ulib::println("pipetest: all checks passed");
    return 0;
}
