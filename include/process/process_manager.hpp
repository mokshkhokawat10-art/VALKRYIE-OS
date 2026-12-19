#pragma once

// The process manager (ROADMAP 8.1, ARCHITECTURE.md §6): the process table.
//
// - init() puts process 0, the kernel, in the table; sched::init() then makes
//   thread 0 its first thread. sched::spawn() adds a thread to the calling
//   thread's process; spawn() here creates a new process with one thread, a
//   child of the calling thread's process.
// - The scheduler reports every change of a thread's state, and the process's
//   state follows: running while one of its threads runs, ready while one could,
//   blocked while all wait, terminated once the last one has ended. Each change
//   is checked against is_valid_transition() (process/process.hpp).
// - A process ends when its last thread returns (exit code 0), when one of its
//   threads calls exit(code), or when another process calls terminate(pid,
//   code) (ROADMAP 8.3). A ring-3 thread (spawn_user(), ROADMAP 8.4) also
//   ends its process with an exception of its own (ExitReason::kFaulted).
//   exit() and terminate() mark it as ending, so that no thread may join it, and
//   have the scheduler end its other threads where they stopped; exit()'s
//   caller ends last.
// - The reaper thread frees ended threads (process/scheduler.hpp); when a
//   terminated process has no thread left it becomes a zombie, and its children pass to process 0
//   (kOrphanParent). Its slot, address space included, is freed at once, unless
//   it was created with m_parent_collects: then it stays, exit status and all,
//   until its parent's wait() (blocking) or collect() (not) takes it.
// - Address spaces (ROADMAP 8.2): process 0 runs on the kernel's
//   (vmm::AddressSpace::kernel()); spawn() gives every other process a private
//   one, a PML4 with the shared kernel half and an empty user half, which the
//   process owns and which is destroyed when its slot is freed. The scheduler
//   loads it on every switch to one of its threads. Priorities are recorded but
//   not scheduled on.
// - The foreground (ROADMAP 9.7.3): which ring-3 program the terminal's keyboard
//   belongs to. The programs started with m_foreground form a chain: the shell
//   starts the first, and the last one may start another on top of itself. The
//   last one is foreground_pid(); with none, the keyboard is the shell's. A
//   program that ends leaves the chain, and so do those above it, which run on
//   in the background: the keyboard always returns to who waits below.
//
// One CPU: interrupts off is the lock around the table, as for the scheduler.
// Normal kernel code only, never an interrupt handler.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "memory/address_space.hpp"
#include "process/process.hpp"
#include "process/scheduler.hpp"
#include "process/user_context.hpp"

namespace valk::proc {

enum class Status : uint8_t {
    kOk,
    kTableFull,     // every slot of the process table is taken, or all but the reserved ones
    kNoMemory,      // no memory for the address space, or for the first thread or its stack
    kNotFound,      // no process with this PID; wait(kAnyChild): no child to wait for
    kNotChild,      // wait(), collect(): not a child of the calling process
    kStillRunning,  // collect(): not a zombie yet
    kNotCollected,  // wait(), collect(): created without m_parent_collects
    kNotPermitted,  // terminate(): process 0 never ends
    kEnding,        // spawn(): the process was terminated before its first thread started, or
                    // the caller's process is ending
    kNotForeground,  // spawn_user() with m_foreground: not the caller's to give
    kBadUserContext,  // spawn_user(): invalid context, or its code or stack not mapped for ring 3
};

[[nodiscard]] lib::StringView status_name(Status status);

struct SpawnOptions {
    Priority m_priority = Priority::kNormal;
    // Keep the zombie, with its exit status, until the parent's wait() or collect().
    bool m_parent_collects = false;
    // The new process takes the keyboard (ROADMAP 9.7.3), spawn_user() only:
    // kNotForeground unless the caller is the foreground program, or kernel code
    // (the shell) while there is none.
    bool m_foreground = false;
    // The one that started it says how it ended (the shell, a ring-3 program):
    // its exit() is not logged as well.
    bool m_quiet_exit = false;
};

// What wait() and collect() return about a process that has ended.
struct ExitInfo {
    ProcessId m_pid = 0;
    char m_name[kMaxProcessName + 1] = {};
    ExitReason m_reason = ExitReason::kNone;
    int32_t m_exit_code = 0;
    FaultInfo m_fault;  // with ExitReason::kFaulted
    uint64_t m_cpu_ticks = 0;
    uint64_t m_created_tick = 0;
    uint64_t m_exit_tick = 0;
};

struct Stats {
    size_t m_processes = 0;  // in the table, zombies included
    size_t m_capacity = kMaxProcesses;
    size_t m_zombies = 0;    // in the table, waiting for their parent's wait() or collect()
    uint64_t m_created = 0;   // since boot, process 0 included
    uint64_t m_released = 0;  // slots freed since boot
    uint64_t m_exits = 0;         // processes that called exit(), since boot
    uint64_t m_terminations = 0;  // processes ended by terminate(), since boot
    uint64_t m_faults = 0;        // processes ended by a ring-3 exception, since boot
};

// Puts process 0 in the table. Once, after vmm::init() and timer::init() and
// before sched::init(), with interrupts off.
void init();

// True after init().
[[nodiscard]] bool ready();

// A new process `name` whose first thread runs `entry(arg)`; it ends when its
// last thread returns. Its PID and its thread's id in `pid` and `thread`.
// After sched::init().
[[nodiscard]] Status spawn(lib::StringView name, sched::ThreadEntry entry, void* arg,
                           ProcessId& pid, sched::ThreadId& thread,
                           const SpawnOptions& options = {});

// A new process `name` on `space`, whose first thread runs in ring 3 from
// `context` (ROADMAP 8.4). The caller has mapped the program and its stack in
// `space` (process/user_mode.hpp loads one); `space` must not be loaded. The
// process takes `space` whatever the result: on failure it is destroyed.
// kBadUserContext unless user::is_valid_context(context) and
// user::entry_is_mapped(*space, context). The thread first runs in ring 3: it
// enters the kernel only through an interrupt, an exception or a system call,
// and ends through exit(), a fault or terminate(). After sched::init().
[[nodiscard]] Status spawn_user(lib::StringView name, vmm::AddressSpace* space,
                                const user::UserContext& context, ProcessId& pid,
                                sched::ThreadId& thread, const SpawnOptions& options = {});

// The calling thread's process: kKernelPid before sched::init().
[[nodiscard]] ProcessId current_pid();

// The calling thread's process's address space: the kernel's before
// sched::init() and in process 0. Valid as long as the calling thread runs,
// since a process keeps its address space until its last thread is freed.
// There is no lookup by PID: nothing would keep another process's space alive.
[[nodiscard]] vmm::AddressSpace& current_address_space();

// Process `pid`. False if there is none.
[[nodiscard]] bool find(ProcessId pid, ProcessInfo& out);

// Process number `index` (0 first) of the table, in slot order: process 0
// first, the others not in creation order. False past the last.
[[nodiscard]] bool process_info(size_t index, ProcessInfo& out);

// Changes the recorded priority of process `pid`. kNotFound if there is none.
[[nodiscard]] Status set_priority(ProcessId pid, Priority priority);

// Ends the calling thread's process with `exit_code`: every other thread of it
// ends where it stopped, then the caller. Never returns. Not in process 0, not
// in an interrupt handler.
[[noreturn]] void exit(int32_t exit_code);

// Ends process `pid` with `exit_code`, the same way, from another process: all
// its threads are switched out, so none runs again, except one that is inside
// the file system, which finishes that operation first (ROADMAP 9.6,
// sched::defer_termination()). kOk also if it is ending or
// has ended already; kNotPermitted for process 0. On the caller's own process
// it is exit() and does not return.
[[nodiscard]] Status terminate(ProcessId pid, int32_t exit_code);

// The same for `pid` and every process started by it, directly or not, that
// still has its parent (ROADMAP 9.7.5): what Ctrl+C does, so that a program's
// helpers do not run on after it. Not for the caller's own process or one
// above it: kNotPermitted.
[[nodiscard]] Status terminate_tree(ProcessId pid, int32_t exit_code);

// Waits until child `pid` (or any child, with kAnyChild) created with
// m_parent_collects has ended, takes its exit status and frees its slot. Blocks
// the calling thread meanwhile; kNotFound, kNotChild or kNotCollected at once
// if there is nothing to wait for. After the scheduler runs (sched::running()),
// not in thread 0.
[[nodiscard]] Status wait(ProcessId pid, ExitInfo& out);

// The same without waiting: kStillRunning if no such child has ended yet.
[[nodiscard]] Status collect(ProcessId pid, ExitInfo& out);

// The ring-3 program the keyboard belongs to: the last of the foreground chain.
// kKernelPid if there is none. Until a program that has ended is freed it is
// still named here. With interrupts off the answer holds until they are on.
[[nodiscard]] ProcessId foreground_pid();

// A function called with the PID of each process that ends, however it ends,
// once its last thread is freed and before its parent can collect it: the file
// services close the files it left open (ROADMAP 9.6) and the readers of the
// keyboard look again whose it is (9.7.3: the chain has changed by then). In the
// reaper thread, with interrupts off: it must not block or take a lock.
// Also called for a process whose first thread could not be created.
using EndHook = void (*)(ProcessId pid);
void set_end_hook(EndHook hook);

// A function called for each new process, before its first thread exists: the file
// services give it its parent's current directory and standard streams (ROADMAP
// 9.8). In the thread that creates it, with interrupts off: it must not block.
using StartHook = void (*)(ProcessId parent, ProcessId child);
void set_start_hook(StartHook hook);

[[nodiscard]] Stats stats();

}  // namespace valk::proc
