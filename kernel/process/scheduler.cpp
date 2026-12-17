#include "process/scheduler.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/gdt.hpp"
#include "core/log.hpp"
#include "core/panic.hpp"
#include "interrupts/interrupt_frame.hpp"
#include "interrupts/irq.hpp"
#include "memory/heap.hpp"
#include "memory/kernel_image.hpp"
#include "memory/stacks.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process_control_block.hpp"
#include "time/timer.hpp"

// kernel/process/context_switch.asm.
extern "C" void context_switch(uint64_t* save_rsp, uint64_t load_rsp);
extern "C" void thread_start();
// Called by thread_start with the new thread's Thread*.
extern "C" [[noreturn]] void sched_thread_entry(void* thread);
// kernel/interrupts/isr_stubs.asm: the entry stubs' return half. With RSP at an
// InterruptFrame, it restores the frame's general registers and executes
// iretq. A new user thread's first context_switch returns into it (ROADMAP 8.4).
extern "C" void interrupt_return();

namespace valk::sched {

static_assert(__is_same(proc::ProcessId, uint32_t), "ThreadInfo::m_process holds a ProcessId");

// A switched-out thread's CPU context: what context_switch pushed on its
// stack, lowest address first. The thread's m_saved_rsp points at it.
struct SwitchFrame {
    uint64_t m_r15 = 0;
    uint64_t m_r14 = 0;
    uint64_t m_r13 = 0;
    uint64_t m_r12 = 0;
    uint64_t m_rbx = 0;
    uint64_t m_rbp = 0;
    uint64_t m_return = 0;  // where context_switch's `ret` goes
};
static_assert(sizeof(SwitchFrame) == 7 * sizeof(uint64_t),
              "context_switch pushes six registers on top of its return address");

// The thread control block. Its process (proc::Process) holds what the thread
// shares with the process's other threads.
struct Thread {
    uint64_t m_saved_rsp = 0;  // while not running: its SwitchFrame
    ThreadId m_id = 0;
    ThreadState m_state = ThreadState::kReady;  // changed only by set_state()
    char m_name[kMaxThreadName + 1] = {};
    proc::Process* m_process = nullptr;  // the process it belongs to, for its whole life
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
    // It runs in ring 3 (ROADMAP 8.4): created by spawn_user_in(), it never runs
    // m_entry. Its kernel stack is used only by entries from ring 3.
    bool m_user = false;
    // defer_termination() calls not yet undone: its process's end leaves it to
    // end itself (ROADMAP 9.6).
    uint32_t m_termination_holds = 0;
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
constinit WaitQueue reaper_sleep;        // the reaper, while no thread is in zombies
constinit bool reaper_started = false;   // if not, the idle thread frees the zombies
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

// Every change of a thread's state goes through here, so that its process's
// state follows (proc::detail::thread_state_changed()). Interrupts off.
void set_state(Thread& thread, ThreadState state) {
    const ThreadState previous = thread.m_state;
    thread.m_state = state;
    if (thread.m_process != nullptr && previous != state) {
        proc::detail::thread_state_changed(*thread.m_process, previous, state);
    }
}

void switch_to(Thread* next) {
    Thread* const previous = current;
    set_state(*next, ThreadState::kRunning);
    previous->m_irq_nesting = irq::nesting();
    irq::set_nesting(next->m_irq_nesting);
    // The next thread's address space (ROADMAP 8.2). activate() reloads CR3
    // only if another space is loaded, so a switch between threads of one
    // process keeps the TLB. This runs on the previous thread's stack, in the
    // kernel half, which every space maps alike: execution goes on.
    next->m_process->m_address_space->activate();
    // The stack the CPU takes on an entry from ring 3 (ROADMAP 8.4): the top of
    // the next thread's kernel stack, so that an interrupt in its ring-3 code
    // lands on its own stack, empty while it is in ring 3. Set for every
    // thread, so that RSP0 never names another thread's stack, or a freed one.
    gdt::set_kernel_stack(next->m_stack.m_end);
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
        set_state(*previous, ThreadState::kReady);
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
        set_state(*previous, ThreadState::kRunning);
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
        set_state(*thread, ThreadState::kReady);
        push(run_queue, thread);
    }
}

// The timer's tick handler: in IRQ0, interrupts off.
void on_tick() {
    if (!started) {
        return;
    }
    ++current->m_cpu_ticks;
    ++current->m_process->m_cpu_ticks;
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

// An ended thread, to be freed by the reaper. The caller may be that thread,
// still on its stack: the reaper runs only once the CPU has switched away from
// it. Interrupts off.
void bury(Thread* thread) {
    push(zombies, thread);
    wake_all(reaper_sleep);
}

// Frees what finished threads leave: their stacks and control blocks, and
// gives the memory back to their processes. In the reaper (or the idle thread
// without one), never on the stack being freed.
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
        // Its process hears of it last: that may wake a parent in proc::wait(),
        // which then finds everything of the thread freed.
        proc::Process& process = *dead->m_process;
        const uint64_t stack_bytes = dead->m_stack.size();
        const bool user = dead->m_user;
        mm::stacks::release(dead->m_stack);
        heap::destroy(dead);
        proc::detail::release_thread(process, stack_bytes, sizeof(Thread), user);
    }
}

// The reaper (ROADMAP 9.7.1): a thread of process 0 that sleeps until a thread
// has ended, then frees it. It takes its turn like any other thread, so a
// process ends, and its parent's wait() returns, however busy the CPU is. The
// idle thread, which did this before, never runs while any thread is ready.
void run_reaper(void* /*arg*/) {
    for (;;) {
        reap();
        // Off from the check to the sleep, so that no thread's end goes unseen.
        const arch::InterruptGuard guard;
        if (zombies.m_head == nullptr) {
            wait(reaper_sleep);
        }
    }
}

}  // namespace

void init() {
    VALK_ASSERT(!initialized, "sched: init() called twice");
    VALK_ASSERT(!arch::interrupts_enabled(), "sched: init() with interrupts on");
    VALK_ASSERT(timer::ready(), "sched: init() before timer::init()");
    VALK_ASSERT(proc::ready(), "sched: init() before proc::init()");
    boot_thread.m_id = 0;
    boot_thread.m_stack = mm::kernel_stack();
    set_name(boot_thread, "kmain");
    // Thread 0 is process 0's first thread. Its control block is static, so
    // only its stack is charged. It joins ready and starts running at once,
    // so that process 0 goes through kCreated -> kReady -> kRunning.
    boot_thread.m_process = &proc::detail::kernel_process();
    proc::detail::attach_thread(*boot_thread.m_process, boot_thread.m_id, boot_thread.m_state,
                                boot_thread.m_stack.size(), 0, false);
    set_state(boot_thread, ThreadState::kRunning);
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
    return detail::spawn_in(*current->m_process, name, entry, arg, id);
}

namespace {

// A new thread's control block and kernel stack, known to no one yet; nullptr
// when no memory or no stack is left. Normal kernel code.
[[nodiscard]] Thread* new_thread(lib::StringView name) {
    VALK_ASSERT(initialized, "sched: spawn() before init()");
    VALK_ASSERT(!irq::in_interrupt(), "sched: spawn() in an interrupt handler");
    Thread* const thread = heap::create<Thread>();
    if (thread == nullptr) {
        return nullptr;
    }
    if (!mm::stacks::allocate(thread->m_stack)) {
        heap::destroy(thread);
        return nullptr;
    }
    set_name(*thread, name);
    return thread;
}

// Gives `thread`, whose stack holds its first context, an id and makes it
// ready in `process`. When the process is ending (ROADMAP 8.3), frees it
// instead, as if it never existed, and returns false.
[[nodiscard]] bool admit(proc::Process& process, Thread* thread, ThreadId& id) {
    {
        const arch::InterruptGuard guard;
        if (proc::detail::accepts_threads(process)) {
            thread->m_id = next_id++;
            all_tail->m_all_next = thread;
            all_tail = thread;
            // A new thread is kReady from its construction; joining its process
            // counts it so.
            thread->m_process = &process;
            proc::detail::attach_thread(process, thread->m_id, thread->m_state,
                                        thread->m_stack.size(), sizeof(Thread), thread->m_user);
            push(run_queue, thread);
            id = thread->m_id;
            return true;
        }
    }
    mm::stacks::release(thread->m_stack);
    heap::destroy(thread);
    return false;
}

}  // namespace

bool detail::spawn_in(proc::Process& process, lib::StringView name, ThreadEntry entry, void* arg,
                      ThreadId& id) {
    VALK_ASSERT(entry != nullptr, "sched: spawn() without an entry function");
    Thread* const thread = new_thread(name);
    if (thread == nullptr) {
        return false;
    }
    thread->m_entry = entry;
    thread->m_arg = arg;

    // The context that context_switch pops for its first switch to the
    // thread: R12 carries the Thread*, and `ret` lands in thread_start. The
    // stack top is 16-byte aligned, so thread_start finds RSP aligned.
    void* const slot = thread->m_stack.m_end.as_ptr<SwitchFrame>() - 1;
    SwitchFrame* const frame = new (slot) SwitchFrame{};
    frame->m_r12 = reinterpret_cast<uintptr_t>(thread);
    frame->m_return = reinterpret_cast<uintptr_t>(&thread_start);
    thread->m_saved_rsp = reinterpret_cast<uintptr_t>(frame);
    return admit(process, thread, id);
}

bool detail::spawn_user_in(proc::Process& process, lib::StringView name,
                           const intr::InterruptFrame& initial, ThreadId& id) {
    VALK_ASSERT(intr::from_user(initial), "sched: a user thread's first frame not for ring 3");
    VALK_ASSERT(&process != idle_thread()->m_process, "sched: a user thread in process 0");
    Thread* const thread = new_thread(name);
    if (thread == nullptr) {
        return false;
    }
    thread->m_user = true;

    // The stack, from its top down: the user context as an InterruptFrame,
    // exactly where an entry from ring 3 would leave one (RSP0 is the top,
    // which is 16-byte aligned, as the CPU's own alignment would give), and a
    // SwitchFrame whose `ret` goes to interrupt_return. So the first switch to
    // the thread pops the frame and executes iretq into ring 3, with interrupts
    // on from the frame's RFLAGS and the stack empty again.
    void* const frame_slot = thread->m_stack.m_end.as_ptr<intr::InterruptFrame>() - 1;
    intr::InterruptFrame* const user_frame = new (frame_slot) intr::InterruptFrame{initial};
    void* const switch_slot = reinterpret_cast<SwitchFrame*>(user_frame) - 1;
    SwitchFrame* const frame = new (switch_slot) SwitchFrame{};
    frame->m_return = reinterpret_cast<uintptr_t>(&interrupt_return);
    thread->m_saved_rsp = reinterpret_cast<uintptr_t>(frame);
    return admit(process, thread, id);
}

void detail::end_threads_of(proc::Process& process) {
    VALK_ASSERT(!arch::interrupts_enabled(), "sched: end_threads_of() with interrupts on");
    VALK_ASSERT(&process != idle_thread()->m_process, "sched: process 0 cannot end");
    // Pass 0 ends the waiting threads, pass 1 the ready ones.
    for (int pass = 0; pass < 2; ++pass) {
        for (Thread* thread = all_head; thread != nullptr; thread = thread->m_all_next) {
            if (thread->m_process != &process || thread == current ||
                thread->m_state == ThreadState::kTerminated) {
                continue;
            }
            VALK_ASSERT(thread->m_state != ThreadState::kRunning,
                        "sched: a thread runs that is not the current one");
            const bool ready = thread->m_state == ThreadState::kReady;
            if (ready != (pass == 1)) {
                continue;
            }
            if (thread->m_termination_holds > 0) {
                continue;  // allow_termination() ends it
            }
            if (thread->m_on_timer) {
                remove_timer(thread);
            }
            if (thread->m_waiting_on != nullptr) {
                remove(*thread->m_waiting_on, thread);
                thread->m_waiting_on = nullptr;
            }
            if (ready) {
                remove(run_queue, thread);
            }
            // Its windows close as if it had returned (window_manager.hpp: any context).
            if (exit_hook != nullptr) {
                exit_hook(thread->m_id);
            }
            set_state(*thread, ThreadState::kTerminated);
            bury(thread);
        }
    }
}

proc::Process* detail::current_process() {
    return current != nullptr ? current->m_process : nullptr;
}

void run_idle() {
    VALK_ASSERT(initialized && !started, "sched: run_idle() before init() or twice");
    VALK_ASSERT(current == idle_thread(), "sched: run_idle() outside thread 0");
    set_name(boot_thread, "idle");
    ThreadId reaper = 0;
    reaper_started = spawn("reaper", &run_reaper, nullptr, reaper);
    if (!reaper_started) {
        log::warn("sched: no memory for the reaper thread; ended threads are freed only while "
                  "the CPU is idle");
    }
    started = true;
    for (;;) {
        if (!reaper_started) {
            reap();
        }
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
    // The process's last live thread terminates it (process_manager.cpp).
    set_state(*current, ThreadState::kTerminated);
    bury(current);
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
    set_state(*current, ThreadState::kSleeping);
    add_timer(current, ms);
    schedule();
}

void wait(WaitQueue& queue) {
    VALK_ASSERT(started && current != idle_thread(), "sched: wait() outside a thread");
    VALK_ASSERT(!arch::interrupts_enabled(), "sched: wait() with interrupts on");
    VALK_ASSERT(!irq::in_interrupt(), "sched: wait() in an interrupt handler");
    set_state(*current, ThreadState::kBlocked);
    current->m_waiting_on = &queue;
    push(queue, current);
    schedule();
}

bool wait_for(WaitQueue& queue, uint64_t ms) {
    VALK_ASSERT(started && current != idle_thread(), "sched: wait_for() outside a thread");
    VALK_ASSERT(!arch::interrupts_enabled(), "sched: wait_for() with interrupts on");
    VALK_ASSERT(!irq::in_interrupt(), "sched: wait_for() in an interrupt handler");
    set_state(*current, ThreadState::kBlocked);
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
        set_state(*thread, ThreadState::kReady);
        push(run_queue, thread);
    }
}

void set_exit_hook(ExitHook hook) {
    const arch::InterruptGuard guard;
    exit_hook = hook;
}

void defer_termination() {
    const arch::InterruptGuard guard;
    if (current != nullptr) {
        ++current->m_termination_holds;
    }
}

void allow_termination() {
    {
        const arch::InterruptGuard guard;
        if (current == nullptr) {
            return;
        }
        VALK_ASSERT(current->m_termination_holds > 0, "sched: termination allowed twice");
        if (--current->m_termination_holds > 0 ||
            proc::detail::accepts_threads(*current->m_process)) {
            return;
        }
    }
    // The process began to end meanwhile and left this thread to itself.
    exit_thread();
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
    out.m_process = thread->m_process != nullptr ? thread->m_process->m_pid : 0;
    out.m_user = thread->m_user;
    return true;
}

}  // namespace valk::sched

extern "C" void sched_thread_entry(void* opaque) {
    auto* const thread = static_cast<valk::sched::Thread*>(opaque);
    valk::arch::enable_interrupts();
    thread->m_entry(thread->m_arg);
    valk::sched::exit_thread();
}
