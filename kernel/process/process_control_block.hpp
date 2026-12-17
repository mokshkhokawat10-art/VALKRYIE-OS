#pragma once

// The process control block (ROADMAP 8.1, ARCHITECTURE.md §6) and the calls
// between the scheduler and the process manager. Private to kernel/process/:
// other modules see a process through proc::ProcessInfo.
//
// The PCB holds what a process owns; its threads' thread control blocks
// (scheduler.cpp) hold what runs. The CPU context and the kernel stack are per
// thread, so the PCB reaches them through its threads: their states are
// summarized in m_threads, their memory in m_memory, and m_main_thread names
// the first one.

#include <stdint.h>

#include "interrupts/interrupt_frame.hpp"
#include "memory/address_space.hpp"
#include "process/process.hpp"
#include "process/scheduler.hpp"

namespace valk::proc {

// How many of a process's threads are in each scheduler state.
struct ThreadCounts {
    uint32_t m_running = 0;  // 0 or 1: one CPU
    uint32_t m_ready = 0;
    uint32_t m_waiting = 0;  // sleeping or blocked
    uint32_t m_ended = 0;    // terminated, not freed yet by the reaper

    [[nodiscard]] constexpr uint32_t live() const { return m_running + m_ready + m_waiting; }
    [[nodiscard]] constexpr uint32_t total() const { return live() + m_ended; }
};

struct Process {
    // Identity.
    ProcessId m_pid = 0;
    ProcessId m_parent = 0;  // PPID: process 0 is its own parent
    char m_name[kMaxProcessName + 1] = {};

    // Scheduling.
    ProcessState m_state = ProcessState::kCreated;
    Priority m_priority = Priority::kNormal;
    uint64_t m_cpu_ticks = 0;  // charged by the timer tick, ended threads included

    // Threads.
    ThreadCounts m_threads;
    sched::ThreadId m_main_thread = 0;  // the first thread, whose entry started it
    uint32_t m_user_threads = 0;  // of those not yet freed, the ones that run in ring 3

    // Address space and memory. The process owns its address space (a private
    // PML4, created by spawn() and destroyed by release()), except process 0,
    // which runs on the kernel's (ROADMAP 8.2). Its threads run with it in CR3.
    vmm::AddressSpace* m_address_space = nullptr;
    MemoryUsage m_memory;  // kernel stacks and control blocks; the rest comes from the space

    // Creation and exit.
    uint64_t m_created_tick = 0;    // timer::ticks()
    sched::ThreadId m_creator = 0;  // the thread that called proc::spawn()
    uint64_t m_exit_tick = 0;       // set on kTerminated
    int32_t m_exit_code = 0;        // from exit() or terminate(); 0 when its threads return
    ExitReason m_exit_reason = ExitReason::kNone;  // set by the first exit() or terminate()
    bool m_exiting = false;  // exit() or terminate() has begun: no new thread may join
    FaultInfo m_fault;       // with ExitReason::kFaulted (ROADMAP 8.4)

    // Relationships.
    uint32_t m_children = 0;         // table entries whose m_parent is this PID
    bool m_parent_collects = false;  // the zombie waits for the parent's wait() or collect()
    bool m_quiet_exit = false;       // its exit() is not logged (SpawnOptions)
    sched::WaitQueue m_child_waiters;  // its threads blocked in wait(), woken by a child's end

    bool m_in_use = false;  // the table slot holds a process
};

namespace detail {

// For the scheduler (scheduler.cpp). Each runs with interrupts off.

// Process 0's control block. After proc::init().
[[nodiscard]] Process& kernel_process();

// Thread `id` joins `process` in `state`; `stack_bytes` and `control_bytes`
// are charged to it. The first thread to join becomes its main thread. `user`:
// it runs in ring 3.
void attach_thread(Process& process, sched::ThreadId id, sched::ThreadState state,
                   uint64_t stack_bytes, uint64_t control_bytes, bool user);

// One of its threads changed state. Any context: an interrupt handler may wake
// a thread. Updates the process's state; panics on an invalid transition.
void thread_state_changed(Process& process, sched::ThreadState from, sched::ThreadState to);

// The reaper has freed an ended thread of `process`, its stack and its
// control block. When none is left, the process becomes a zombie, and its slot
// is freed unless the parent collects it. Normal kernel code.
void release_thread(Process& process, uint64_t stack_bytes, uint64_t control_bytes, bool user);

// Whether a new thread may join `process`: not once it is ending (ROADMAP 8.3).
[[nodiscard]] bool accepts_threads(const Process& process);

// For the ring-3 module (user_mode.cpp). Ends the calling thread's process
// after an exception of its ring-3 code (ROADMAP 8.4): records `fault` and
// ExitReason::kFaulted with fault_exit_code(), then ends it as exit() does.
// Never returns. In the exception's handler, on the thread's kernel stack.
[[noreturn]] void exit_on_fault(const FaultInfo& fault);

}  // namespace detail

}  // namespace valk::proc

namespace valk::sched::detail {

// For the process manager (process_manager.cpp).

// sched::spawn(), but the new thread joins `process` rather than the caller's.
// False also when `process` no longer accepts threads.
[[nodiscard]] bool spawn_in(proc::Process& process, lib::StringView name, ThreadEntry entry,
                            void* arg, ThreadId& id);

// The same for a thread that runs in ring 3 (ROADMAP 8.4). Its kernel stack
// starts with `initial` at the top, its user context (user::to_frame()), and
// below it a context_switch frame that returns into interrupt_return: the
// first switch to the thread pops the frame and executes iretq, so the thread
// enters ring 3 with its kernel stack empty. From then on it is in the kernel
// only between an entry from ring 3 (at the TSS's RSP0, its stack's top) and
// the iretq back. The caller has checked `initial`.
[[nodiscard]] bool spawn_user_in(proc::Process& process, lib::StringView name,
                                 const intr::InterruptFrame& initial, ThreadId& id);

// Ends every thread of `process` but the calling one (ROADMAP 8.3). Each is
// switched out, so it stopped either in a blocking call or where a timer tick
// preempted it, with interrupts on: shared kernel state is changed only with
// interrupts off, so none is left half-changed. Each leaves the queue it is on
// (run queue, wait queue, timer list), runs the exit hook, becomes kTerminated
// and goes to the reaper to be freed; it is never switched to again.
// Waiting threads end before ready ones, so the process's state goes straight
// to kTerminated. A thread that has deferred its termination is left running:
// it ends in sched::allow_termination() (ROADMAP 9.6). Interrupts off.
void end_threads_of(proc::Process& process);

// The calling thread's process; nullptr before sched::init().
[[nodiscard]] proc::Process* current_process();

}  // namespace valk::sched::detail
