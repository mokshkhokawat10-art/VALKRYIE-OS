#pragma once

// The user-space runtime (ROADMAP 8.5B, ARCHITECTURE.md §9): how an
// application starts and ends.
//
// An application is one C++ source file in userspace/apps/ (flat, embedded in the
// kernel) or userspace/programs/ (ELF, in /bin) that defines
//
//     int main();
//
// and includes user/ulib.hpp. The build links a flat one after crt0
// (userspace/lib/crt0.asm), whose _start the layout (linker/user.ld) puts at
// the program's first byte, user::kCodeBase, where the kernel's flat-program
// loader starts it in ring 3. _start calls valk_runtime_start()
// (userspace/lib/runtime.cpp), which calls main() and passes its return value
// to exit(): returning from main() ends the process with that exit code. An ELF
// program starts in crt0_elf.asm instead, which also keeps its arguments
// (user/arguments.hpp, ROADMAP 9.7.2).
//
// What a program does not get yet: an environment; global constructors (the link
// refuses them, as the kernel's does); heap memory; and, if it is flat,
// arguments and writable globals (its image is mapped read and execute only, so
// linker/user.ld refuses .data and .bss: state lives on the 16 KiB stack). With
// -ffreestanding, main() is an ordinary function here: it must return a value.

#include <stdint.h>

#include "lib/string_view.hpp"

// The application's entry point, defined by the application.
int main();

namespace valk::ulib {

// The exit code of a program that abort() ends. Below 128: the kernel reports
// a program ended by an exception with 128 + its vector.
inline constexpr int32_t kAbortExitCode = 127;

// Prints "<name> (process <pid>): aborted: <reason>" to the console and exits
// with kAbortExitCode. For a broken assumption, not for an expected error.
[[noreturn]] void abort(lib::StringView reason);

// abort(what) unless `condition` holds: an application's checks of what it
// relies on.
inline void require(bool condition, lib::StringView what) {
    if (!condition) {
        abort(what);
    }
}

}  // namespace valk::ulib
