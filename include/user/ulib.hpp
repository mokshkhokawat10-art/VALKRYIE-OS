#pragma once

// The user-space library (ROADMAP 8.5B, ARCHITECTURE.md §9): the header an
// application includes. Namespace valk::ulib; the shared ABI is valk::syscall
// (syscall/abi.hpp), the freestanding utilities valk::lib.
//
//   user/runtime.hpp   entry point (main), abort(), require()
//   user/arguments.hpp argc(), arg(), parse_unsigned()
//   user/console.hpp   write(text), print(), println(), ConsoleBuffer
//   user/unistd.hpp    exit(), getpid(), yield(), uptime_ms(), write(descriptor, ...)
//   user/file.hpp      open(), read(), close(), stat(), FileInfo
//   user/hardware.hpp  device_info(), hardware_info(), field(), the registry's names
//   user/net.hpp       socket(), connect(), listen(), accept(), send(), receive(), resolve(),
//                      ping(), time_us()
//   user/input.hpp     read_line(), read_key(), poll_key()
//   user/process.hpp   spawn(), run(), wait(), try_wait(), terminate(), ExitStatus;
//                      get_process_info(), self_info(), ProcessInfo
//   user/result.hpp    Result<T>, Error, error_name()
//   user/syscall.hpp   raw_syscall(): any call by number

#include "user/arguments.hpp"
#include "user/console.hpp"
#include "user/file.hpp"
#include "user/hardware.hpp"
#include "user/input.hpp"
#include "user/net.hpp"
#include "user/process.hpp"
#include "user/result.hpp"
#include "user/runtime.hpp"
#include "user/syscall.hpp"
#include "user/unistd.hpp"
