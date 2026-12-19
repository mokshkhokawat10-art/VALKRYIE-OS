#pragma once

// Thread and program services (ROADMAP 5.1, 5.7, 9.7). Every service runs as a
// kernel thread of the round-robin scheduler. Since ROADMAP 8.1 each thread
// belongs to a process, and start_program() creates one. start_executable() runs
// an ELF file in ring 3, in a process with an address space of its own.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/types.hpp"

namespace valk::sys {

using ThreadId = uint32_t;
using ProcessId = uint32_t;

enum class ThreadState : uint8_t {
    kRunning,
    kReady,       // waiting for the CPU
    kSleeping,    // waiting for a time
    kBlocked,     // waiting for an event, such as a key
    kTerminated,  // finished, not yet cleaned up
};

[[nodiscard]] constexpr lib::StringView thread_state_name(ThreadState state) {
    switch (state) {
    case ThreadState::kRunning:
        return "running";
    case ThreadState::kReady:
        return "ready";
    case ThreadState::kSleeping:
        return "sleeping";
    case ThreadState::kBlocked:
        return "blocked";
    case ThreadState::kTerminated:
        return "done";
    }
    return "?";
}

struct ThreadInfo {
    ThreadId m_id = 0;
    ThreadState m_state = ThreadState::kReady;
    char m_name[24] = {};
    uint64_t m_cpu_ticks = 0;    // timer ticks it was running for
    uint64_t m_stack_bytes = 0;  // its kernel stack
    ProcessId m_process = 0;     // the process it belongs to; 0 is the kernel
    bool m_user = false;         // it runs a ring-3 program
};

[[nodiscard]] ThreadId current_thread();

// Lets the other ready threads run first.
void yield();

// Waits at least `ms` milliseconds; other threads run meanwhile.
void sleep_ms(uint64_t ms);

// Thread number `index` (0 first) of all the threads, in creation order.
// kNotFound past the last.
[[nodiscard]] Status thread_info(size_t index, ThreadInfo& out);

// Programs that start_program() can run (ROADMAP 7.1): for now the graphical
// applications in userspace/, each a new process with one kernel thread (8.1).
struct ProgramInfo {
    char m_name[24] = {};
    char m_description[48] = {};
    bool m_graphical = false;  // needs the desktop
};

// Program number `index` (0 first). kNotFound past the last.
[[nodiscard]] Status program_info(size_t index, ProgramInfo& out);

// Starts program `name`; the new thread's id in `out`. kNotFound for no such
// program, kUnsupported for a graphical one without the desktop, kNoMemory
// when no process or thread can be created.
[[nodiscard]] Status start_program(lib::StringView name, ThreadId& out);

// ---- Executables (ROADMAP 9.7) ---------------------------------------------------------
//
// The calling process becomes the parent of what it starts: it, and only it, can
// wait for the end and learn the exit status, which is kept until it does. The
// children of a process that ends run on without a parent.

// start_executable(): the program takes the keyboard until it ends, and Ctrl+C
// ends it. kNotForeground unless the caller has the keyboard itself.
inline constexpr uint32_t kRunForeground = 1u << 0;

// Starts the ELF executable at `path` with `arguments` (after its path, which is
// its argument 0); its PID in `out`. Besides the file's own errors:
// kNotExecutable; kInvalidArgument for too many or too long arguments
// (exec::kMaxArguments, kMaxArgumentBytes); kTooManyProcesses; kNoMemory.
[[nodiscard]] Status start_executable(lib::StringView path,
                                      lib::Span<const lib::StringView> arguments, uint32_t flags,
                                      ProcessId& out);

enum class ExitReason : uint8_t {
    kExited,      // it called exit(), or main() returned
    kTerminated,  // ended from outside: Ctrl+C, terminate
    kFaulted,     // it raised a processor exception
};

struct ProcessExit {
    ProcessId m_pid = 0;
    char m_name[24] = {};
    ExitReason m_reason = ExitReason::kExited;
    int32_t m_code = 0;
    uint8_t m_vector = 0;    // kFaulted: the exception
    char m_fault[32] = {};   // and its name
    uint64_t m_cpu_time_ms = 0;
};

// The exit codes of a program ended with Ctrl+C, and terminate_process()'s usual one.
inline constexpr int32_t kInterruptedExitCode = 130;
inline constexpr int32_t kKilledExitCode = 143;

// For the two calls below: whichever child of the caller has ended.
inline constexpr ProcessId kAnyProcess = 0xFFFF'FFFF;

// Waits until `pid`, started by the calling process with start_executable(), has
// ended. kNotFound for no such process, or none at all with kAnyProcess;
// kPermissionDenied for another's. Each end is reported once.
[[nodiscard]] Status wait_process(ProcessId pid, ProcessExit& out);

// The same without waiting: kBusy while it runs.
[[nodiscard]] Status poll_process(ProcessId pid, ProcessExit& out);

// Ends ring-3 program `pid`, whoever started it, with `exit_code`.
// kPermissionDenied for a process that runs kernel code: the kernel, the shell,
// the desktop's applications.
[[nodiscard]] Status terminate_process(ProcessId pid, int32_t exit_code);

// A pipeline's programs (ROADMAP 9.8), which Ctrl+C ends together: each one and
// what it started, like the program in the foreground, with
// kInterruptedExitCode, also if none of them has the keyboard. The shell sets
// the group once it has started them and clears it before it collects them,
// so that it never names a PID that may be given again. A Ctrl+C clears it too.
// At most kMaxInterruptGroup; ring-3 programs only.
inline constexpr size_t kMaxInterruptGroup = 4;
void set_interrupt_group(lib::Span<const ProcessId> pids);
void clear_interrupt_group();

}  // namespace valk::sys
