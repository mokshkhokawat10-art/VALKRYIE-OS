#include "process/process_manager.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "core/panic.hpp"
#include "arch/x86/paging.hpp"
#include "interrupts/irq.hpp"
#include "memory/address_space.hpp"
#include "memory/vmm.hpp"
#include "process_control_block.hpp"
#include "time/timer.hpp"

namespace valk::proc {

namespace {

// The process table. Slot 0 is process 0 for good; a freed slot is reset to
// Process{} and taken again by the next spawn(). Static, so that creating a
// process never depends on the heap for its control block.
constinit Process table[kMaxProcesses];
constinit ProcessId next_pid = kKernelPid + 1;
constinit uint64_t created_count = 0;
constinit uint64_t released_count = 0;
constinit uint64_t exit_count = 0;
constinit uint64_t termination_count = 0;
constinit uint64_t fault_count = 0;
constinit EndHook end_hook = nullptr;
constinit StartHook start_hook = nullptr;
// The foreground chain (ROADMAP 9.7.3), the keyboard's owner last. Each PID is in
// the table, so there is room for all of them.
constinit ProcessId foreground_chain[kMaxProcesses] = {};
constinit size_t foreground_depth = 0;
constinit bool initialized = false;

void set_name(Process& process, lib::StringView name) {
    const size_t count = name.size() < kMaxProcessName ? name.size() : kMaxProcessName;
    for (size_t i = 0; i < count; ++i) {
        process.m_name[i] = name[i];
    }
    process.m_name[count] = '\0';
}

[[nodiscard]] Process* find_slot(ProcessId pid) {
    for (Process& process : table) {
        if (process.m_in_use && process.m_pid == pid) {
            return &process;
        }
    }
    return nullptr;
}

[[nodiscard]] Process* free_slot() {
    for (Process& process : table) {
        if (!process.m_in_use) {
            return &process;
        }
    }
    return nullptr;
}

[[nodiscard]] size_t used_slots() {
    size_t count = 0;
    for (const Process& process : table) {
        count += process.m_in_use ? 1 : 0;
    }
    return count;
}

[[nodiscard]] ProcessId foreground() {
    return foreground_depth == 0 ? kKernelPid : foreground_chain[foreground_depth - 1];
}

// Whether `parent` may start a program in the foreground: the one that has the
// keyboard may hand it on. With an empty chain that is the shell; a ring-3
// program is in the background then. Interrupts off.
[[nodiscard]] bool may_start_foreground(const Process& parent) {
    return foreground_depth == 0 ? parent.m_user_threads == 0 : foreground() == parent.m_pid;
}

// Process `pid` has ended or never ran: it and the programs above it leave the
// chain. Nothing happens if it is not in it. Interrupts off.
void leave_foreground(ProcessId pid) {
    for (size_t i = 0; i < foreground_depth; ++i) {
        if (foreground_chain[i] == pid) {
            foreground_depth = i;
            return;
        }
    }
}

// Whether `process` is `root` or was started by it, directly or not. Interrupts off.
[[nodiscard]] bool is_in_tree(const Process& process, ProcessId root) {
    const Process* at = &process;
    while (at != nullptr && at->m_pid != kKernelPid) {
        if (at->m_pid == root) {
            return true;
        }
        at = find_slot(at->m_parent);
    }
    return false;
}

// A PID that no process in the table has, counting up from 1. PIDs are not
// reused until the counter wraps (past 0, the kernel's, and kAnyChild), so a
// stale PID does not name a newer process. At most kMaxProcesses PIDs are
// taken: this ends.
[[nodiscard]] ProcessId allocate_pid() {
    for (;;) {
        const ProcessId pid = next_pid++;
        if (pid != kKernelPid && pid != kAnyChild && find_slot(pid) == nullptr) {
            return pid;
        }
    }
}

// The process's state from its threads' states.
[[nodiscard]] constexpr ProcessState state_from(const ThreadCounts& threads) {
    if (threads.m_running > 0) {
        return ProcessState::kRunning;
    }
    if (threads.m_ready > 0) {
        return ProcessState::kReady;
    }
    if (threads.m_waiting > 0) {
        return ProcessState::kBlocked;
    }
    return ProcessState::kTerminated;
}

// Every change of a process's state goes through here.
void set_state(Process& process, ProcessState state) {
    if (state == process.m_state) {
        return;
    }
    if (!is_valid_transition(process.m_state, state)) {
        log::error("proc: process %u \"%s\": %s -> %s", process.m_pid, process.m_name,
                   state_name(process.m_state), state_name(state));
        core::panic("proc: invalid process state transition");
    }
    process.m_state = state;
    if (state == ProcessState::kTerminated) {
        process.m_exit_tick = timer::ticks();
        if (process.m_exit_reason == ExitReason::kNone) {
            process.m_exit_reason = ExitReason::kReturned;  // exit code 0
        }
    }
}

// The start of exit() and terminate(): the first call sets the reason and the
// exit code, and from then on no thread may join the process. Interrupts off.
void begin_exit(Process& process, ExitReason reason, int32_t exit_code) {
    if (process.m_exiting) {
        return;
    }
    process.m_exiting = true;
    process.m_exit_reason = reason;
    process.m_exit_code = exit_code;
}

// The counter in `threads` that a thread in `state` counts in.
[[nodiscard]] uint32_t& counter(ThreadCounts& threads, sched::ThreadState state) {
    switch (state) {
    case sched::ThreadState::kRunning:
        return threads.m_running;
    case sched::ThreadState::kReady:
        return threads.m_ready;
    case sched::ThreadState::kSleeping:
    case sched::ThreadState::kBlocked:
        return threads.m_waiting;
    case sched::ThreadState::kTerminated:
        break;
    }
    return threads.m_ended;
}

// Frees the slot of a process without threads, a zombie or a process whose
// first thread could not be created, and destroys its address space. That
// space is not loaded: none of its threads is left to run on it, and the
// caller (the reaper, a parent in wait() or collect(), spawn()) runs on
// its own. Shared kernel mappings are not touched: destroy() frees only the
// user half, and only the frames the space owns: a program's image (at most
// exec::kMaxImagePages pages), its stack and their page tables. It runs with
// interrupts off.
void release(Process& process) {
    VALK_ASSERT(process.m_pid != kKernelPid, "proc: process 0 cannot be released");
    VALK_ASSERT(process.m_threads.total() == 0, "proc: a process released with threads");
    Process* const parent = find_slot(process.m_parent);
    VALK_ASSERT(parent != nullptr && parent->m_children > 0, "proc: parent links out of step");
    --parent->m_children;
    if (process.m_parent_collects) {
        // A parent's wait(kAnyChild) may be waiting for this one: let it look again.
        sched::wake_all(parent->m_child_waiters);
    }
    leave_foreground(process.m_pid);  // if it never ran: otherwise make_zombie() did it
    vmm::AddressSpace::destroy(process.m_address_space);
    process = Process{};
    ++released_count;
}

// Ends a process as exit() and terminate() do: from now on no thread joins it,
// and every thread of it but the calling one ends where it stopped.
// Interrupts off.
void end_process(Process& process, ExitReason reason, int32_t exit_code) {
    begin_exit(process, reason, exit_code);
    sched::detail::end_threads_of(process);
}

// A terminated process whose threads are all freed. Its children pass to
// kOrphanParent, which never collects, so those already zombies go now. So do
// those still kCreated: spawn() was creating them in one of its threads,
// which another process ended before their first thread started, so nothing
// would ever finish or free them. A parent that collects it is woken;
// otherwise its slot goes at once.
void make_zombie(Process& process) {
    leave_foreground(process.m_pid);  // before the hook and the parent look
    if (end_hook != nullptr) {
        end_hook(process.m_pid);  // nothing of it runs any more
    }
    set_state(process, ProcessState::kZombie);
    Process* const adopter = find_slot(kOrphanParent);
    VALK_ASSERT(adopter != nullptr, "proc: no process to adopt orphans");
    for (Process& child : table) {
        if (!child.m_in_use || &child == &process || child.m_parent != process.m_pid) {
            continue;
        }
        child.m_parent = kOrphanParent;
        child.m_parent_collects = false;
        --process.m_children;
        ++adopter->m_children;
        if (child.m_state == ProcessState::kCreated) {
            child.m_exit_reason = ExitReason::kCreationFailed;
            set_state(child, ProcessState::kTerminated);
            if (end_hook != nullptr) {
                end_hook(child.m_pid);
            }
            release(child);
        } else if (child.m_state == ProcessState::kZombie) {
            release(child);
        }
    }
    if (process.m_parent_collects) {
        Process* const parent = find_slot(process.m_parent);
        VALK_ASSERT(parent != nullptr, "proc: a zombie without its parent");
        sched::wake_all(parent->m_child_waiters);
    } else {
        release(process);
    }
}

// The child that wait() or collect() asks for: `pid`, or with kAnyChild the
// first zombie among the collectable children of `parent`. kOk with `out` set
// if it is a zombie; kStillRunning if it is not yet. Interrupts off.
[[nodiscard]] Status find_collectable(const Process& parent, ProcessId pid, Process*& out) {
    if (pid != kAnyChild) {
        Process* const child = pid == kKernelPid ? nullptr : find_slot(pid);
        if (child == nullptr) {
            return Status::kNotFound;
        }
        if (child->m_parent != parent.m_pid || child == &parent) {
            return Status::kNotChild;
        }
        if (!child->m_parent_collects) {
            return Status::kNotCollected;
        }
        if (child->m_state != ProcessState::kZombie) {
            return Status::kStillRunning;
        }
        out = child;
        return Status::kOk;
    }
    bool running = false;
    for (Process& child : table) {
        if (!child.m_in_use || &child == &parent || child.m_parent != parent.m_pid ||
            !child.m_parent_collects) {
            continue;
        }
        if (child.m_state == ProcessState::kZombie) {
            out = &child;
            return Status::kOk;
        }
        running = true;
    }
    return running ? Status::kStillRunning : Status::kNotFound;
}

// Takes a zombie's exit status and frees its slot. Interrupts off.
void take_exit_status(Process& zombie, ExitInfo& out) {
    out.m_pid = zombie.m_pid;
    for (size_t i = 0; i <= kMaxProcessName; ++i) {
        out.m_name[i] = zombie.m_name[i];
    }
    out.m_reason = zombie.m_exit_reason;
    out.m_exit_code = zombie.m_exit_code;
    out.m_fault = zombie.m_fault;
    out.m_cpu_ticks = zombie.m_cpu_ticks;
    out.m_created_tick = zombie.m_created_tick;
    out.m_exit_tick = zombie.m_exit_tick;
    release(zombie);
}

void copy_info(const Process& process, ProcessInfo& out) {
    out.m_pid = process.m_pid;
    out.m_parent = process.m_parent;
    for (size_t i = 0; i <= kMaxProcessName; ++i) {
        out.m_name[i] = process.m_name[i];
    }
    out.m_state = process.m_state;
    out.m_priority = process.m_priority;
    out.m_threads = process.m_threads.total();
    out.m_children = process.m_children;
    out.m_main_thread = process.m_main_thread;
    out.m_cpu_ticks = process.m_cpu_ticks;
    out.m_created_tick = process.m_created_tick;
    out.m_creator_thread = process.m_creator;
    out.m_parent_collects = process.m_parent_collects;
    out.m_quiet_exit = process.m_quiet_exit;
    out.m_exiting = process.m_exiting;
    out.m_exit_reason = process.m_exit_reason;
    out.m_exit_code = process.m_exit_code;
    out.m_exit_tick = process.m_exit_tick;
    out.m_fault = process.m_fault;
    out.m_user_threads = process.m_user_threads;
    out.m_memory = process.m_memory;
    if (const vmm::AddressSpace* const space = process.m_address_space; space != nullptr) {
        const vmm::AddressSpace::Usage usage = space->usage();
        out.m_page_table_root = space->root();
        out.m_memory.m_user_bytes = usage.m_user_pages * arch::kPageSize;
        // The kernel's tables belong to no process.
        out.m_memory.m_page_table_bytes =
            space->is_kernel() ? 0 : usage.m_table_pages * arch::kPageSize;
    }
}

}  // namespace

namespace detail {

Process& kernel_process() {
    VALK_ASSERT(initialized, "proc: kernel_process() before init()");
    return table[0];
}

void attach_thread(Process& process, sched::ThreadId id, sched::ThreadState state,
                   uint64_t stack_bytes, uint64_t control_bytes, bool user) {
    VALK_ASSERT(process.m_in_use, "proc: a thread attached to a free slot");
    VALK_ASSERT(process.m_state != ProcessState::kTerminated &&
                    process.m_state != ProcessState::kZombie,
                "proc: a thread attached to an ended process");
    VALK_ASSERT(state != sched::ThreadState::kTerminated, "proc: an ended thread attached");
    if (process.m_state == ProcessState::kCreated) {
        process.m_main_thread = id;
    }
    ++counter(process.m_threads, state);
    process.m_memory.m_kernel_stack_bytes += stack_bytes;
    process.m_memory.m_control_block_bytes += control_bytes;
    if (user) {
        ++process.m_user_threads;
    }
    set_state(process, state_from(process.m_threads));
}

void thread_state_changed(Process& process, sched::ThreadState from, sched::ThreadState to) {
    uint32_t& previous = counter(process.m_threads, from);
    VALK_ASSERT(previous > 0, "proc: thread counts out of step");
    --previous;
    ++counter(process.m_threads, to);
    set_state(process, state_from(process.m_threads));
}

void release_thread(Process& process, uint64_t stack_bytes, uint64_t control_bytes, bool user) {
    const arch::InterruptGuard guard;
    VALK_ASSERT(process.m_threads.m_ended > 0, "proc: a thread released that has not ended");
    --process.m_threads.m_ended;
    process.m_memory.m_kernel_stack_bytes -= stack_bytes;
    process.m_memory.m_control_block_bytes -= control_bytes;
    if (user) {
        VALK_ASSERT(process.m_user_threads > 0, "proc: user thread counts out of step");
        --process.m_user_threads;
    }
    if (process.m_threads.total() == 0) {
        make_zombie(process);
    }
}

bool accepts_threads(const Process& process) {
    return process.m_in_use && !process.m_exiting &&
           process.m_state != ProcessState::kTerminated && process.m_state != ProcessState::kZombie;
}

}  // namespace detail

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kTableFull:
        return "too many processes";
    case Status::kNoMemory:
        return "no memory for its address space or thread";
    case Status::kNotFound:
        return "no such process";
    case Status::kNotChild:
        return "not a child of this process";
    case Status::kStillRunning:
        return "still running";
    case Status::kNotCollected:
        return "not created to be collected";
    case Status::kNotPermitted:
        return "process 0 never ends";
    case Status::kEnding:
        return "terminated before its first thread started";
    case Status::kNotForeground:
        return "its parent does not have the keyboard";
    case Status::kBadUserContext:
        return "user entry or stack not valid for ring 3";
    }
    return "?";
}

void init() {
    VALK_ASSERT(!initialized, "proc: init() called twice");
    VALK_ASSERT(!arch::interrupts_enabled(), "proc: init() with interrupts on");
    VALK_ASSERT(vmm::ready(), "proc: init() before vmm::init()");
    VALK_ASSERT(timer::ready(), "proc: init() before timer::init()");
    Process& kernel = table[0];
    kernel.m_in_use = true;
    kernel.m_pid = kKernelPid;
    kernel.m_parent = kKernelPid;
    set_name(kernel, "kernel");
    kernel.m_priority = Priority::kSystem;
    kernel.m_address_space = &vmm::AddressSpace::kernel();
    kernel.m_created_tick = timer::ticks();
    created_count = 1;
    initialized = true;
}

bool ready() {
    return initialized;
}

namespace {

// What the first thread of a new process runs: a kernel entry function, or a
// ring-3 context (ROADMAP 8.4).
struct FirstThread {
    sched::ThreadEntry m_entry = nullptr;
    void* m_arg = nullptr;
    const user::UserContext* m_user = nullptr;  // set: a ring-3 thread
};

// spawn() and spawn_user() once the address space exists. `space` belongs to
// the new process whatever happens: destroyed on failure.
[[nodiscard]] Status spawn_on(lib::StringView name, vmm::AddressSpace* space,
                              const FirstThread& first, ProcessId& pid, sched::ThreadId& thread,
                              const SpawnOptions& options) {
    const bool user = first.m_user != nullptr;
    VALK_ASSERT(user || !options.m_foreground, "proc: only ring-3 programs take the keyboard");
    Process* process = nullptr;
    ProcessId new_pid = 0;
    Status refused = Status::kTableFull;
    {
        const arch::InterruptGuard guard;
        Process* const parent = sched::detail::current_process();
        VALK_ASSERT(parent != nullptr, "proc: spawn() from a thread without a process");
        if (parent->m_exiting) {
            // Its thread runs on only to finish this call (sched::TerminationHold):
            // a child would outlive the Ctrl+C meant for both.
            refused = Status::kEnding;
        } else if (options.m_foreground && !may_start_foreground(*parent)) {
            refused = Status::kNotForeground;
        } else if (!user || used_slots() < kMaxProcesses - kReservedProcesses) {
            process = free_slot();
        }
        if (process != nullptr) {
            new_pid = allocate_pid();
            process->m_in_use = true;
            process->m_pid = new_pid;
            process->m_parent = parent->m_pid;
            ++parent->m_children;
            set_name(*process, name);
            process->m_priority = options.m_priority;
            process->m_parent_collects = options.m_parent_collects;
            process->m_quiet_exit = options.m_quiet_exit;
            process->m_address_space = space;
            process->m_created_tick = timer::ticks();
            process->m_creator = sched::current_id();
            ++created_count;
            if (start_hook != nullptr) {
                start_hook(parent->m_pid, new_pid);
            }
            if (options.m_foreground) {
                // Before its thread exists: it cannot read a key too early.
                foreground_chain[foreground_depth++] = new_pid;
            }
        }
    }
    if (process == nullptr) {
        vmm::AddressSpace::destroy(space);  // never loaded
        return refused;
    }
    // Outside the guard: the thread's stack and control block come from the
    // PMM and the heap. The slot cannot go meanwhile: wait() and collect() free
    // only zombies, and the reaper frees a slot in kCreated only once the
    // process of the thread running this, its parent, has no thread left.
    // terminate() may mark it as ending: then spawn_in() refuses the thread.
    sched::ThreadId id = 0;
    const bool started =
        user
            ? sched::detail::spawn_user_in(*process, name, user::to_frame(*first.m_user), id)
            : sched::detail::spawn_in(*process, name, first.m_entry, first.m_arg, id);
    if (!started) {
        const arch::InterruptGuard guard;
        const bool ending = process->m_exiting;
        if (!ending) {
            process->m_exit_reason = ExitReason::kCreationFailed;
        }
        set_state(*process, ProcessState::kTerminated);
        if (end_hook != nullptr) {
            end_hook(new_pid);  // what the start hook gave it
        }
        release(*process);
        return ending ? Status::kEnding : Status::kNoMemory;
    }
    // The new thread may have run, and even ended, by now: report what was
    // created, not what the slot holds.
    pid = new_pid;
    thread = id;
    return Status::kOk;
}

}  // namespace

Status spawn(lib::StringView name, sched::ThreadEntry entry, void* arg, ProcessId& pid,
             sched::ThreadId& thread, const SpawnOptions& options) {
    VALK_ASSERT(initialized && sched::ready(), "proc: spawn() before proc::init() or sched::init()");
    VALK_ASSERT(entry != nullptr, "proc: spawn() without an entry function");
    VALK_ASSERT(!irq::in_interrupt(), "proc: spawn() in an interrupt handler");
    // The address space first, outside the guard: its PML4 comes from the PMM
    // and its control block from the heap.
    vmm::AddressSpace* space = nullptr;
    if (vmm::AddressSpace::create(space) != vmm::Status::kOk) {
        return Status::kNoMemory;
    }
    return spawn_on(name, space, FirstThread{entry, arg, nullptr}, pid, thread, options);
}

Status spawn_user(lib::StringView name, vmm::AddressSpace* space, const user::UserContext& context,
                  ProcessId& pid, sched::ThreadId& thread, const SpawnOptions& options) {
    VALK_ASSERT(initialized && sched::ready(),
                "proc: spawn_user() before proc::init() or sched::init()");
    VALK_ASSERT(!irq::in_interrupt(), "proc: spawn_user() in an interrupt handler");
    VALK_ASSERT(space != nullptr && !space->is_kernel(),
                "proc: spawn_user() without a private address space");
    VALK_ASSERT(!space->is_active(), "proc: spawn_user() on a loaded address space");
    // The one check before anything enters ring 3: the context and the pages
    // its first instruction and its stack need.
    if (!user::is_valid_context(context) || !user::entry_is_mapped(*space, context)) {
        vmm::AddressSpace::destroy(space);
        return Status::kBadUserContext;
    }
    return spawn_on(name, space, FirstThread{nullptr, nullptr, &context}, pid, thread, options);
}

ProcessId current_pid() {
    const Process* const process = sched::detail::current_process();
    return process != nullptr ? process->m_pid : kKernelPid;
}

vmm::AddressSpace& current_address_space() {
    const Process* const process = sched::detail::current_process();
    return process != nullptr ? *process->m_address_space : vmm::AddressSpace::kernel();
}

bool find(ProcessId pid, ProcessInfo& out) {
    const arch::InterruptGuard guard;
    const Process* const process = find_slot(pid);
    if (process == nullptr) {
        return false;
    }
    copy_info(*process, out);
    return true;
}

bool process_info(size_t index, ProcessInfo& out) {
    const arch::InterruptGuard guard;
    size_t seen = 0;
    for (const Process& process : table) {
        if (!process.m_in_use) {
            continue;
        }
        if (seen == index) {
            copy_info(process, out);
            return true;
        }
        ++seen;
    }
    return false;
}

Status set_priority(ProcessId pid, Priority priority) {
    const arch::InterruptGuard guard;
    Process* const process = find_slot(pid);
    if (process == nullptr) {
        return Status::kNotFound;
    }
    process->m_priority = priority;
    return Status::kOk;
}

void exit(int32_t exit_code) {
    VALK_ASSERT(!irq::in_interrupt(), "proc: exit() in an interrupt handler");
    VALK_ASSERT(initialized && sched::running(), "proc: exit() before the scheduler runs");
    // Off until this thread is switched out for good: its process must not be
    // seen half-ended.
    arch::disable_interrupts();
    Process* const process = sched::detail::current_process();
    VALK_ASSERT(process != nullptr && process->m_pid != kKernelPid, "proc: process 0 cannot exit");
    end_process(*process, ExitReason::kExited, exit_code);
    ++exit_count;
    // The last live thread: ending it terminates the process (release_thread()
    // then frees it from the reaper).
    sched::exit_thread();
}

void detail::exit_on_fault(const FaultInfo& fault) {
    VALK_ASSERT(initialized && sched::running(), "proc: a user fault before the scheduler runs");
    arch::disable_interrupts();
    Process* const process = sched::detail::current_process();
    VALK_ASSERT(process != nullptr && process->m_pid != kKernelPid,
                "proc: a user fault in process 0");
    // The thread runs, so its process is not ending yet (one CPU): this is the
    // first exit, whose reason and fault stay.
    process->m_fault = fault;
    end_process(*process, ExitReason::kFaulted, fault_exit_code(fault.m_vector));
    ++fault_count;
    sched::exit_thread();
}

Status terminate(ProcessId pid, int32_t exit_code) {
    VALK_ASSERT(!irq::in_interrupt(), "proc: terminate() in an interrupt handler");
    VALK_ASSERT(initialized && sched::ready(), "proc: terminate() before proc::init()");
    if (pid == kKernelPid) {
        return Status::kNotPermitted;
    }
    {
        const arch::InterruptGuard guard;
        Process* const process = find_slot(pid);
        if (process == nullptr) {
            return Status::kNotFound;
        }
        if (process != sched::detail::current_process()) {
            // None of its threads runs: one CPU, and the caller is not one of them.
            if (detail::accepts_threads(*process)) {
                end_process(*process, ExitReason::kTerminated, exit_code);
                ++termination_count;
            }
            return Status::kOk;  // ending or ended already
        }
    }
    exit(exit_code);  // the caller's own process
}

Status terminate_tree(ProcessId pid, int32_t exit_code) {
    const arch::InterruptGuard guard;
    if (pid == kKernelPid || is_in_tree(*sched::detail::current_process(), pid)) {
        return Status::kNotPermitted;
    }
    if (find_slot(pid) == nullptr) {
        return Status::kNotFound;
    }
    // The links between parents and children stay as they are meanwhile: only the
    // reaper changes them, when the ended threads are freed.
    for (const Process& process : table) {
        if (process.m_in_use && is_in_tree(process, pid)) {
            static_cast<void>(terminate(process.m_pid, exit_code));
        }
    }
    return Status::kOk;
}

Status wait(ProcessId pid, ExitInfo& out) {
    VALK_ASSERT(!irq::in_interrupt(), "proc: wait() in an interrupt handler");
    VALK_ASSERT(initialized && sched::running(), "proc: wait() before the scheduler runs");
    const arch::InterruptGuard guard;
    // The caller's process stays while the caller runs.
    Process* const self = sched::detail::current_process();
    for (;;) {
        Process* child = nullptr;
        const Status status = find_collectable(*self, pid, child);
        if (status == Status::kOk) {
            take_exit_status(*child, out);
            return Status::kOk;
        }
        if (status != Status::kStillRunning) {
            return status;
        }
        // With interrupts off since the check, so no child's end goes unseen.
        // make_zombie() and release() wake it; it looks again, as another
        // thread of this process may have taken the child.
        sched::wait(self->m_child_waiters);
    }
}

Status collect(ProcessId pid, ExitInfo& out) {
    VALK_ASSERT(!irq::in_interrupt(), "proc: collect() in an interrupt handler");
    VALK_ASSERT(initialized && sched::ready(), "proc: collect() before proc::init()");
    const arch::InterruptGuard guard;
    Process* child = nullptr;
    const Status status = find_collectable(*sched::detail::current_process(), pid, child);
    if (status == Status::kOk) {
        take_exit_status(*child, out);
    }
    return status;
}

ProcessId foreground_pid() {
    const arch::InterruptGuard guard;
    return foreground();
}

void set_end_hook(EndHook hook) {
    const arch::InterruptGuard guard;
    end_hook = hook;
}

void set_start_hook(StartHook hook) {
    const arch::InterruptGuard guard;
    start_hook = hook;
}

Stats stats() {
    const arch::InterruptGuard guard;
    Stats out;
    for (const Process& process : table) {
        if (process.m_in_use) {
            ++out.m_processes;
            if (process.m_state == ProcessState::kZombie) {
                ++out.m_zombies;
            }
        }
    }
    out.m_created = created_count;
    out.m_released = released_count;
    out.m_exits = exit_count;
    out.m_terminations = termination_count;
    out.m_faults = fault_count;
    return out;
}

}  // namespace valk::proc
