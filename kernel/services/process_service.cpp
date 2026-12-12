// The thread services of include/sys/process.hpp (ROADMAP 5.1, 5.7).

#include <stddef.h>
#include <stdint.h>

#include "interrupts/irq.hpp"
#include "process/scheduler.hpp"
#include "sys/process.hpp"

namespace valk::sys {

namespace {

[[nodiscard]] ThreadState to_sys(sched::ThreadState state) {
    switch (state) {
    case sched::ThreadState::kRunning:
        return ThreadState::kRunning;
    case sched::ThreadState::kReady:
        return ThreadState::kReady;
    case sched::ThreadState::kSleeping:
        return ThreadState::kSleeping;
    case sched::ThreadState::kBlocked:
        return ThreadState::kBlocked;
    case sched::ThreadState::kTerminated:
        break;
    }
    return ThreadState::kTerminated;
}

}  // namespace

ThreadId current_thread() {
    return sched::current_id();
}

void yield() {
    sched::yield();
}

void sleep_ms(uint64_t ms) {
    sched::sleep_ms(ms);
}

Status thread_info(size_t index, ThreadInfo& out) {
    if (!sched::ready()) {
        return Status::kNotReady;
    }
    sched::ThreadInfo info;
    if (!sched::thread_info(index, info)) {
        return Status::kNotFound;
    }
    out.m_id = info.m_id;
    out.m_state = to_sys(info.m_state);
    copy_string(lib::StringView{info.m_name}, out.m_name);
    out.m_cpu_ticks = info.m_cpu_ticks;
    out.m_stack_bytes = info.m_stack_bytes;
    return Status::kOk;
}

}  // namespace valk::sys
