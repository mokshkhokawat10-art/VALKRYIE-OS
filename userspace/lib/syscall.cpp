// The system calls as functions (ROADMAP 8.5B, user/unistd.hpp). Each one is
// raw_syscall() with the call's number and its arguments as the ABI wants them.

#include "user/unistd.hpp"

#include <stddef.h>
#include <stdint.h>

#include "syscall/abi.hpp"
#include "user/result.hpp"
#include "user/syscall.hpp"

namespace valk::ulib {

void exit(int32_t code) {
    // The kernel takes the code from the argument's low 32 bits.
    static_cast<void>(raw_syscall(syscall::Number::kExit, static_cast<uint32_t>(code)));
    // exit() does not return. Were the kernel to return anyway, the program
    // must not run on: UD2 ends it with an invalid-opcode fault.
    __builtin_trap();
}

ProcessId getpid() {
    return static_cast<ProcessId>(raw_syscall(syscall::Number::kGetPid));
}

void yield() {
    static_cast<void>(raw_syscall(syscall::Number::kYield));
}

uint64_t uptime_ms() {
    return static_cast<uint64_t>(raw_syscall(syscall::Number::kUptime));
}

Result<size_t> write(uint64_t channel, const void* buffer, size_t length) {
    const int64_t raw = raw_syscall(syscall::Number::kWrite, channel,
                                    reinterpret_cast<uintptr_t>(buffer), length);
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    return static_cast<size_t>(raw);
}

}  // namespace valk::ulib
