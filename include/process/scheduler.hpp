#pragma once

// Kernel threads and the scheduler (ROADMAP 5.7, ARCHITECTURE.md §6): one
// address space, preemptive round-robin, driven by the timer tick.
//
// - init() turns the flow that calls it (kmain, on the boot stack) into
//   thread 0. Once kmain has started the other threads, it calls run_idle():
//   thread 0 becomes the idle thread, which runs only when no other thread is
//   ready, halts the CPU, and frees the stacks of finished threads.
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
};

// The calling flow becomes thread 0. Once, after the heap, the VMM and the
// timer, with interrupts off.
void init();

// True after init().
[[nodiscard]] bool ready();

// True once run_idle() has started scheduling: from then on blocking calls
// switch threads instead of halting.
[[nodiscard]] bool running();

// A new thread, ready to run. False when no stack or no memory is left.
// Normal kernel code only.
[[nodiscard]] bool spawn(lib::StringView name, ThreadEntry entry, void* arg, ThreadId& id);

// Thread 0 only, once: starts scheduling and becomes the idle thread.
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

// A function called with the id of each thread that ends, in that thread,
// with interrupts off, just before it stops for good: the desktop closes the
// windows the thread left open (ROADMAP 7.2). It must not block.
using ExitHook = void (*)(ThreadId id);
void set_exit_hook(ExitHook hook);

[[nodiscard]] ThreadId current_id();

// Thread `index` (0 first) in creation order. False past the last.
[[nodiscard]] bool thread_info(size_t index, ThreadInfo& out);

}  // namespace valk::sched
