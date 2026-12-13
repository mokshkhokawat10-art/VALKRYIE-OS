#pragma once

// The user-space system-call layer (ROADMAP 8.5B, ARCHITECTURE.md §9): the one
// way a ring-3 program enters the kernel. Applications use the typed wrappers
// (user/unistd.hpp, user/process.hpp, user/console.hpp); this header is their
// base, and the place for a call that has no wrapper yet.
//
// The ABI is the kernel's own, syscall/abi.hpp, shared unchanged: call
// numbers, error results, the console channel and ProcessRecord. There is no
// second one. valk_syscall() (userspace/lib/syscall_entry.asm) moves its
// arguments from the C calling convention's registers to the ABI's and
// executes SYSCALL:
//
//   valk_syscall(number, a1,  a2,  a3,  a4,  a5,  a6)
//   C call       RDI     RSI  RDX  RCX  R8   R9   [RSP+8]
//   SYSCALL      RAX     RDI  RSI  RDX  R10  R8   R9      result in RAX
//
// SYSCALL overwrites RCX and R11, which the C convention lets a call clobber,
// and the kernel returns every other register unchanged, so the registers a
// caller keeps (RBX, RBP, R12-R15) need no saving. Being a call to a function
// the compiler cannot see, it also makes the compiler assume that memory has
// changed, which get_process_info() relies on.

#include <stdint.h>

#include "syscall/abi.hpp"

extern "C" int64_t valk_syscall(uint64_t number, uint64_t a1, uint64_t a2, uint64_t a3,
                                uint64_t a4, uint64_t a5, uint64_t a6);

namespace valk::ulib {

// A system call by number, with up to six arguments; the kernel's raw result:
// 0 or more is the call's value, a negative value a syscall::kError* code
// (to_result() in user/result.hpp makes it a Result).
[[nodiscard]] inline int64_t raw_syscall(syscall::Number number, uint64_t a1 = 0, uint64_t a2 = 0,
                                         uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0,
                                         uint64_t a6 = 0) {
    return valk_syscall(static_cast<uint64_t>(number), a1, a2, a3, a4, a5, a6);
}

// The same with a plain number, which need not be a call the kernel knows:
// for those it returns syscall::kErrorNoSuchCall.
[[nodiscard]] inline int64_t raw_syscall(uint64_t number, uint64_t a1 = 0, uint64_t a2 = 0,
                                         uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0,
                                         uint64_t a6 = 0) {
    return valk_syscall(number, a1, a2, a3, a4, a5, a6);
}

}  // namespace valk::ulib
