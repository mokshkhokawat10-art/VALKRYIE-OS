#pragma once

// Kernel threads and the scheduler (ROADMAP 5.7, ARCHITECTURE.md §6): one
// address space, preemptive round-robin, driven by the timer tick.
//
// - init() turns the flow that calls it (kmain, on the boot stack) into
//   thread 0. Once kmain has started the other threads, it calls run_idle():
//   thread 0 becomes the idle thread, which runs only when no other thread is
//   ready and halts the CPU.
// - The reaper, a thread of process 0 that run_idle() starts, frees the stacks
//   and control blocks of finished threads (ROADMAP 9.7.1). It is scheduled like
//   any other, so that finished threads and processes go however busy the CPU is.
// - Every other thread has a kThreadStackSize stack from mm::stacks, above an
//   unmapped guard, and runs `entry(arg)` with interrupts on; returning from
//   it ends the thread.
// - A thread runs for kQuantumTicks timer ticks (10 ms) unless it blocks,
//   sleeps or yields; then the next ready thread, in FIFO order, runs. The
//   switch happens inside the timer's IRQ handler, after the PIC has been
//   acknowledged (irq::dispatch()).
// - The switch itself (kernel/process/context_switch.asm) saves the callee-
//   saved registers on the old stack and swaps RSP. It always runs with
//   interrupts off; each thread's own RFLAGS comes back with its iretq or its
//   InterruptGuard.
//
// - Every thread belongs to one process for its whole life (ROADMAP 8.1,
//   process/process_manager.hpp): thread 0 to process 0, a thread from
//   spawn() to the caller's process, a process's first thread to the process
//   that proc::spawn() created. The scheduler reports each change of a
//   thread's state to the process manager, which derives the process's state;
//   scheduling itself stays per thread. A switch to a thread of another
//   process loads that process's address space into CR3 (ROADMAP 8.2); one
//   between threads of the same process does not. When a process ends, the
//   manager has the scheduler end its other threads where they stopped: they
//   leave every queue and are never switched to again (ROADMAP 8.3), except one
//   that has deferred it, which ends itself a little later (ROADMAP 9.6).
// - A thread runs in ring 0 (spawn()) or in ring 3 (proc::spawn_user(), ROADMAP
//   8.4). Both kinds have a kernel stack and are scheduled alike: a ring-3
//   thread is switched out only inside the kernel, after an interrupt,
//   exception or system call entered it at the top of its kernel stack. Each
//   switch sets the TSS's RSP0 to the next thread's kernel stack top.
//
// One CPU: interrupts off is the lock around the scheduler's queues.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::sched {

using ThreadId = uint32_t;
using ThreadEntry = void (*)(void* arg);

enum class ThreadState : uint8_t {
    kRunning,
    kReady,
    kSleeping,
    kBlocked,
    kTerminated,
};

inline constexpr uint32_t kQuantumTicks = 1;  // 10 ms at timer::kTickHz
inline constexpr size_t kMaxThreadName = 23;

struct Thread;

// Threads waiting for an event, woken all at once by wake_all(). An interrupt
// handler may wake them.
struct WaitQueue {
    Thread* m_head = nullptr;
    Thread* m_tail = nullptr;
};

struct ThreadInfo {
    ThreadId m_id = 0;
    ThreadState m_state = ThreadState::kReady;
    char m_name[kMaxThreadName + 1] = {};
    uint64_t m_cpu_ticks = 0;
    uint64_t m_stack_bytes = 0;
    uint32_t m_process = 0;  // the proc::ProcessId of its process
    bool m_user = false;     // it runs in ring 3 (ROADMAP 8.4)
};

// The calling flow becomes thread 0, the first thread of process 0. Once,
// after the heap, the VMM, the timer and proc::init(), with interrupts off.
void init();

// True after init().
[[nodiscard]] bool ready();

// True once run_idle() has started scheduling: from then on blocking calls
// switch threads instead of halting.
[[nodiscard]] bool running();

// A new thread of the calling thread's process, ready to run. False when no
// stack or no memory is left, or when the process is ending (proc::exit(),
// proc::terminate()). Normal kernel code only. A new process with its first
// thread comes from proc::spawn().
[[nodiscard]] bool spawn(lib::StringView name, ThreadEntry entry, void* arg, ThreadId& id);

// Thread 0 only, once: starts the reaper and scheduling, and becomes the idle
// thread.
[[noreturn]] void run_idle();

// Ends the calling thread. Not thread 0.
[[noreturn]] void exit_thread();

// Lets the other ready threads run first.
void yield();

// Waits at least `ms` milliseconds; other threads run meanwhile. Before
// run_idle(), or in thread 0, it halts like timer::sleep_ms().
void sleep_ms(uint64_t ms);

// Blocks the calling thread on `queue` until wake_all(). Precondition:
// interrupts off, so that the condition checked before cannot change
// unnoticed; they are off again on return. Not in thread 0.
void wait(WaitQueue& queue);

// The same, but for at most `ms` milliseconds: true if wake_all() ended the
// wait, false if the time ran out. Same preconditions as wait().
[[nodiscard]] bool wait_for(WaitQueue& queue, uint64_t ms);

// Makes every thread waiting on `queue` ready. Any context.
void wake_all(WaitQueue& queue);

// A function called with the id of each thread that ends, with interrupts off,
// just before it stops for good: the desktop closes the windows the thread left
// open (ROADMAP 7.2). It runs in the ending thread, or, when a process ends all
// its threads (ROADMAP 8.3), in the thread that ends them. It must not block.
using ExitHook = void (*)(ThreadId id);
void set_exit_hook(ExitHook hook);

// Between defer_termination() and allow_termination() the end of the calling
// thread's process (proc::exit() in another thread, proc::terminate()) does
// not end the thread where it stopped: it runs on, and allow_termination()
// ends it, then not returning. For changes that must not stay half-made: the
// VFS holds it while a thread is inside (fs::VfsGuard, ROADMAP 9.6). Calls
// nest. The thread must not wait between them for something that only the
// ending of its process would bring. Before init() they do nothing.
void defer_termination();
void allow_termination();

// Both for a scope. Declare it first: its end may be the thread's, and what is
// declared after it is destroyed before that.
class TerminationHold {
public:
    TerminationHold() { defer_termination(); }
    ~TerminationHold() { allow_termination(); }
    TerminationHold(const TerminationHold&) = delete;
    TerminationHold& operator=(const TerminationHold&) = delete;
};

[[nodiscard]] ThreadId current_id();

// Thread `index` (0 first) in creation order. False past the last.
[[nodiscard]] bool thread_info(size_t index, ThreadInfo& out);

}  // namespace valk::sched
