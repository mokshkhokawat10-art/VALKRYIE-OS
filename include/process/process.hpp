#pragma once

// Processes (ROADMAP 8.1, ARCHITECTURE.md §6): the types every module may use.
//
// A process is the unit of identity and resources: a PID, a parent, a name, a
// state, a priority, an address space (a private PML4 since ROADMAP 8.2,
// memory/address_space.hpp) and the memory charged to it. Its
// threads (process/scheduler.hpp) are what runs: each thread keeps its own CPU
// context and kernel stack, and belongs to exactly one process. The process
// manager (process/process_manager.hpp) keeps the process table; the control
// block itself is private to kernel/process/.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "memory/address.hpp"

namespace valk::proc {

using ProcessId = uint32_t;

// Process 0, the kernel itself: thread 0 (kmain, then the idle thread) and the
// kernel's own service threads, such as the reaper and the desktop, belong to
// it. It is its own parent and never ends.
inline constexpr ProcessId kKernelPid = 0;

// The process that orphans pass to when their parent ends, and that never
// collects them (ROADMAP 8.3).
inline constexpr ProcessId kOrphanParent = kKernelPid;

// For wait() and collect(): any child of the caller. Never a process's PID.
inline constexpr ProcessId kAnyChild = 0xFFFF'FFFF;

inline constexpr size_t kMaxProcessName = 23;

// Slots in the process table, process 0 included.
inline constexpr size_t kMaxProcesses = 64;

// Slots that ring-3 processes leave free for the kernel's own (ROADMAP 9.7.3), so
// that programs starting programs cannot lock out the shell. This keeps kernel
// stacks free as well (mm::kStackSlotCount, also 64): a ring-3 process has one
// thread, and process 0 has only two or three beside the boot thread.
inline constexpr size_t kReservedProcesses = 8;

// A process's state follows from its threads' states (ARCHITECTURE.md §6).
enum class ProcessState : uint8_t {
    kCreated,     // in the table, no thread made ready yet
    kReady,       // a thread could run, none does
    kRunning,     // one of its threads is on the CPU
    kBlocked,     // every thread waits, for an event or for a time
    kTerminated,  // its last thread has ended; not every thread is freed yet
    kZombie,      // only the control block and the exit status are left
};

[[nodiscard]] constexpr lib::StringView state_name(ProcessState state) {
    switch (state) {
    case ProcessState::kCreated:
        return "created";
    case ProcessState::kReady:
        return "ready";
    case ProcessState::kRunning:
        return "running";
    case ProcessState::kBlocked:
        return "blocked";
    case ProcessState::kTerminated:
        return "terminated";
    case ProcessState::kZombie:
        return "zombie";
    }
    return "?";
}

// The state changes the process manager makes. Any other is a broken
// invariant: the manager panics. A zombie leaves the table, it has no next state.
[[nodiscard]] constexpr bool is_valid_transition(ProcessState from, ProcessState to) {
    switch (from) {
    case ProcessState::kCreated:
        // Its first thread is ready, or that thread could not be created.
        return to == ProcessState::kReady || to == ProcessState::kTerminated;
    case ProcessState::kReady:
        // A ready thread starts running, or another process terminates it
        // (ROADMAP 8.3: its waiting threads end first, so it never passes
        // through kBlocked on the way).
        return to == ProcessState::kRunning || to == ProcessState::kTerminated;
    case ProcessState::kRunning:
        // Its running thread was preempted or yielded, waits, or ended.
        return to == ProcessState::kReady || to == ProcessState::kBlocked ||
               to == ProcessState::kTerminated;
    case ProcessState::kBlocked:
        // A thread is woken, or another process terminates it.
        return to == ProcessState::kReady || to == ProcessState::kTerminated;
    case ProcessState::kTerminated:
        return to == ProcessState::kZombie;
    case ProcessState::kZombie:
        break;
    }
    return false;
}

// Why a process ended (ROADMAP 8.3).
enum class ExitReason : uint8_t {
    kNone,            // it has not ended
    kReturned,        // its last thread returned: exit code 0
    kExited,          // one of its threads called proc::exit()
    kTerminated,      // another process called proc::terminate()
    kCreationFailed,  // spawn() could not start its first thread
    kFaulted,         // a ring-3 thread of it raised an exception (ROADMAP 8.4): FaultInfo
};

// The exception that ended a process with ExitReason::kFaulted (ROADMAP 8.4).
struct FaultInfo {
    uint32_t m_thread = 0;      // sched::ThreadId of the thread that raised it
    uint8_t m_vector = 0;       // the exception's vector, 0-31
    uint64_t m_error_code = 0;  // the CPU's, or 0
    uint64_t m_rip = 0;         // the user RIP the CPU saved
    uint64_t m_rsp = 0;         // the user RSP
    uint64_t m_address = 0;     // #PF: the address accessed (CR2); else 0
};

// The exit codes of a program ended from the keyboard with Ctrl+C and by the
// shell's kill (ROADMAP 9.7): 128 plus the number Unix gives SIGINT and SIGTERM,
// as with fault_exit_code(). There are no signals behind them.
inline constexpr int32_t kInterruptExitCode = 130;
inline constexpr int32_t kKillExitCode = 143;

// The exit code of a process ended by exception `vector`: 128 plus the vector,
// as Unix shells report a signal, so that it differs from a program's own small
// codes.
[[nodiscard]] constexpr int32_t fault_exit_code(uint8_t vector) {
    return 128 + vector;
}

[[nodiscard]] constexpr lib::StringView exit_reason_name(ExitReason reason) {
    switch (reason) {
    case ExitReason::kNone:
        return "-";
    case ExitReason::kReturned:
        return "returned";
    case ExitReason::kExited:
        return "exited";
    case ExitReason::kTerminated:
        return "terminated";
    case ExitReason::kCreationFailed:
        return "creation failed";
    case ExitReason::kFaulted:
        return "faulted";
    }
    return "?";
}

// Scheduling priority, recorded per process. The round-robin scheduler does
// not use it yet (ARCHITECTURE.md §6).
enum class Priority : uint8_t {
    kLow,
    kNormal,
    kHigh,
    kSystem,  // process 0
};

[[nodiscard]] constexpr lib::StringView priority_name(Priority priority) {
    switch (priority) {
    case Priority::kLow:
        return "low";
    case Priority::kNormal:
        return "normal";
    case Priority::kHigh:
        return "high";
    case Priority::kSystem:
        return "system";
    }
    return "?";
}

// Memory charged to a process: its threads' kernel stacks and control blocks,
// for every thread not yet freed, and its address space (ROADMAP 8.2).
struct MemoryUsage {
    uint64_t m_kernel_stack_bytes = 0;  // stack pages, the unmapped guards not counted
    uint64_t m_control_block_bytes = 0;
    uint64_t m_user_bytes = 0;        // pages mapped in its user half
    uint64_t m_page_table_bytes = 0;  // its PML4 and user-half tables; 0 for process 0
};

// A copy of one process's control block, for lookups (process_manager.hpp).
struct ProcessInfo {
    ProcessId m_pid = 0;
    ProcessId m_parent = 0;  // PPID
    char m_name[kMaxProcessName + 1] = {};
    ProcessState m_state = ProcessState::kCreated;
    Priority m_priority = Priority::kNormal;
    uint32_t m_threads = 0;      // its threads not yet freed, ended ones included
    uint32_t m_children = 0;     // processes in the table whose parent it is
    uint32_t m_main_thread = 0;  // sched::ThreadId of its first thread
    uint64_t m_cpu_ticks = 0;    // timer ticks that found one of its threads running
    uint64_t m_created_tick = 0;
    uint32_t m_creator_thread = 0;  // sched::ThreadId of the thread that created it
    bool m_parent_collects = false;  // as a zombie, it waits for its parent's wait() or collect()
    bool m_exiting = false;         // exit() or terminate() has begun; no new threads
    bool m_quiet_exit = false;      // SpawnOptions::m_quiet_exit
    ExitReason m_exit_reason = ExitReason::kNone;
    int32_t m_exit_code = 0;        // from exit() or terminate(); 0 if its threads returned
    uint64_t m_exit_tick = 0;       // from kTerminated on
    FaultInfo m_fault;              // with ExitReason::kFaulted
    uint32_t m_user_threads = 0;    // its threads that run in ring 3 (ROADMAP 8.4)
    mm::PhysAddr m_page_table_root;  // CR3 of its threads: its address space's PML4
    MemoryUsage m_memory;
};

}  // namespace valk::proc
