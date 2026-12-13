#pragma once

// The user-space library demonstration (ROADMAP 8.5B, ARCHITECTURE.md §9).
// With "userlibdemo" on the kernel command line, kmain starts the "app-demo"
// process. Its thread runs the ring-3 applications built against the library
// (userspace/apps/, in the kernel image: process/user_apps.hpp) one after
// another, each a child process of its own, and logs how each one ended
// against how it should, then the system calls they made. The applications'
// own output reaches the console through their write() calls.

#include <stdint.h>

namespace valk::syscall {

// How long one application may run before the runner terminates it.
inline constexpr uint64_t kAppDemoTimeoutMs = 5000;

// Starts the "app-demo" process. After user::init(), syscall::init() and
// sched::init().
void start_app_demos();

}  // namespace valk::syscall
