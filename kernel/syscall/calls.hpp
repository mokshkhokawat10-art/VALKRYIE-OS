#pragma once

// The system calls' implementations (ROADMAP 8.5A), one per syscall::Number,
// for dispatch.cpp's table. Each gets the request's six arguments and returns
// the call's result or a negative Error (syscall/abi.hpp).

#include <stdint.h>

#include "lib/string_view.hpp"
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
// write() to kChannelConsole while the standard output is a file or a pipe, and
// read() from kChannelInput while the standard input is (ROADMAP 9.8).
[[nodiscard]] int64_t write_stream(const Arguments& args);
[[nodiscard]] int64_t read_stream(const Arguments& args);

// Directories, pipes and streams (ROADMAP 9.8, directory_calls.cpp).
[[nodiscard]] int64_t change_directory(const Arguments& args);
[[nodiscard]] int64_t current_directory(const Arguments& args);
[[nodiscard]] int64_t read_directory(const Arguments& args);
[[nodiscard]] int64_t make_directory(const Arguments& args);
[[nodiscard]] int64_t remove(const Arguments& args);
[[nodiscard]] int64_t rename(const Arguments& args);
[[nodiscard]] int64_t pipe(const Arguments& args);
[[nodiscard]] int64_t set_stream(const Arguments& args);

// The caller's path at `address`, NUL-terminated, copied into `buffer`: 0, or the
// error for a bad address, an empty path or one that is too long (file_calls.cpp).
[[nodiscard]] int64_t copy_path(uint64_t address, char (&buffer)[kMaxPathLength + 1],
                                lib::StringView& out);

// Programs (ROADMAP 9.7, process_calls.cpp).
[[nodiscard]] int64_t spawn(const Arguments& args);
[[nodiscard]] int64_t wait(const Arguments& args);
[[nodiscard]] int64_t terminate(const Arguments& args);

// The keyboard (ROADMAP 9.7, input_calls.cpp).
[[nodiscard]] int64_t read_key(const Arguments& args);
// read() from kChannelInput.
[[nodiscard]] int64_t read_input(const Arguments& args);

// Hardware (ROADMAP 10.9, hardware_calls.cpp).
[[nodiscard]] int64_t device_info(const Arguments& args);
[[nodiscard]] int64_t hardware_info(const Arguments& args);

// Networking (ROADMAP 12.10, net_calls.cpp).
[[nodiscard]] int64_t socket_open(const Arguments& args);
[[nodiscard]] int64_t socket_bind(const Arguments& args);
[[nodiscard]] int64_t socket_connect(const Arguments& args);
[[nodiscard]] int64_t socket_listen(const Arguments& args);
[[nodiscard]] int64_t socket_accept(const Arguments& args);
[[nodiscard]] int64_t socket_send(const Arguments& args);
[[nodiscard]] int64_t socket_receive(const Arguments& args);
[[nodiscard]] int64_t socket_close(const Arguments& args);
[[nodiscard]] int64_t resolve(const Arguments& args);
[[nodiscard]] int64_t time_us(const Arguments& args);

// A service's error as the ABI's: the one place that decides what a program sees
// (file_calls.cpp).
[[nodiscard]] int64_t error_of(sys::Status status);

}  // namespace valk::syscall::calls
