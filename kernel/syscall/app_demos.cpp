// The user-space library demonstration's runner (ROADMAP 8.5B,
// syscall/app_demos.hpp). The applications are userspace/apps/*.cpp, built
// against the library in userspace/lib/ and embedded by
// kernel/process/user_apps.asm. It follows the Phase 8.5A runner
// (kernel/syscall/demos.cpp), which stays as it is for the hand-written
// programs that test the raw ABI.

#include "syscall/app_demos.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/log.hpp"
#include "interrupts/vectors.hpp"
#include "lib/string_view.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "process/user_apps.hpp"
#include "process/user_mode.hpp"
#include "syscall/syscall.hpp"
#include "time/timer.hpp"

namespace valk::syscall {

namespace {

// How an application must end: exit() with m_exit_code, or with its own PID.
struct AppDemo {
    lib::StringView m_app;    // its name in the kernel image, and its process's
    lib::StringView m_shows;  // what it demonstrates, for the log
    int32_t m_exit_code;
    bool m_exits_with_pid;
};

// ulib::kAbortExitCode (include/user/runtime.hpp).
constexpr int32_t kAbortExitCode = 127;

constexpr AppDemo kAppDemos[] = {
    {"hello", "console output: write, print, println", 0, false},
    {"getpid", "PID retrieval; main() returns the PID", 0, true},
    {"uptime", "uptime while yielding", 0, false},
    {"yield", "scheduler yielding", 0, false},
    {"procinfo", "process information", 0, false},
    {"exit", "controlled termination: exit(42)", 42, false},
    {"errors", "error handling: Result and Error", 0, false},
    {"abort", "value() of a failed call aborts", kAbortExitCode, false},
};
constexpr size_t kAppDemoCount = sizeof(kAppDemos) / sizeof(kAppDemos[0]);

// The exit code the runner gives an application it terminates for running
// too long.
constexpr int32_t kTimedOutExitCode = -100;

// How often the runner looks whether an application has ended.
constexpr uint64_t kPollMs = 10;

// Logs how `demo` (process `pid`) ended; true if as it is meant to.
bool report(const AppDemo& demo, proc::ProcessId pid, const proc::ExitInfo& info) {
    const int32_t expected = demo.m_exits_with_pid ? static_cast<int32_t>(pid) : demo.m_exit_code;
    const uint64_t run_ms = timer::ticks_to_ms(info.m_exit_tick - info.m_created_tick);
    if (info.m_reason == proc::ExitReason::kExited && info.m_exit_code == expected) {
        log::info("app-demo: \"%s\" (process %u) exited with code %d, as expected; ran %u ms",
                  demo.m_app, pid, info.m_exit_code, run_ms);
        return true;
    }
    log::warn("app-demo: \"%s\" (process %u) %s with code %d; expected: exited with code %d",
              demo.m_app, pid, proc::exit_reason_name(info.m_reason), info.m_exit_code, expected);
    if (info.m_reason == proc::ExitReason::kFaulted) {
        log::warn("app-demo:   %s at RIP 0x%016X, address 0x%016X",
                  intr::exception_name(info.m_fault.m_vector), info.m_fault.m_rip,
                  info.m_fault.m_address);
    }
    return false;
}

// Runs one application to its end; true if it ended as it is meant to.
bool run_one(const AppDemo& demo) {
    user::App app;
    if (!user::find_app(demo.m_app, app)) {
        log::warn("app-demo: \"%s\" is not in the kernel image", demo.m_app);
        return false;
    }
    proc::SpawnOptions options;
    options.m_parent_collects = true;  // the runner collects it, exit status and all
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    {
        // The log writes a message in pieces; with interrupts off the new
        // program cannot run, and print, before this line is complete.
        const arch::InterruptGuard guard;
        if (const proc::Status status = user::spawn_app(app, pid, thread, options);
            status != proc::Status::kOk) {
            log::warn("app-demo: \"%s\" not started: %s", demo.m_app, proc::status_name(status));
            return false;
        }
        log::info("app-demo: \"%s\" (%s): process %u, thread %u, %u bytes at 0x%016X", demo.m_app,
                  demo.m_shows, pid, thread, app.m_image.size(), user::kCodeBase);
    }

    proc::ExitInfo info;
    const uint64_t deadline = timer::uptime_ms() + kAppDemoTimeoutMs;
    for (;;) {
        const proc::Status status = proc::collect(pid, info);
        if (status == proc::Status::kOk) {
            return report(demo, pid, info);
        }
        if (status != proc::Status::kStillRunning) {
            log::warn("app-demo: \"%s\" (process %u) cannot be collected: %s", demo.m_app, pid,
                      proc::status_name(status));
            return false;
        }
        if (timer::uptime_ms() >= deadline) {
            break;
        }
        sched::sleep_ms(kPollMs);
    }
    log::warn("app-demo: \"%s\" (process %u) still runs after %u ms: terminated", demo.m_app, pid,
              kAppDemoTimeoutMs);
    if (const proc::Status status = proc::terminate(pid, kTimedOutExitCode);
        status != proc::Status::kOk) {
        log::warn("app-demo: terminate failed: %s", proc::status_name(status));
        return false;
    }
    if (proc::wait(pid, info) == proc::Status::kOk) {
        static_cast<void>(report(demo, pid, info));
    }
    return false;
}

// The "app-demo" process's thread.
void run_app_demos(void*) {
    log::info("app-demo: %u applications in the kernel image, built against the user-space "
              "library; running %u, one after another, each a process of its own (process %u is "
              "their parent)",
              user::app_count(), kAppDemoCount, proc::current_pid());
    const Stats before = stats();
    size_t as_expected = 0;
    for (const AppDemo& demo : kAppDemos) {
        if (run_one(demo)) {
            ++as_expected;
        }
    }
    const Stats after = stats();
    if (as_expected == kAppDemoCount) {
        log::info("app-demo: all %u applications ended as expected", kAppDemoCount);
    } else {
        log::warn("app-demo: %u of %u applications ended as expected", as_expected,
                  kAppDemoCount);
    }
    const uint64_t calls = after.m_calls - before.m_calls;
    const uint64_t through_syscall = after.m_syscall_entries - before.m_syscall_entries;
    log::info("app-demo: system calls meanwhile: %u, %u through SYSCALL and %u through INT 0x80; "
              "refused: %u unknown numbers, %u bad addresses, %u other errors",
              calls, through_syscall, calls - through_syscall,
              after.m_no_such_call - before.m_no_such_call,
              after.m_bad_address - before.m_bad_address,
              after.m_other_errors - before.m_other_errors);
}

}  // namespace

void start_app_demos() {
    proc::ProcessId pid = 0;
    sched::ThreadId thread = 0;
    if (const proc::Status status = proc::spawn("app-demo", &run_app_demos, nullptr, pid, thread);
        status != proc::Status::kOk) {
        log::warn("app-demo: not started: %s", proc::status_name(status));
        return;
    }
    log::info("app-demo: process %u started (\"userlibdemo\" on the command line)", pid);
}

}  // namespace valk::syscall
