// Program arguments (ROADMAP 9.7.2, user/arguments.hpp), and the start of an ELF
// program in C++. This object has writable data, so only ELF programs can link
// it: linker/user.ld refuses .bss in a flat program, which has no arguments.

#include "user/arguments.hpp"

#include <stddef.h>
#include <stdint.h>

#include "user/runtime.hpp"
#include "user/unistd.hpp"

namespace valk::ulib {

namespace {

// Set once, before main(). The strings are on this program's own stack, above
// everything it pushes, so they stay for as long as it runs.
constinit int g_argc = 0;
constinit const char* const* g_argv = nullptr;

}  // namespace

int argc() {
    return g_argc;
}

const char* arg(int index) {
    return index >= 0 && index < g_argc ? g_argv[index] : nullptr;
}

}  // namespace valk::ulib

// Called by _start (crt0_elf.asm) with what the kernel left on the stack.
extern "C" [[noreturn]] void valk_runtime_start_program(uint64_t argc, const char* const* argv);

extern "C" void valk_runtime_start_program(uint64_t argc, const char* const* argv) {
    valk::ulib::g_argc = static_cast<int>(argc);  // the loader allows 16 at most
    valk::ulib::g_argv = argv;
    valk::ulib::exit(main());
}
