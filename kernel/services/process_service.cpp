// The thread services of include/sys/process.hpp (ROADMAP 5.1, 5.7).

#include <stddef.h>
#include <stdint.h>

#include "gui/window_manager.hpp"
#include "interrupts/irq.hpp"
#include "lib/span.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "services/services.hpp"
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

Status program_info(size_t index, ProgramInfo& out) {
    const lib::Span<const services::Program> programs = services::programs();
    if (index >= programs.size()) {
        return Status::kNotFound;
    }
    const services::Program& program = programs[index];
    copy_string(program.m_name, out.m_name);
    copy_string(program.m_description, out.m_description);
    out.m_graphical = program.m_graphical;
    return Status::kOk;
}

Status start_program(lib::StringView name, ThreadId& out) {
    for (const services::Program& program : services::programs()) {
        if (!(program.m_name == name)) {
            continue;
        }
        if (program.m_graphical && !gfx::wm::ready()) {
            return Status::kUnsupported;
        }
        // A process of its own, a child of the caller's (ROADMAP 8.1).
        proc::ProcessId pid = 0;
        sched::ThreadId id = 0;
        if (program.m_entry == nullptr ||
            proc::spawn(program.m_name, program.m_entry, nullptr, pid, id) != proc::Status::kOk) {
            return Status::kNoMemory;
        }
        out = id;
        return Status::kOk;
    }
    return Status::kNotFound;
}

}  // namespace valk::sys

namespace valk::services {

namespace {

constinit lib::Span<const Program> program_table;

}  // namespace

void register_programs(lib::Span<const Program> programs) {
    program_table = programs;
}

lib::Span<const Program> programs() {
    return program_table;
}

}  // namespace valk::services
