// launcher (ROADMAP 9.7.6): a small command prompt in ring 3. It starts other
// programs with arguments, in front or, with "&" at the end, in the background,
// waits for them and says how they ended: what the kernel's shell does, with
// system calls only.
//
//     <program> [argument]... [&]     a name in /bin, or an absolute path
//     wait                            for the programs in the background
//     kill <pid>                      one of them
//     quit                            or Ctrl+D; ends those still running

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr size_t kMaxWords = 17;  // a program, its 15 arguments and "&"

struct Words {
    const char* m_items[kMaxWords] = {};
    size_t m_count = 0;
};

// Cuts `text` at its spaces, in place. False for more than kMaxWords words.
[[nodiscard]] bool split(char* text, Words& words) {
    for (char* at = text; *at != '\0';) {
        if (*at == ' ') {
            *at++ = '\0';
            continue;
        }
        if (words.m_count == kMaxWords) {
            return false;
        }
        words.m_items[words.m_count++] = at;
        while (*at != '\0' && *at != ' ') {
            ++at;
        }
    }
    return true;
}

// `name` as a path in `buffer`, or `name` itself if it is one. nullptr if it is
// too long.
[[nodiscard]] const char* make_path(const char* name, lib::Span<char> buffer) {
    if (name[0] == '/') {
        return name;
    }
    const lib::StringView parts[] = {"/bin/", lib::StringView{name}};
    size_t size = 0;
    for (const lib::StringView part : parts) {
        for (const char c : part) {
            if (size + 1 >= buffer.size()) {
                return nullptr;
            }
            buffer[size++] = c;
        }
    }
    buffer[size] = '\0';
    return buffer.data();
}

// The programs running in the background, to end them with this one; 0 is a free
// place. More than the kernel lets run.
constexpr size_t kMaxBackground = 64;
constinit ulib::ProcessId g_background[kMaxBackground] = {};

void replace_background(ulib::ProcessId from, ulib::ProcessId to) {
    for (ulib::ProcessId& pid : g_background) {
        if (pid == from) {
            pid = to;
            return;
        }
    }
}

[[nodiscard]] const char* how(const ulib::ExitStatus& status) {
    if (status.interrupted()) {
        return "interrupted";
    }
    switch (status.m_reason) {
    case ulib::ExitReason::kExited:
        return "exited";
    case ulib::ExitReason::kTerminated:
        return "terminated";
    case ulib::ExitReason::kFaulted:
        return "crashed";
    }
    return "ended";
}

void show(const ulib::ExitStatus& status) {
    replace_background(status.m_pid, 0);
    ulib::println("launcher: process %u %s, code %d, %u ms of CPU time", status.m_pid,
                  how(status), status.m_code, status.m_cpu_time_ms);
}

// Takes every program of the background that has ended already.
void show_ended() {
    ulib::ExitStatus status;
    for (;;) {
        const ulib::Result<bool> ended = ulib::try_wait(ulib::kAnyChild, status);
        if (!ended.ok() || !ended.value()) {
            return;  // none has ended, or there is none (kNotFound)
        }
        show(status);
    }
}

// Waits for all of them.
void wait_for_all() {
    for (;;) {
        const ulib::Result<ulib::ExitStatus> status = ulib::wait(ulib::kAnyChild);
        if (!status.ok()) {
            return;  // kNotFound: no child is left
        }
        show(status.value());
    }
}

void kill(const Words& words) {
    uint64_t pid = 0;
    if (words.m_count != 2 || !ulib::parse_unsigned(words.m_items[1], pid) || pid > 0xFFFF'FFFE) {
        ulib::println("launcher: usage: kill <pid>");
        return;
    }
    const ulib::Result<ulib::Done> done = ulib::terminate(static_cast<ulib::ProcessId>(pid));
    if (!done.ok()) {
        ulib::println("launcher: kill %u: %s", pid, ulib::error_name(done.error()));
    }
}

void start(const Words& words) {
    size_t count = words.m_count;
    const bool background = lib::StringView{words.m_items[count - 1]} == "&";
    if (background && --count == 0) {
        return;
    }
    char buffer[64];
    const char* const path = make_path(words.m_items[0], buffer);
    if (path == nullptr) {
        ulib::println("launcher: the name is too long");
        return;
    }
    const lib::Span<const char* const> arguments{words.m_items + 1, count - 1};
    if (background) {
        const ulib::Result<ulib::ProcessId> pid = ulib::spawn(path, arguments);
        if (pid.ok()) {
            replace_background(0, pid.value());
            ulib::println("launcher: process %u started in the background", pid.value());
        } else {
            ulib::println("launcher: %s: %s", path, ulib::error_name(pid.error()));
        }
        return;
    }
    const ulib::Result<ulib::ExitStatus> status = ulib::run(path, arguments);
    if (status.ok()) {
        show(status.value());
    } else {
        ulib::println("launcher: %s: %s", path, ulib::error_name(status.error()));
    }
}

}  // namespace

int main() {
    ulib::println("launcher: process %u. <program> [argument]... [&], wait, kill <pid>, quit.",
                  ulib::getpid());
    for (;;) {
        show_ended();
        ulib::print("launcher> ");
        char buffer[256];  // the longest line, and a NUL for the last word
        lib::StringView line;
        const ulib::Result<bool> read =
            ulib::read_line(lib::Span<char>{buffer, sizeof(buffer)}, line);
        if (!read.ok()) {
            ulib::println("launcher: cannot read the keyboard: %s",
                          ulib::error_name(read.error()));
            return 3;
        }
        if (!read.value()) {
            break;
        }
        buffer[line.size()] = '\0';  // where the '\n' was
        Words words;
        if (!split(buffer, words)) {
            ulib::println("launcher: too many words");
            continue;
        }
        if (words.m_count == 0) {
            continue;
        }
        const lib::StringView command{words.m_items[0]};
        if (command == "quit") {
            break;
        }
        if (command == "wait") {
            wait_for_all();
        } else if (command == "kill") {
            kill(words);
        } else {
            start(words);
        }
    }
    // The kernel would let them run on without a parent.
    for (const ulib::ProcessId pid : g_background) {
        if (pid != 0) {
            static_cast<void>(ulib::terminate(pid));
        }
    }
    wait_for_all();
    return 0;
}
