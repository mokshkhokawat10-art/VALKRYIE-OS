#include "process/scheduler.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/panic.hpp"
#include "interrupts/irq.hpp"
#include "memory/heap.hpp"
#include "memory/kernel_image.hpp"
#include "memory/stacks.hpp"
#include "time/timer.hpp"

// kernel/process/context_switch.asm.
extern "C" void context_switch(uint64_t* save_rsp, uint64_t load_rsp);
extern "C" void thread_start();
// Called by thread_start with the new thread's Thread*.
extern "C" [[noreturn]] void sched_thread_entry(void* thread);

namespace valk::sched {

// The task control block.
struct Thread {
    uint64_t m_saved_rsp = 0;  // while not running: where context_switch left it
    ThreadId m_id = 0;
    ThreadState m_state = ThreadState::kReady;
    char m_name[kMaxThreadName + 1] = {};
    mm::VirtRange m_stack;  // from mm::stacks, except thread 0's
    ThreadEntry m_entry = nullptr;
    void* m_arg = nullptr;
    uint64_t m_wake_tick = 0;    // on the timer list: the tick to wake at
    uint64_t m_cpu_ticks = 0;    // ticks that found it running
    uint32_t m_irq_nesting = 0;  // irq::nesting() while it is switched out
    Thread* m_next = nullptr;        // the run queue, a wait queue or the zombies
    Thread* m_timer_next = nullptr;  // the timer list: sleep_ms() and wait_for()
    Thread* m_all_next = nullptr;    // every thread, in creation order
    WaitQueue* m_waiting_on = nullptr;  // kBlocked: the queue it is on
    bool m_on_timer = false;            // on the timer list
    bool m_timed_out = false;           // wait_for() ended by its timeout
};

namespace {

using Queue = WaitQueue;

void push(Queue& queue, Thread* thread) {
    thread->m_next = nullptr;
    if (queue.m_tail != nullptr) {
        queue.m_tail->m_next = thread;
    } else {
        queue.m_head = thread;
    }
    queue.m_tail = thread;
}

[[nodiscard]] Thread* pop(Queue& queue) {
    Thread* const thread = queue.m_head;
    if (thread != nullptr) {
        queue.m_head = thread->m_next;
        if (queue.m_head == nullptr) {
            queue.m_tail = nullptr;
        }
        thread->m_next = nullptr;
    }
    return thread;
}

// Takes `thread` out of `queue`, wherever it is in it.
void remove(Queue& queue, Thread* thread) {
    Thread* previous = nullptr;
    for (Thread* t = queue.m_head; t != nullptr; previous = t, t = t->m_next) {
        if (t != thread) {
            continue;
        }
        if (previous != nullptr) {
            previous->m_next = t->m_next;
        } else {
            queue.m_head = t->m_next;
        }
        if (queue.m_tail == t) {
            queue.m_tail = previous;
        }
        t->m_next = nullptr;
        return;
    }
}

// Thread 0: kmain on the boot stack, then the idle thread.
constinit Thread boot_thread;
constinit Thread* current = nullptr;
constinit Queue run_queue;
constinit Thread* timer_list = nullptr;  // unsorted: there are few threads
constinit Queue zombies;                 // finished, their stacks not yet freed
constinit ExitHook exit_hook = nullptr;
constinit Thread* all_head = nullptr;
constinit Thread* all_tail = nullptr;
constinit ThreadId next_id = 1;
constinit uint32_t quantum_left = kQuantumTicks;
constinit bool initialized = false;
constinit bool started = false;

void set_name(Thread& thread, lib::StringView name) {
    const size_t count = name.size() < kMaxThreadName ? name.size() : kMaxThreadName;
    for (size_t i = 0; i < count; ++i) {
        thread.m_name[i] = name[i];
    }
    thread.m_name[count] = '\0';
}

[[nodiscard]] Thread* idle_thread() {
    return &boot_thread;
}

void switch_to(Thread* next) {
    Thread* const previous = current;
    next->m_state = ThreadState::kRunning;
    previous->m_irq_nesting = irq::nesting();
    irq::set_nesting(next->m_irq_nesting);
    current = next;
    context_switch(&previous->m_saved_rsp, next->m_saved_rsp);
    // Back in `previous`, switched to by some later schedule().
}

// Runs the next ready thread, or the idle thread when none is. A running
// thread goes to the back of the queue; one that blocked, sleeps or finished
// has been put elsewhere already. Interrupts off.
void schedule() {
    Thread* const previous = current;
    if (previous->m_state == ThreadState::kRunning) {
        previous->m_state = ThreadState::kReady;
        if (previous != idle_thread()) {
            push(run_queue, previous);
        }
    }
    Thread* next = pop(run_queue);
    if (next == nullptr) {
        next = idle_thread();
    }
    quantum_left = kQuantumTicks;
    if (next == previous) {
        previous->m_state = ThreadState::kRunning;
        return;
    }
    switch_to(next);
}

void add_timer(Thread* thread, uint64_t ms) {
    thread->m_wake_tick = timer::ticks() + timer::ticks_for_ms(ms) + 1;
    thread->m_timer_next = timer_list;
    timer_list = thread;
    thread->m_on_timer = true;
}

void remove_timer(Thread* thread) {
    for (Thread** link = &timer_list; *link != nullptr; link = &(*link)->m_timer_next) {
        if (*link == thread) {
            *link = thread->m_timer_next;
            break;
        }
    }
    thread->m_timer_next = nullptr;
    thread->m_on_timer = false;
}

// Readies the threads whose time has come: sleepers, and timed waiters, which
// leave their wait queue as if woken, with m_timed_out set.
void wake_timers(uint64_t now) {
    Thread** link = &timer_list;
    while (*link != nullptr) {
        Thread* const thread = *link;
        if (thread->m_wake_tick > now) {
            link = &thread->m_timer_next;
            continue;
        }
        *link = thread->m_timer_next;
        thread->m_timer_next = nullptr;
        thread->m_on_timer = false;
        if (thread->m_waiting_on != nullptr) {
            remove(*thread->m_waiting_on, thread);
            thread->m_waiting_on = nullptr;
            thread->m_timed_out = true;
        }
        thread->m_state = ThreadState::kReady;
        push(run_queue, thread);
    }
}

// The timer's tick handler: in IRQ0, interrupts off.
void on_tick() {
    if (!started) {
        return;
    }
    ++current->m_cpu_ticks;
    wake_timers(timer::ticks());
    if (current == idle_thread()) {
        if (run_queue.m_head != nullptr) {
            schedule();
        }
        return;
    }
    if (quantum_left > 0) {
        --quantum_left;
    }
    if (quantum_left == 0) {
        if (run_queue.m_head != nullptr) {
            schedule();
        } else {
            quantum_left = kQuantumTicks;  // nobody else wants the CPU
        }
    }
}

void unlink(Thread* thread) {
    Thread* previous = nullptr;
    for (Thread* t = all_head; t != nullptr; previous = t, t = t->m_all_next) {
        if (t != thread) {
            continue;
        }
        if (previous != nullptr) {
            previous->m_all_next = t->m_all_next;
        } else {
            all_head = t->m_all_next;
        }
        if (all_tail == t) {
            all_tail = previous;
        }
        return;
    }
}

// Frees what finished threads leave: their stacks and control blocks. In the
// idle thread, never on the stack being freed.
void reap() {
    for (;;) {
        Thread* dead = nullptr;
        {
            const arch::InterruptGuard guard;
            dead = pop(zombies);
            if (dead == nullptr) {
                return;
            }
            unlink(dead);
        }
        mm::stacks::release(dead->m_stack);
        heap::destroy(dead);
    }
}

}  // namespace

void init() {
    VALK_ASSERT(!initialized, "sched: init() called twice");
    VALK_ASSERT(!arch::interrupts_enabled(), "sched: init() with interrupts on");
    VALK_ASSERT(timer::ready(), "sched: init() before timer::init()");
    boot_thread.m_id = 0;
    boot_thread.m_state = ThreadState::kRunning;
    boot_thread.m_stack = mm::kernel_stack();
    set_name(boot_thread, "kmain");
    current = &boot_thread;
    all_head = &boot_thread;
    all_tail = &boot_thread;
    timer::set_tick_handler(&on_tick);
    initialized = true;
}

bool ready() {
    return initialized;
}

bool running() {
    return started;
}

bool spawn(lib::StringView name, ThreadEntry entry, void* arg, ThreadId& id) {
    VALK_ASSERT(initialized, "sched: spawn() before init()");
    VALK_ASSERT(entry != nullptr, "sched: spawn() without an entry function");
    VALK_ASSERT(!irq::in_interrupt(), "sched: spawn() in an interrupt handler");
    Thread* const thread = heap::create<Thread>();
    if (thread == nullptr) {
        return false;
    }
    if (!mm::stacks::allocate(thread->m_stack)) {
        heap::destroy(thread);
        return false;
    }
    set_name(*thread, name);
    thread->m_entry = entry;
    thread->m_arg = arg;

    // The frame that context_switch pops for its first switch to the thread:
    // R15, R14, R13, R12 (the Thread*), RBX, RBP, then the return address.
    // The stack top is 16-byte aligned, so thread_start finds RSP aligned.
    uint64_t* top = thread->m_stack.m_end.as_ptr<uint64_t>();
    *--top = reinterpret_cast<uintptr_t>(&thread_start);
    *--top = 0;                                     // RBP
    *--top = 0;                                     // RBX
    *--top = reinterpret_cast<uintptr_t>(thread);   // R12
    *--top = 0;                                     // R13
    *--top = 0;                                     // R14
    *--top = 0;                                     // R15
    thread->m_saved_rsp = reinterpret_cast<uintptr_t>(top);

    const arch::InterruptGuard guard;
    thread->m_id = next_id++;
    all_tail->m_all_next = thread;
    all_tail = thread;
    thread->m_state = ThreadState::kReady;
    push(run_queue, thread);
    id = thread->m_id;
    return true;
}

void run_idle() {
    VALK_ASSERT(initialized && !started, "sched: run_idle() before init() or twice");
    VALK_ASSERT(current == idle_thread(), "sched: run_idle() outside thread 0");
    set_name(boot_thread, "idle");
    started = true;
    for (;;) {
        reap();
        arch::disable_interrupts();
        if (run_queue.m_head != nullptr) {
            schedule();
            arch::enable_interrupts();
        } else {
            // sti; hlt: an interrupt between the check and the halt still wakes it.
            arch::enable_interrupts_and_halt();
        }
    }
}

void exit_thread() {
    arch::disable_interrupts();
    VALK_ASSERT(current != idle_thread(), "sched: thread 0 cannot exit");
    if (exit_hook != nullptr) {
        exit_hook(current->m_id);
    }
    current->m_state = ThreadState::kTerminated;
    push(zombies, current);
    schedule();
    core::panic("sched: a finished thread was resumed");
}

void yield() {
    if (!started) {
        return;
    }
    VALK_ASSERT(!irq::in_interrupt(), "sched: yield() in an interrupt handler");
    const arch::InterruptGuard guard;
    schedule();
}

void sleep_ms(uint64_t ms) {
    if (!started || current == idle_thread()) {
        timer::sleep_ms(ms);
        return;
    }
    VALK_ASSERT(!irq::in_interrupt(), "sched: sleep_ms() in an interrupt handler");
    const arch::InterruptGuard guard;
    current->m_state = ThreadState::kSleeping;
    add_timer(current, ms);
    schedule();
}

void wait(WaitQueue& queue) {
    VALK_ASSERT(started && current != idle_thread(), "sched: wait() outside a thread");
    VALK_ASSERT(!arch::interrupts_enabled(), "sched: wait() with interrupts on");
    VALK_ASSERT(!irq::in_interrupt(), "sched: wait() in an interrupt handler");
    current->m_state = ThreadState::kBlocked;
    current->m_waiting_on = &queue;
    push(queue, current);
    schedule();
}

bool wait_for(WaitQueue& queue, uint64_t ms) {
    VALK_ASSERT(started && current != idle_thread(), "sched: wait_for() outside a thread");
    VALK_ASSERT(!arch::interrupts_enabled(), "sched: wait_for() with interrupts on");
    VALK_ASSERT(!irq::in_interrupt(), "sched: wait_for() in an interrupt handler");
    current->m_state = ThreadState::kBlocked;
    current->m_waiting_on = &queue;
    current->m_timed_out = false;
    push(queue, current);
    add_timer(current, ms);
    schedule();
    return !current->m_timed_out;
}

void wake_all(WaitQueue& queue) {
    const arch::InterruptGuard guard;
    while (Thread* const thread = pop(queue)) {
        if (thread->m_on_timer) {
            remove_timer(thread);  // a timed wait woken in time
        }
        thread->m_waiting_on = nullptr;
        thread->m_state = ThreadState::kReady;
        push(run_queue, thread);
    }
}

void set_exit_hook(ExitHook hook) {
    const arch::InterruptGuard guard;
    exit_hook = hook;
}

ThreadId current_id() {
    return current != nullptr ? current->m_id : 0;
}

bool thread_info(size_t index, ThreadInfo& out) {
    const arch::InterruptGuard guard;
    Thread* thread = all_head;
    for (size_t i = 0; thread != nullptr && i < index; ++i) {
        thread = thread->m_all_next;
    }
    if (thread == nullptr) {
        return false;
    }
    out.m_id = thread->m_id;
    out.m_state = thread->m_state;
    for (size_t i = 0; i <= kMaxThreadName; ++i) {
        out.m_name[i] = thread->m_name[i];
    }
    out.m_cpu_ticks = thread->m_cpu_ticks;
    out.m_stack_bytes = thread->m_stack.size();
    return true;
}

}  // namespace valk::sched

extern "C" void sched_thread_entry(void* opaque) {
    auto* const thread = static_cast<valk::sched::Thread*>(opaque);
    valk::arch::enable_interrupts();
    thread->m_entry(thread->m_arg);
    valk::sched::exit_thread();
}
