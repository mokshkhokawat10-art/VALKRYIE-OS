#pragma once

// Thread services (ROADMAP 5.1, 5.7). Every service runs as a kernel thread of
// the round-robin scheduler. Since ROADMAP 8.1 each thread belongs to a kernel
// process, and start_program() creates one; processes with their own address
// spaces are P2.

#include <stddef.h>
#include <stdint.h>

#include "sys/types.hpp"

namespace valk::sys {

using ThreadId = uint32_t;

enum class ThreadState : uint8_t {
    kRunning,
    kReady,       // waiting for the CPU
    kSleeping,    // waiting for a time
    kBlocked,     // waiting for an event, such as a key
    kTerminated,  // finished, not yet cleaned up
};

[[nodiscard]] constexpr lib::StringView thread_state_name(ThreadState state) {
    switch (state) {
    case ThreadState::kRunning:
        return "running";
    case ThreadState::kReady:
        return "ready";
    case ThreadState::kSleeping:
        return "sleeping";
    case ThreadState::kBlocked:
        return "blocked";
    case ThreadState::kTerminated:
        return "done";
    }
    return "?";
}

struct ThreadInfo {
    ThreadId m_id = 0;
    ThreadState m_state = ThreadState::kReady;
    char m_name[24] = {};
    uint64_t m_cpu_ticks = 0;    // timer ticks it was running for
    uint64_t m_stack_bytes = 0;  // its kernel stack
};

[[nodiscard]] ThreadId current_thread();

// Lets the other ready threads run first.
void yield();

// Waits at least `ms` milliseconds; other threads run meanwhile.
void sleep_ms(uint64_t ms);

// Thread number `index` (0 first) of all the threads, in creation order.
// kNotFound past the last.
[[nodiscard]] Status thread_info(size_t index, ThreadInfo& out);

// Programs that start_program() can run (ROADMAP 7.1): for now the graphical
// applications in userspace/, each a new process with one kernel thread (8.1).
struct ProgramInfo {
    char m_name[24] = {};
    char m_description[48] = {};
    bool m_graphical = false;  // needs the desktop
};

// Program number `index` (0 first). kNotFound past the last.
[[nodiscard]] Status program_info(size_t index, ProgramInfo& out);

// Starts program `name`; the new thread's id in `out`. kNotFound for no such
// program, kUnsupported for a graphical one without the desktop, kNoMemory
// when no process or thread can be created.
[[nodiscard]] Status start_program(lib::StringView name, ThreadId& out);

}  // namespace valk::sys
