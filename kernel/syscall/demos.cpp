// The system-call demonstrations' runner (ROADMAP 8.5A, syscall/demos.hpp).
// The programs are userspace/ring3/syscall_demos.asm.

#include "syscall/demos.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/log.hpp"
#include "interrupts/vectors.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "process/user_mode.hpp"
#include "syscall/abi.hpp"
#include "syscall/syscall.hpp"
#include "time/timer.hpp"

// userspace/ring3/syscall_demos.asm: the programs, one position-independent
// blob in .rodata, and each program's first instruction inside it.
extern "C" {
extern const uint8_t syscall_demos_start[];
extern const uint8_t syscall_demos_end[];
extern const uint8_t sc_demo_getpid[];
extern const uint8_t sc_demo_write[];
extern const uint8_t sc_demo_uptime[];
extern const uint8_t sc_demo_yield[];
extern const uint8_t sc_demo_procinfo[];
extern const uint8_t sc_demo_exit[];
extern const uint8_t sc_demo_badcall[];
extern const uint8_t sc_demo_badptr[];
}

namespace valk::syscall {

namespace {

// The values syscall_demos.asm encodes as %defines.
static_assert(static_cast<uint64_t>(Number::kExit) == 0 &&
                  static_cast<uint64_t>(Number::kWrite) == 1 &&
                  static_cast<uint64_t>(Number::kGetPid) == 2 &&
                  static_cast<uint64_t>(Number::kYield) == 3 &&
                  static_cast<uint64_t>(Number::kUptime) == 4 &&
                  static_cast<uint64_t>(Number::kGetProcessInfo) == 5 && kCallCount == 10,
              "syscall_demos.asm encodes these call numbers");
static_assert(kErrorNoSuchCall == -1 && kErrorInvalidArgument == -2 && kErrorBadAddress == -3 &&
                  kErrorNotPermitted == -4 && kErrorNotFound == -5 && kChannelConsole == 1,
              "syscall_demos.asm encodes these results and the console channel");
static_assert(sizeof(ProcessRecord) == 64 && offsetof(ProcessRecord, m_parent) == 4 &&
                  offsetof(ProcessRecord, m_user_threads) == 16 &&
                  offsetof(ProcessRecord, m_children) == 20 &&
                  sizeof(ProcessRecord::m_name) == 24 &&
                  static_cast<uint8_t>(ProcessState::kRunning) == 2,
              "syscall_demos.asm reads the ProcessRecord at these offsets");

// How a demonstration must end: exit() with m_exit_code, or with its own PID.
struct Demo {
    lib::StringView m_name;   // its process's name
    const uint8_t* m_entry;   // its first instruction, inside the blob
    lib::StringView m_shows;  // what it demonstrates, for the log
    int32_t m_exit_code;
    bool m_exits_with_pid;
};

constexpr Demo kDemos[] = {
    {"sc-getpid", sc_demo_getpid, "getpid, then exit(PID) through INT 0x80", 0, true},
    {"sc-write", sc_demo_write, "write to the console", 0, false},
    {"sc-uptime", sc_demo_uptime, "uptime", 0, false},
    {"sc-yield", sc_demo_yield, "yield, registers preserved", 0, false},
    {"sc-procinfo", sc_demo_procinfo, "get_process_info and its refusals", 0, false},
    {"sc-exit", sc_demo_exit, "exit with code 42", 42, false},
    {"sc-badcall", sc_demo_badcall, "unknown call numbers", 0, false},
    {"sc-badptr", sc_demo_badptr, "invalid user pointers", 0, false},
};
constexpr size_t kDemoCount = sizeof(kDemos) / sizeof(kDemos[0]);

// The exit code the runner gives a program it terminates for running too long.
constexpr int32_t kTimedOutExitCode = -100;

// How often the runner looks whether a program has ended.
constexpr uint64_t kPollMs = 10;

[[nodiscard]] uintptr_t address_of(const uint8_t* symbol) {
    return reinterpret_cast<uintptr_t>(symbol);
}

[[nodiscard]] lib::Span<const uint8_t> program_bytes() {
    return lib::Span<const uint8_t>{syscall_demos_start,
                                    address_of(syscall_demos_end) -
                                        address_of(syscall_demos_start)};
}

// Logs how `demo` (process `pid`) ended; true if as it is meant to.
bool report(const Demo& demo, proc::ProcessId pid, const proc::ExitInfo& info) {
    const int32_t expected = demo.m_exits_with_pid ? static_cast<int32_t>(pid) : demo.m_exit_code;
    const uint64_t run_ms = timer::ticks_to_ms(info.m_exit_tick - info.m_created_tick);
    if (info.m_reason == proc::ExitReason::kExited && info.m_exit_code == expected) {
        log::info("syscall-demo: \"%s\" (process %u) exited with code %d, as expected; ran %u ms",
                  demo.m_name, pid, info.m_exit_code, run_ms);
        return true;
    }
    log::warn("syscall-demo: \"%s\" (process %u) %s with code %d; expected: exited with code %d",
              demo.m_name, pid, proc::exit_reason_name(info.m_reason), info.m_exit_code,
              expected);
    if (info.m_reason == proc::ExitReason::kFaulted) {
        log::warn("syscall-demo:   %s at RIP 0x%016X, address 0x%016X",
                  intr::exception_name(info.m_fault.m_vector), info.m_fault.m_rip,
                  info.m_fault.m_address);
    }
    return false;
}

// Runs one demonstration to its end; true if it ended as it is meant to.
bool run_one(const Demo& demo) {
    const lib::Span<const uint8_t> code = program_bytes();
    const user::FlatProgram program{demo.m_name, code,
                                    address_of(demo.m_entry) - address_of(syscall_demos_start)};
    proc::SpawnOptions options;
    options.m_parent_collects = true;  // the runner collects it, exit status and all
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    {
        // The log writes a message in pieces; with interrupts off the new
        // program cannot run, and print, before this line is complete.
        const arch::InterruptGuard guard;
        if (const proc::Status status = user::spawn_flat(program, pid, thread, options);
            status != proc::Status::kOk) {
            log::warn("syscall-demo: \"%s\" not started: %s", demo.m_name,
                      proc::status_name(status));
            return false;
        }
        log::info("syscall-demo: \"%s\" (%s): process %u, thread %u, ring 3 at 0x%016X",
                  demo.m_name, demo.m_shows, pid, thread, user::kCodeBase + program.m_entry);
    }

    proc::ExitInfo info;
    const uint64_t deadline = timer::uptime_ms() + kDemoTimeoutMs;
    for (;;) {
        const proc::Status status = proc::collect(pid, info);
        if (status == proc::Status::kOk) {
            return report(demo, pid, info);
        }
        if (status != proc::Status::kStillRunning) {
            log::warn("syscall-demo: \"%s\" (process %u) cannot be collected: %s", demo.m_name,
                      pid, proc::status_name(status));
            return false;
        }
        if (timer::uptime_ms() >= deadline) {
            break;
        }
        sched::sleep_ms(kPollMs);
    }
    log::warn("syscall-demo: \"%s\" (process %u) still runs after %u ms: terminated",
              demo.m_name, pid, kDemoTimeoutMs);
    if (const proc::Status status = proc::terminate(pid, kTimedOutExitCode);
        status != proc::Status::kOk) {
        log::warn("syscall-demo: terminate failed: %s", proc::status_name(status));
        return false;
    }
    if (proc::wait(pid, info) == proc::Status::kOk) {
        static_cast<void>(report(demo, pid, info));
    }
    return false;
}

// The "syscall-demo" process's thread.
void run_demos(void*) {
    log::info("syscall-demo: %u ring-3 programs, one after another, each a process of its own "
              "(process %u is their parent); %u bytes of code each",
              kDemoCount, proc::current_pid(), program_bytes().size());
    size_t as_expected = 0;
    for (const Demo& demo : kDemos) {
        if (run_one(demo)) {
            ++as_expected;
        }
    }
    const Stats calls = stats();
    if (as_expected == kDemoCount) {
        log::info("syscall-demo: all %u programs ended as expected", kDemoCount);
    } else {
        log::warn("syscall-demo: %u of %u programs ended as expected", as_expected, kDemoCount);
    }
    log::info("syscall: %u calls since boot, %u through SYSCALL and %u through INT 0x80; "
              "refused: %u unknown numbers, %u bad addresses, %u other errors",
              calls.m_calls, calls.m_syscall_entries, calls.m_calls - calls.m_syscall_entries,
              calls.m_no_such_call, calls.m_bad_address, calls.m_other_errors);
}

}  // namespace

void start_demos() {
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    if (const proc::Status status = proc::spawn("syscall-demo", &run_demos, nullptr, pid, thread);
        status != proc::Status::kOk) {
        log::warn("syscall-demo: not started: %s", proc::status_name(status));
        return;
    }
    log::info("syscall-demo: process %u started (\"syscalldemo\" on the command line)", pid);
}

}  // namespace valk::syscall
