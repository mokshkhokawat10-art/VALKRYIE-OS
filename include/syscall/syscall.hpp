#pragma once

// The kernel's system-call layer (ROADMAP 8.5A, ARCHITECTURE.md §9).
//
// - dispatch() is the dispatcher: a call number and six arguments in, a
//   result out (syscall/abi.hpp). It knows no registers, entry instruction
//   or interrupt frame, so any entry can use it.
// - init() connects it to ring 3: it takes over the system-call handler of the
//   interrupt dispatcher (INT 0x80, ROADMAP 8.4) and turns on the SYSCALL
//   entry where the CPU has it (interrupts/syscall_entry.hpp). Both entries
//   build the same interrupt frame and reach dispatch() through one adapter,
//   which reads the number and the arguments from the frame and writes the
//   result to its RAX.
// - A call runs in the calling thread, on its kernel stack, with interrupts
//   on, like any kernel code of that thread: it may block or be preempted. It
//   holds no shared kernel state across those points, so ending its process
//   from outside meanwhile leaks nothing (ARCHITECTURE.md §6). The calls on
//   files do, under the VFS lock: there the end waits until the lock is
//   released (ROADMAP 9.6, fs::VfsGuard).
// - Every call acts on the caller's own process only. A user buffer is reached
//   through vmm::copy_from_user() and copy_to_user() alone
//   (memory/user_access.hpp), never through the pointer itself.

#include <stdint.h>

#include "syscall/abi.hpp"

namespace valk::syscall {

// One system call, as it arrived.
struct Request {
    uint64_t m_number = 0;
    uint64_t m_args[kMaxArguments] = {};
};

// Runs `request` for the calling thread: the call's result, or a negative
// Error. kErrorNoSuchCall for a number that is not a Number. exit() does not
// return. Kernel code of a ring-3 thread only, with interrupts on.
[[nodiscard]] int64_t dispatch(const Request& request);

// Installs the system-call handler and sets up SYSCALL where the CPU has it.
// Once, after user::init() and before the first ring-3 thread; with
// interrupts off.
void init();

// True after init().
[[nodiscard]] bool ready();

// System calls since boot, counted as they arrive and by their result.
struct Stats {
    uint64_t m_calls = 0;            // both entries; exit() included
    uint64_t m_syscall_entries = 0;  // of those, through the SYSCALL instruction
    uint64_t m_no_such_call = 0;     // refused with kErrorNoSuchCall
    uint64_t m_bad_address = 0;      // refused with kErrorBadAddress
    uint64_t m_other_errors = 0;     // any other negative result
};

[[nodiscard]] Stats stats();

}  // namespace valk::syscall
