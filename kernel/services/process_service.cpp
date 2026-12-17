// The thread and program services of include/sys/process.hpp (ROADMAP 5.1, 5.7,
// 9.7). The system calls on processes (kernel/syscall/process_calls.cpp) use them
// too, so a program started by the shell and one started by a program are alike.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "exec/loader.hpp"
#include "fs/path.hpp"
#include "fs_status.hpp"
#include "gui/window_manager.hpp"
#include "interrupts/irq.hpp"
#include "interrupts/vectors.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "services/services.hpp"
#include "sys/fs.hpp"
#include "sys/process.hpp"
#include "time/timer.hpp"

namespace valk::sys {

namespace {

[[nodiscard]] ThreadState to_sys(sched::ThreadState state) {
    switch (state) {
    case sched::ThreadState::kRunning:
        return ThreadState::kRunning;
    case sched::ThreadState::kReady:
        return ThreadState::kReady;
    case sched::ThreadState::kSleeping:
        return ThreadState::kSleeping;
    case sched::ThreadState::kBlocked:
        return ThreadState::kBlocked;
    case sched::ThreadState::kTerminated:
        break;
    }
    return ThreadState::kTerminated;
}

static_assert(kAnyProcess == proc::kAnyChild && kInterruptedExitCode == proc::kInterruptExitCode &&
                  kKilledExitCode == proc::kKillExitCode,
              "the service API's values are the process manager's");

[[nodiscard]] Status from_proc(proc::Status status) {
    switch (status) {
    case proc::Status::kOk:
        return Status::kOk;
    case proc::Status::kTableFull:
        return Status::kTooManyProcesses;
    case proc::Status::kNoMemory:
        return Status::kNoMemory;
    case proc::Status::kNotFound:
        return Status::kNotFound;
    case proc::Status::kNotChild:
    case proc::Status::kNotCollected:
    case proc::Status::kNotPermitted:
        return Status::kPermissionDenied;
    case proc::Status::kStillRunning:
    case proc::Status::kEnding:
        return Status::kBusy;
    case proc::Status::kNotForeground:
        return Status::kNotForeground;
    case proc::Status::kBadUserContext:
        break;
    }
    return Status::kNotExecutable;
}

[[nodiscard]] Status from_exec(exec::Status status, const exec::LoadInfo& info) {
    switch (status) {
    case exec::Status::kOk:
        return Status::kOk;
    case exec::Status::kFileNotFound:
        return detail::status_of(info.m_fs_status);
    case exec::Status::kNotAFile:
        return Status::kIsDirectory;
    case exec::Status::kFileTooLarge:
        return Status::kTooLarge;
    case exec::Status::kReadFailed:
        return Status::kIoError;
    case exec::Status::kBadExecutable:
        return Status::kNotExecutable;
    case exec::Status::kBadArguments:
        return Status::kInvalidArgument;
    case exec::Status::kNoMemory:
        return Status::kNoMemory;
    case exec::Status::kNotStarted:
        return from_proc(info.m_proc_status);
    }
    return Status::kNotExecutable;
}

[[nodiscard]] ProcessExit to_sys(const proc::ExitInfo& info) {
    ProcessExit out;
    out.m_pid = info.m_pid;
    copy_string(lib::StringView{info.m_name}, out.m_name);
    out.m_code = info.m_exit_code;
    out.m_cpu_time_ms = timer::ticks_to_ms(info.m_cpu_ticks);
    if (info.m_reason == proc::ExitReason::kFaulted) {
        out.m_reason = ExitReason::kFaulted;
        out.m_vector = info.m_fault.m_vector;
        copy_string(intr::exception_name(info.m_fault.m_vector), out.m_fault);
    } else if (info.m_reason == proc::ExitReason::kTerminated) {
        out.m_reason = ExitReason::kTerminated;
    }
    return out;
}

}  // namespace

ThreadId current_thread() {
    return sched::current_id();
}

void yield() {
    sched::yield();
}

void sleep_ms(uint64_t ms) {
    sched::sleep_ms(ms);
}

Status thread_info(size_t index, ThreadInfo& out) {
    if (!sched::ready()) {
        return Status::kNotReady;
    }
    sched::ThreadInfo info;
    if (!sched::thread_info(index, info)) {
        return Status::kNotFound;
    }
    out.m_id = info.m_id;
    out.m_state = to_sys(info.m_state);
    copy_string(lib::StringView{info.m_name}, out.m_name);
    out.m_cpu_ticks = info.m_cpu_ticks;
    out.m_stack_bytes = info.m_stack_bytes;
    out.m_process = info.m_process;
    out.m_user = info.m_user;
    return Status::kOk;
}

Status program_info(size_t index, ProgramInfo& out) {
    const lib::Span<const services::Program> programs = services::programs();
    if (index >= programs.size()) {
        return Status::kNotFound;
    }
    const services::Program& program = programs[index];
    copy_string(program.m_name, out.m_name);
    copy_string(program.m_description, out.m_description);
    out.m_graphical = program.m_graphical;
    return Status::kOk;
}

Status start_program(lib::StringView name, ThreadId& out) {
    for (const services::Program& program : services::programs()) {
        if (!(program.m_name == name)) {
            continue;
        }
        if (program.m_graphical && !gfx::wm::ready()) {
            return Status::kUnsupported;
        }
        // A process of its own, a child of the caller's (ROADMAP 8.1).
        proc::ProcessId pid = 0;
        sched::ThreadId id = 0;
        if (program.m_entry == nullptr ||
            proc::spawn(program.m_name, program.m_entry, nullptr, pid, id) != proc::Status::kOk) {
            return Status::kNoMemory;
        }
        out = id;
        return Status::kOk;
    }
    return Status::kNotFound;
}

Status start_executable(lib::StringView path, lib::Span<const lib::StringView> arguments,
                        uint32_t flags, ProcessId& out) {
    char directory[kMaxPath + 1] = {};
    size_t directory_length = 0;
    if (const Status status = current_directory(directory, directory_length);
        status != Status::kOk) {
        return status;
    }
    char resolved[kMaxPath + 1] = {};
    size_t length = 0;
    switch (fs::normalize(lib::StringView{directory, directory_length}, path, resolved, length)) {
    case fs::PathStatus::kOk:
        break;
    case fs::PathStatus::kEmpty:
        return Status::kInvalidArgument;
    case fs::PathStatus::kNameTooLong:
    case fs::PathStatus::kTooLong:
        return Status::kNameTooLong;
    }
    proc::SpawnOptions options;
    options.m_parent_collects = true;
    options.m_foreground = (flags & kRunForeground) != 0;
    options.m_quiet_exit = true;
    exec::LoadInfo info;
    static_assert(sizeof(info) <= 512, "LoadInfo fits a kernel stack");
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    const exec::Status status = exec::spawn_elf(lib::StringView{resolved, length}, arguments, pid,
                                                thread, options, &info);
    if (status != exec::Status::kOk) {
        return from_exec(status, info);
    }
    out = pid;
    return Status::kOk;
}

Status wait_process(ProcessId pid, ProcessExit& out) {
    proc::ExitInfo info;
    const proc::Status status = proc::wait(pid, info);
    if (status == proc::Status::kOk) {
        out = to_sys(info);
    }
    return from_proc(status);
}

Status poll_process(ProcessId pid, ProcessExit& out) {
    proc::ExitInfo info;
    const proc::Status status = proc::collect(pid, info);
    if (status == proc::Status::kOk) {
        out = to_sys(info);
    }
    return from_proc(status);
}

Status terminate_process(ProcessId pid, int32_t exit_code) {
    // Interrupts stay off between the question and the deed: the PID is still the
    // same process's then.
    const arch::InterruptGuard guard;
    proc::ProcessInfo info;
    if (!proc::find(pid, info) || info.m_state == proc::ProcessState::kZombie) {
        return Status::kNotFound;
    }
    if (info.m_user_threads == 0) {
        return Status::kPermissionDenied;
    }
    return from_proc(proc::terminate(pid, exit_code));
}

}  // namespace valk::sys

namespace valk::services {

namespace {

constinit lib::Span<const Program> program_table;

}  // namespace

void register_programs(lib::Span<const Program> programs) {
    program_table = programs;
}

lib::Span<const Program> programs() {
    return program_table;
}

}  // namespace valk::services
