#pragma once

// Ring 3 (ROADMAP 8.4, ARCHITECTURE.md §9): the kernel's side of user-mode
// execution.
//
// - init() installs the handlers of the two entries from ring 3 that the
//   interrupt dispatcher passes on (interrupts/user_entry.hpp). An exception
//   of a program's own is reported and ends its process (ExitReason::kFaulted),
//   with no panic. A system call (INT 0x80) reaches the one call there is so
//   far, exit.
// - spawn_flat() loads a flat binary into a new address space, maps a stack
//   below it, and starts it in ring 3 as a process of its own
//   (proc::spawn_user()). There is no ELF loader yet.
// - start_demos() starts two small programs that show both ends: one that
//   returns from an unknown system call, uses its stack and exits with code
//   55, and one that reads kernel memory and is ended by the page fault.
//
// Ring 3 gets no kernel function: only the system-call gate, which checks the
// call number.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/paging.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "memory/layout.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"

namespace valk::user {

// The system calls through INT intr::kSystemCall: the number in RAX, the
// arguments in RDI, RSI, RDX, R10, R8 and R9, the result in RAX, negative for
// an error (ARCHITECTURE.md §9). Every other register comes back unchanged.
enum class SystemCall : uint64_t {
    kExit = 0,  // exit(code: RDI, low 32 bits): ends the process; does not return
};

// RAX after a system call with a number that is not a SystemCall.
inline constexpr int64_t kErrorNoSuchCall = -1;

// A flat program's address space: its code from kCodeBase, then nothing up to
// its stack, kStackSize bytes below kStackTop, then one unmapped page below
// mm::kUserEnd. An overflow of the stack, or a stray access, hits an unmapped
// page and ends the program.
inline constexpr uint64_t kCodeBase = mm::kUserBase;
inline constexpr uint64_t kMaxCodeSize = 64 * 1024;
inline constexpr uint64_t kStackTop = mm::kUserEnd - arch::kPageSize;
inline constexpr uint64_t kStackSize = 16 * 1024;

static_assert(kCodeBase % arch::kPageSize == 0 && kStackTop % arch::kPageSize == 0 &&
                  kStackSize % arch::kPageSize == 0,
              "a flat program's regions are whole pages");
static_assert(kCodeBase + kMaxCodeSize <= kStackTop - kStackSize, "code and stack overlap");

// A flat binary: machine code for 64-bit mode that expects to be loaded at
// kCodeBase and starts at kCodeBase + m_entry. Its pages are mapped user,
// read and execute, never writable; its stack user, read and write, never
// executable.
struct FlatProgram {
    lib::StringView m_name;
    lib::Span<const uint8_t> m_code;
    uint64_t m_entry = 0;  // offset of the first instruction in m_code
};

// Installs the ring-3 handlers. Once, after idt::init() and before the first
// ring-3 thread; with interrupts off.
void init();

// True after init().
[[nodiscard]] bool ready();

// A new process `program.m_name` running `program` in ring 3, a child of the
// calling thread's process. kBadUserContext for an empty or too large program
// or an entry outside it; kNoMemory when its pages or its process cannot be
// had; otherwise as proc::spawn_user(). After sched::init().
[[nodiscard]] proc::Status spawn_flat(const FlatProgram& program, proc::ProcessId& pid,
                                      sched::ThreadId& thread,
                                      const proc::SpawnOptions& options = {});

// Starts the demonstration programs ("ring3demo" on the kernel command line).
// Their outcome is in the kernel log. After init() and sched::init().
void start_demos();

}  // namespace valk::user
