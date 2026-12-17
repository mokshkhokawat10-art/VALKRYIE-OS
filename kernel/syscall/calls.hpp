#pragma once

// The system calls' implementations (ROADMAP 8.5A), one per syscall::Number,
// for dispatch.cpp's table. Each gets the request's six arguments and returns
// the call's result or a negative Error (syscall/abi.hpp).

#include <stdint.h>

#include "sys/types.hpp"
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

// Files (ROADMAP 9.6, file_calls.cpp).
[[nodiscard]] int64_t open(const Arguments& args);
[[nodiscard]] int64_t read(const Arguments& args);
[[nodiscard]] int64_t close(const Arguments& args);
[[nodiscard]] int64_t stat(const Arguments& args);
// write() to a descriptor other than the console's.
[[nodiscard]] int64_t write_file(const Arguments& args);

// Programs (ROADMAP 9.7, process_calls.cpp).
[[nodiscard]] int64_t spawn(const Arguments& args);
[[nodiscard]] int64_t wait(const Arguments& args);
[[nodiscard]] int64_t terminate(const Arguments& args);

// The keyboard (ROADMAP 9.7, input_calls.cpp).
[[nodiscard]] int64_t read_key(const Arguments& args);
// read() from kChannelInput.
[[nodiscard]] int64_t read_input(const Arguments& args);

// A service's error as the ABI's: the one place that decides what a program sees
// (file_calls.cpp).
[[nodiscard]] int64_t error_of(sys::Status status);

}  // namespace valk::syscall::calls
