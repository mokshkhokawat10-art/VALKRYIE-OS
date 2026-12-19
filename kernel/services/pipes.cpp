// Pipes (ROADMAP 9.8, pipes.hpp).

#include "pipes.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "process/scheduler.hpp"
#include "sys/types.hpp"

namespace valk::services::pipes {

namespace {

struct Pipe {
    bool m_in_use = false;
    uint32_t m_readers = 0;
    uint32_t m_writers = 0;
    size_t m_head = 0;  // the oldest byte
    size_t m_size = 0;
    sched::WaitQueue m_readable;  // readers waiting for data or the end
    sched::WaitQueue m_writable;  // writers waiting for room or the end
    char m_data[kCapacity] = {};
};

// Static, like the process table: a pipe needs no memory from the heap.
constinit Pipe pipe_table[kMaxPipes] = {};
constinit uint64_t created_count = 0;

[[nodiscard]] Pipe& pipe_at(PipeId pipe) {
    VALK_ASSERT(pipe >= 0 && static_cast<size_t>(pipe) < kMaxPipes &&
                    pipe_table[static_cast<size_t>(pipe)].m_in_use,
                "pipes: no such pipe");
    return pipe_table[static_cast<size_t>(pipe)];
}

// Whether the bytes in the pipe include a '\n'. Interrupts off.
[[nodiscard]] bool has_line(const Pipe& p) {
    for (size_t i = 0; i < p.m_size; ++i) {
        if (p.m_data[(p.m_head + i) % kCapacity] == '\n') {
            return true;
        }
    }
    return false;
}

}  // namespace

PipeId create() {
    const arch::InterruptGuard guard;
    for (size_t i = 0; i < kMaxPipes; ++i) {
        Pipe& p = pipe_table[i];
        if (!p.m_in_use) {
            p.m_in_use = true;
            p.m_readers = 1;
            p.m_writers = 1;
            p.m_head = 0;
            p.m_size = 0;
            ++created_count;
            return static_cast<PipeId>(i);
        }
    }
    return kNoPipe;
}

void add_ref(PipeId pipe, End end) {
    const arch::InterruptGuard guard;
    Pipe& p = pipe_at(pipe);
    ++(end == End::kRead ? p.m_readers : p.m_writers);
}

void release(PipeId pipe, End end) {
    const arch::InterruptGuard guard;
    Pipe& p = pipe_at(pipe);
    uint32_t& count = end == End::kRead ? p.m_readers : p.m_writers;
    VALK_ASSERT(count > 0, "pipes: a reference released twice");
    --count;
    if (count == 0) {
        // The other end sees the change: the end of the data, or no reader.
        sched::wake_all(end == End::kRead ? p.m_writable : p.m_readable);
    }
    if (p.m_readers == 0 && p.m_writers == 0) {
        VALK_ASSERT(p.m_readable.m_head == nullptr && p.m_writable.m_head == nullptr,
                    "pipes: a thread waits on a pipe nobody holds");
        p.m_in_use = false;
    }
}

sys::Status write(PipeId pipe, lib::StringView data, size_t& count) {
    count = 0;
    const arch::InterruptGuard guard;
    Pipe& p = pipe_at(pipe);
    while (count < data.size()) {
        if (p.m_readers == 0) {
            return sys::Status::kBrokenPipe;
        }
        if (p.m_size == kCapacity) {
            sched::wait(p.m_writable);
            continue;
        }
        while (count < data.size() && p.m_size < kCapacity) {
            p.m_data[(p.m_head + p.m_size) % kCapacity] = data[count++];
            ++p.m_size;
        }
        sched::wake_all(p.m_readable);
    }
    return sys::Status::kOk;
}

sys::Status read(PipeId pipe, lib::Span<char> buffer, size_t& count, bool one_line) {
    count = 0;
    if (buffer.empty()) {
        return sys::Status::kOk;
    }
    const arch::InterruptGuard guard;
    Pipe& p = pipe_at(pipe);
    for (;;) {
        const bool ready = one_line ? (has_line(p) || p.m_size >= buffer.size() ||
                                       p.m_size == kCapacity)
                                    : p.m_size > 0;
        if (ready || p.m_writers == 0) {
            break;
        }
        sched::wait(p.m_readable);
    }
    while (count < buffer.size() && p.m_size > 0) {
        const char c = p.m_data[p.m_head];
        p.m_head = (p.m_head + 1) % kCapacity;
        --p.m_size;
        buffer[count++] = c;
        if (one_line && c == '\n') {
            break;
        }
    }
    if (count > 0) {
        sched::wake_all(p.m_writable);
    }
    return sys::Status::kOk;
}

Stats stats() {
    const arch::InterruptGuard guard;
    Stats out;
    for (const Pipe& p : pipe_table) {
        out.m_in_use += p.m_in_use ? 1 : 0;
    }
    out.m_created = created_count;
    return out;
}

}  // namespace valk::services::pipes
