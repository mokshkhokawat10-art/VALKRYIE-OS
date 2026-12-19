// The shell's commands that start and end programs (ROADMAP 7.1, 9.7). Two kinds
// exist: the desktop's applications, which are part of the kernel, and the ring-3
// programs in ELF files. System service API only.

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/sys.hpp"

namespace valk::shell {

namespace {

constexpr lib::StringView kBinDirectory = "/bin";
// A program ended for writing to a pipe nobody reads (syscall::kExitBrokenPipe).
constexpr int32_t kBrokenPipeExitCode = 141;

[[nodiscard]] bool has_slash(lib::StringView text) {
    for (const char c : text) {
        if (c == '/') {
            return true;
        }
    }
    return false;
}

// The file that `name` on a command line means: a path as it is, a plain name in
// /bin. False if it would be too long.
[[nodiscard]] bool make_path(lib::StringView name, char (&buffer)[sys::kMaxPath + 1],
                             lib::StringView& path) {
    if (has_slash(name)) {
        path = name;
        return true;
    }
    if (kBinDirectory.size() + 1 + name.size() > sys::kMaxPath) {
        return false;
    }
    size_t size = 0;
    for (const char c : kBinDirectory) {
        buffer[size++] = c;
    }
    buffer[size++] = '/';
    for (const char c : name) {
        buffer[size++] = c;
    }
    path = lib::StringView{buffer, size};
    return true;
}

// Starts the executable items[0] names with the rest as its arguments, and in the
// foreground waits for it. Errors are the caller's to report.
[[nodiscard]] sys::Status start(lib::Span<const lib::StringView> items, bool background) {
    sys::ProcessId pid = 0;
    if (const sys::Status status = spawn_program(items, !background, pid);
        status != sys::Status::kOk) {
        return status;
    }
    if (background) {
        sys::print("[%u] %s started in the background\n", pid, items[0]);
        return sys::Status::kOk;
    }
    sys::ProcessExit exit;
    if (const sys::Status status = sys::wait_process(pid, exit); status != sys::Status::kOk) {
        return status;
    }
    show_exit(exit, false);
    return sys::Status::kOk;
}

// The programs in /bin, under `run`'s other ones.
void list_bin() {
    sys::Handle handle = 0;
    if (sys::open(kBinDirectory, sys::kOpenRead, handle) != sys::Status::kOk) {
        return;  // there are none: the initrd is missing
    }
    sys::print("In %s (type the name, with arguments):\n ", kBinDirectory);
    sys::DirEntry entry;
    for (size_t i = 0; sys::read_dir(handle, i, entry) == sys::Status::kOk; ++i) {
        sys::print(" %s", lib::StringView{entry.m_name});
    }
    sys::print("\n");
    static_cast<void>(sys::close(handle));
}

}  // namespace

sys::Status spawn_program(lib::Span<const lib::StringView> items, bool foreground,
                          sys::ProcessId& pid) {
    char buffer[sys::kMaxPath + 1] = {};
    lib::StringView path;
    if (!make_path(items[0], buffer, path)) {
        return sys::Status::kNameTooLong;
    }
    return sys::start_executable(path, items.subspan(1, items.size()),
                                 foreground ? sys::kRunForeground : 0, pid);
}

void show_exit(const sys::ProcessExit& exit, bool background) {
    sys::fresh_line();
    const bool success = exit.m_reason == sys::ExitReason::kExited && exit.m_code == 0;
    sys::set_color(success ? sys::Color::kLightGray : sys::Color::kYellow);
    if (background) {
        sys::print_console("[%u] ", exit.m_pid);
    }
    const lib::StringView name{exit.m_name};
    switch (exit.m_reason) {
    case sys::ExitReason::kExited:
        if (exit.m_code == kBrokenPipeExitCode) {
            sys::print_console("%s: ended: its output pipe has no reader, exit code %d\n", name,
                               exit.m_code);
        } else {
            sys::print_console("%s: exited with code %d\n", name, exit.m_code);
        }
        break;
    case sys::ExitReason::kTerminated:
        sys::print_console("%s: %s, exit code %d\n", name,
                           exit.m_code == sys::kInterruptedExitCode ? "interrupted by Ctrl+C"
                           : exit.m_code == kBrokenPipeExitCode
                               ? "ended: its output pipe has no reader"
                               : "terminated",
                           exit.m_code);
        break;
    case sys::ExitReason::kFaulted:
        sys::print_console("%s: crashed with exception %u (%s), exit code %d\n", name,
                           exit.m_vector, lib::StringView{exit.m_fault}, exit.m_code);
        break;
    }
    sys::set_color(sys::Color::kLightGray);
}

void run_programs(const Arguments& /*args*/) {
    const bool desktop = sys::gui::available();
    sys::ProgramInfo info;
    for (size_t i = 0; sys::program_info(i, info) == sys::Status::kOk; ++i) {
        if (i == 0) {
            sys::print("Desktop applications (run <name>):\n");
        }
        sys::print("  %-10s %s%s\n", lib::StringView{info.m_name},
                   lib::StringView{info.m_description},
                   info.m_graphical && !desktop ? " (needs the desktop)" : "");
    }
    list_bin();
}

void run_run(const Arguments& args) {
    const bool background = args.size() > 1 && args[1] == "-b";
    const size_t first = background ? 2 : 1;
    if (args.size() <= first) {
        report("run", "usage: run [-b] <program> [argument]... (see programs)");
        return;
    }
    const lib::StringView name = args[first];
    if (!background && args.size() == 2) {
        sys::ThreadId id = 0;
        const sys::Status status = sys::start_program(name, id);
        if (status == sys::Status::kOk) {
            sys::print("%s started as thread %u\n", name, id);
            return;
        }
        if (status == sys::Status::kUnsupported) {
            report("run", "this program needs the graphical desktop");
            return;
        }
        if (status != sys::Status::kNotFound) {
            report("run", name, status);
            return;
        }
    }
    const lib::Span<const lib::StringView> items{args.m_items, args.size()};
    if (const sys::Status status = start(items.subspan(first, items.size()), background);
        status != sys::Status::kOk) {
        report("run", name, status);
    }
}

void run_kill(const Arguments& args) {
    uint64_t pid = 0;
    if (args.size() != 2 || !parse_unsigned(args[1], pid) || pid >= sys::kAnyProcess) {
        report("kill", "usage: kill <pid> (see ps)");
        return;
    }
    const sys::Status status =
        sys::terminate_process(static_cast<sys::ProcessId>(pid), sys::kKilledExitCode);
    if (status == sys::Status::kPermissionDenied) {
        report("kill", "this process is part of the kernel");
    } else if (status == sys::Status::kNotFound) {
        report("kill", "no such process");
    } else if (status != sys::Status::kOk) {
        report("kill", args[1], status);
    }
}

void run_external(const Arguments& args) {
    const sys::Status status = start({args.m_items, args.size()}, false);
    if (status == sys::Status::kNotFound && !has_slash(args[0])) {
        report(args[0], "command not found; 'help' lists the commands, 'programs' the programs");
    } else if (status != sys::Status::kOk) {
        report(args[0], sys::status_name(status));
    }
}

void report_ended_programs() {
    sys::ProcessExit exit;
    while (sys::poll_process(sys::kAnyProcess, exit) == sys::Status::kOk) {
        show_exit(exit, true);
    }
}

}  // namespace valk::shell
