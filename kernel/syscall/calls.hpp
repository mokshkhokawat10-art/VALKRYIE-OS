#pragma once

// The system calls' implementations (ROADMAP 8.5A), one per syscall::Number,
// for dispatch.cpp's table. Each gets the request's six arguments and returns
// the call's result or a negative Error (syscall/abi.hpp).

#include <stdint.h>

#include "syscall/abi.hpp"

namespace valk::syscall::calls {

using Arguments = uint64_t[kMaxArguments];

// Returns only with an error: process 0 cannot exit.
[[nodiscard]] int64_t exit(const Arguments& args);
[[nodiscard]] int64_t write(const Arguments& args);
[[nodiscard]] int64_t get_pid(const Arguments& args);
[[nodiscard]] int64_t yield(const Arguments& args);
[[nodiscard]] int64_t uptime(const Arguments& args);
[[nodiscard]] int64_t get_process_info(const Arguments& args);

}  // namespace valk::syscall::calls
