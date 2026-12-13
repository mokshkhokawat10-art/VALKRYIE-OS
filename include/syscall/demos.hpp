#pragma once

// The system-call demonstrations (ROADMAP 8.5A): eight ring-3 programs
// (userspace/ring3/syscall_demos.asm) that use every call through SYSCALL and
// INT 0x80, unknown numbers and buffers that ring 3 may not use.
//
// start_demos() starts the "syscall-demo" process, a kernel thread that runs
// the programs one after another, each a process of its own and a child of
// it. It waits for each to end (at most kDemoTimeoutMs, then terminates it),
// checks how it ended against what the program is meant to do, and logs one
// line per program, a summary and the system-call counters (stats()). A
// program that fails or faults ends only its own process; the next one runs.

#include <stdint.h>

namespace valk::syscall {

// How long one program may run before the runner terminates it.
inline constexpr uint64_t kDemoTimeoutMs = 5000;

// Starts the runner ("syscalldemo" on the kernel command line). After
// init() and sched::init(); from thread 0 before sched::run_idle(), or any
// kernel thread.
void start_demos();

}  // namespace valk::syscall
