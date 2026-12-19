// The shell's redirection and pipes (ROADMAP 9.8, ARCHITECTURE.md §9):
//
//   command > file      the output to a file, emptied first
//   command >> file     the output added to the end of a file
//   program < file      a program's standard input from a file, line by line
//   a | b | c           each one's output into the next one's input
//
// Up to kMaxStages commands; `<` belongs to the first, `>` or `>>` to the last.
// The first may be a built-in command, which runs in the shell with its output
// redirected; every other one must be a program. Programs get the streams as
// the shell's own at the moment it starts them (sys::redirect(), then
// sys::start_executable(): a child inherits its parent's streams); the shell
// gives its own back to the console at once and closes its copies of the pipe
// ends, so that only the programs hold them and each reader sees the end when
// its writer is gone.
//
// The first command runs in the foreground, if it is a program: it has the
// keyboard, which is its input unless `<` says otherwise (upper | wc). Ctrl+C
// ends every command of the pipeline (sys::set_interrupt_group()). The pipeline
// is over when the last command has ended; any command still running before it
// is then ended too (its output had nowhere left to go), so that the shell
// never waits for a program the user cannot reach.
//
// System service API only.

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/sys.hpp"

namespace valk::shell {

namespace {

constexpr size_t kMaxStages = 4;
constexpr sys::Handle kNone = sys::kConsole;
constexpr int32_t kBrokenPipeExitCode = 141;  // syscall::kExitBrokenPipe

struct Stage {
    size_t m_first = 0;  // index of its first word in the line's Arguments
    size_t m_count = 0;
};

struct Plan {
    Stage m_stages[kMaxStages];
    size_t m_count = 0;
    lib::StringView m_input;   // empty: the keyboard
    lib::StringView m_output;  // empty: the console
    bool m_append = false;
};

// The line as a plan; false, with the reason reported, if it is not one.
[[nodiscard]] bool make_plan(const Arguments& args, Plan& plan) {
    plan = Plan{};
    Stage current{0, 0};
    for (size_t i = 0; i < args.size(); ++i) {
        switch (args.kind(i)) {
        case Token::kWord:
            if (current.m_count == 0) {
                current.m_first = i;
            }
            ++current.m_count;
            break;
        case Token::kPipe:
            if (current.m_count == 0) {
                report("shell", "a command is missing before '|'");
                return false;
            }
            if (!plan.m_output.empty()) {
                report("shell", "'>' belongs to the last command of a pipeline");
                return false;
            }
            if (plan.m_count + 1 == kMaxStages) {
                report("shell", "too many commands in a pipeline (at most 4)");
                return false;
            }
            plan.m_stages[plan.m_count++] = current;
            current = Stage{0, 0};
            break;
        case Token::kInput:
        case Token::kOutput:
        case Token::kAppend: {
            const Token kind = args.kind(i);
            if (i + 1 >= args.size() || args.kind(i + 1) != Token::kWord) {
                report("shell", "a file name is missing after a redirection");
                return false;
            }
            const lib::StringView file = args[++i];
            if (kind == Token::kInput) {
                if (!plan.m_input.empty() || plan.m_count != 0) {
                    report("shell", "'<' belongs to the first command, once");
                    return false;
                }
                plan.m_input = file;
            } else {
                if (!plan.m_output.empty()) {
                    report("shell", "only one '>' or '>>' per line");
                    return false;
                }
                plan.m_output = file;
                plan.m_append = kind == Token::kAppend;
            }
            break;
        }
        }
    }
    if (current.m_count == 0) {
        report("shell",
               plan.m_count == 0 ? "a command is missing" : "a command is missing after '|'");
        return false;
    }
    plan.m_stages[plan.m_count++] = current;
    return true;
}

// The words of `stage`, as a command's own Arguments.
[[nodiscard]] Arguments words_of(const Arguments& args, const Stage& stage) {
    Arguments out;
    for (size_t i = 0; i < stage.m_count; ++i) {
        out.m_items[i] = args[stage.m_first + i];
        out.m_kinds[i] = Token::kWord;
    }
    out.m_count = stage.m_count;
    return out;
}

void close_handle(sys::Handle& handle) {
    if (handle != kNone) {
        static_cast<void>(sys::close(handle));
        handle = kNone;
    }
}

// The shell's own streams back to the keyboard and the console.
void restore_streams() {
    static_cast<void>(sys::redirect(sys::Stream::kInput, kNone));
    static_cast<void>(sys::redirect(sys::Stream::kOutput, kNone));
}

// The shell's streams `input` and `output` (kNone: keyboard, console). False with
// the reason reported if one cannot be.
[[nodiscard]] bool set_streams(sys::Handle input, sys::Handle output, lib::StringView name) {
    if (const sys::Status status = sys::redirect(sys::Stream::kInput, input);
        status != sys::Status::kOk) {
        restore_streams();
        report(name, "input", status);
        return false;
    }
    if (const sys::Status status = sys::redirect(sys::Stream::kOutput, output);
        status != sys::Status::kOk) {
        restore_streams();
        report(name, "output", status);
        return false;
    }
    return true;
}

// The files the plan names, opened: false, with the reason reported, if one cannot be.
[[nodiscard]] bool open_files(const Plan& plan, sys::Handle& input, sys::Handle& output) {
    input = kNone;
    output = kNone;
    if (!plan.m_input.empty()) {
        if (const sys::Status status = sys::open(plan.m_input, sys::kOpenRead, input);
            status != sys::Status::kOk) {
            report("shell", plan.m_input, status);
            input = kNone;
            return false;
        }
    }
    if (!plan.m_output.empty()) {
        const uint32_t flags = sys::kOpenWrite | sys::kOpenCreate |
                               (plan.m_append ? sys::kOpenAppend : sys::kOpenTruncate);
        if (const sys::Status status = sys::open(plan.m_output, flags, output);
            status != sys::Status::kOk) {
            report("shell", plan.m_output, status);
            close_handle(input);
            output = kNone;
            return false;
        }
    }
    return true;
}

// Ends the programs of a pipeline that failed to start completely, and collects them.
void end_started(const sys::ProcessId (&pids)[kMaxStages], const bool (&started)[kMaxStages]) {
    for (size_t i = 0; i < kMaxStages; ++i) {
        if (!started[i]) {
            continue;
        }
        static_cast<void>(sys::terminate_process(pids[i], kBrokenPipeExitCode));
        sys::ProcessExit exit;
        static_cast<void>(sys::wait_process(pids[i], exit));
    }
}

// One command with its streams redirected (no `|`).
void run_single(const Arguments& args, const Plan& plan) {
    const Arguments words = words_of(args, plan.m_stages[0]);
    sys::Handle input = kNone;
    sys::Handle output = kNone;
    if (!open_files(plan, input, output)) {
        return;
    }
    if (const Command* const command = find_command(words[0]); command != nullptr) {
        if (input != kNone) {
            close_handle(input);
            close_handle(output);
            report(words[0], "a built-in command reads no input: '<' is for programs");
            return;
        }
        if (set_streams(kNone, output, words[0])) {
            close_handle(output);  // the stream keeps the file
            command->m_run(words);
            restore_streams();
        }
        close_handle(output);
        return;
    }
    sys::ProcessId pid = 0;
    sys::Status status = sys::Status::kOk;
    if (set_streams(input, output, words[0])) {
        status = spawn_program({words.m_items, words.size()}, true, pid);
        restore_streams();
    } else {
        status = sys::Status::kBadHandle;
    }
    close_handle(input);
    close_handle(output);
    if (status != sys::Status::kOk) {
        if (status != sys::Status::kBadHandle) {
            report(words[0], sys::status_name(status));
        }
        return;
    }
    sys::ProcessExit exit;
    if (sys::wait_process(pid, exit) == sys::Status::kOk) {
        show_exit(exit, false);
    }
}

}  // namespace

void run_pipeline(const Arguments& args) {
    Plan plan;
    if (!make_plan(args, plan)) {
        return;
    }
    if (plan.m_count == 1) {
        run_single(args, plan);
        return;
    }
    const size_t count = plan.m_count;
    for (size_t i = 1; i < count; ++i) {
        const Arguments words = words_of(args, plan.m_stages[i]);
        if (find_command(words[0]) != nullptr) {
            report(words[0], "only the first command of a pipeline may be built in; "
                             "this one must be a program");
            return;
        }
    }
    sys::Handle input = kNone;
    sys::Handle output = kNone;
    if (!open_files(plan, input, output)) {
        return;
    }
    // Pipe i joins command i to command i + 1.
    sys::Handle read_end[kMaxStages] = {kNone, kNone, kNone, kNone};
    sys::Handle write_end[kMaxStages] = {kNone, kNone, kNone, kNone};
    const auto close_all = [&]() {
        for (size_t i = 0; i < kMaxStages; ++i) {
            close_handle(read_end[i]);
            close_handle(write_end[i]);
        }
        close_handle(input);
        close_handle(output);
    };
    for (size_t i = 0; i + 1 < count; ++i) {
        if (const sys::Status status = sys::make_pipe(read_end[i], write_end[i]);
            status != sys::Status::kOk) {
            read_end[i] = kNone;
            write_end[i] = kNone;
            close_all();
            report("shell", "pipe", status);
            return;
        }
    }

    sys::ProcessId pids[kMaxStages] = {};
    bool started[kMaxStages] = {};
    // The keyboard is the first command's, the one whose input it would be; the
    // last one's if the first is built in. Ctrl+C ends them all (the group below).
    const bool first_is_program = find_command(words_of(args, plan.m_stages[0])[0]) == nullptr;
    const size_t foreground = first_is_program ? 0 : count - 1;
    // From the last command to the first: each reader exists before its writer
    // writes, and a built-in first command runs once all the others do.
    for (size_t step = 0; step < count; ++step) {
        const size_t i = count - 1 - step;
        const Arguments words = words_of(args, plan.m_stages[i]);
        const sys::Handle in = i == 0 ? input : read_end[i - 1];
        const sys::Handle out = i == count - 1 ? output : write_end[i];
        const Command* const command = i == 0 ? find_command(words[0]) : nullptr;
        if (command != nullptr) {
            if (input != kNone) {
                report(words[0], "a built-in command reads no input: '<' is for programs");
            } else if (set_streams(kNone, out, words[0])) {
                close_all();  // the stream keeps the pipe: the shell's only copy
                sys::set_interrupt_group({pids + 1, count - 1});
                command->m_run(words);
                restore_streams();
            }
            break;
        }
        sys::Status status = sys::Status::kBadHandle;
        if (set_streams(in, out, words[0])) {
            status = spawn_program({words.m_items, words.size()}, i == foreground, pids[i]);
            restore_streams();
            if (status != sys::Status::kOk) {
                report(words[0], sys::status_name(status));
            }
        }
        if (status != sys::Status::kOk) {
            close_all();
            end_started(pids, started);
            return;
        }
        started[i] = true;
        // The ends only this command needed.
        if (i > 0) {
            close_handle(read_end[i - 1]);
        }
        if (i < count - 1) {
            close_handle(write_end[i]);
        }
    }
    close_all();
    if (first_is_program) {
        sys::set_interrupt_group({pids, count});
    }

    // The last command first: the pipeline's result.
    sys::ProcessExit last{};
    bool interrupted = false;
    if (started[count - 1] && sys::wait_process(pids[count - 1], last) == sys::Status::kOk) {
        interrupted = last.m_reason == sys::ExitReason::kTerminated &&
                      last.m_code == sys::kInterruptedExitCode;
    }
    // Before any is collected: no PID in the group may be given to another process.
    sys::clear_interrupt_group();
    for (size_t i = 0; i + 1 < count; ++i) {
        if (!started[i]) {
            continue;
        }
        sys::ProcessExit exit{};
        bool ended = sys::poll_process(pids[i], exit) == sys::Status::kOk;
        if (!ended) {
            // Still running with its output going nowhere: ended with the pipeline.
            static_cast<void>(sys::terminate_process(
                pids[i], interrupted ? sys::kInterruptedExitCode : kBrokenPipeExitCode));
            ended = sys::wait_process(pids[i], exit) == sys::Status::kOk;
        }
        const bool success = exit.m_reason == sys::ExitReason::kExited && exit.m_code == 0;
        if (ended && !success) {
            show_exit(exit, false);
        }
    }
    if (started[count - 1]) {
        show_exit(last, false);
    }
}

}  // namespace valk::shell
