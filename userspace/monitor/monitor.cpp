// The System Monitor (ROADMAP 6.7): a graphical application on the system
// service API alone (include/sys/, include/lib/). Every 500 ms it samples the
// CPU load (the share of timer ticks the idle thread did not get), memory and
// the threads, and redraws its window; between samples it handles events.
// Its state lives on its own thread's stack, so several can run at once.

#include "monitor/monitor.hpp"

#include <stddef.h>
#include <stdint.h>

#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "sys/gui.hpp"
#include "sys/process.hpp"
#include "sys/system.hpp"
#include "sys/types.hpp"

namespace valk::monitor {

namespace {

using sys::gui::Color;
using sys::gui::Rect;
using sys::gui::rgb;
using sys::gui::Window;

constexpr uint64_t kSampleMs = 500;
constexpr uint64_t kPollMs = 50;
constexpr size_t kHistory = 64;  // 32 seconds of samples
constexpr size_t kMaxThreadRows = 16;
constexpr int32_t kMargin = 12;
constexpr int32_t kLine = sys::gui::kGlyphHeight + 4;

constexpr Color kBackground = rgb(0x17, 0x1C, 0x26);
constexpr Color kPanel = rgb(0x1F, 0x26, 0x33);
constexpr Color kPanelEdge = rgb(0x2E, 0x38, 0x4A);
constexpr Color kGrid = rgb(0x29, 0x32, 0x42);
constexpr Color kText = rgb(0xE6, 0xEA, 0xF0);
constexpr Color kDim = rgb(0x8A, 0x96, 0xA8);
constexpr Color kCpu = rgb(0x4C, 0xC2, 0xFF);
constexpr Color kCpuHigh = rgb(0xFF, 0x8A, 0x4C);
constexpr Color kMemory = rgb(0x7C, 0xD9, 0x92);
constexpr Color kHeap = rgb(0xC5, 0x9C, 0xFF);

struct Monitor {
    Window m_window = sys::gui::kNoWindow;
    int32_t m_width = 0;
    int32_t m_height = 0;
    uint8_t m_history[kHistory] = {};  // CPU load in percent, oldest first
    size_t m_samples = 0;
    uint64_t m_last_idle = 0;
    uint64_t m_last_ticks = 0;
    bool m_have_baseline = false;
};

// Ignores a drawing status: drawing into a window that is going away fails
// harmlessly, and the event loop sees the window gone at its next poll.
void drawn(sys::Status) {}

void text(const Monitor& m, int32_t x, int32_t y, lib::StringView s, Color color) {
    drawn(sys::gui::draw_text(m.m_window, x, y, s, color));
}

void fill(const Monitor& m, const Rect& r, Color color) {
    drawn(sys::gui::fill_rect(m.m_window, r, color));
}

void panel(const Monitor& m, const Rect& r) {
    fill(m, r, kPanel);
    drawn(sys::gui::draw_rect(m.m_window, r, kPanelEdge));
}

[[nodiscard]] lib::StringView name_of(const char* text_buffer, size_t limit) {
    size_t n = 0;
    while (n < limit && text_buffer[n] != '\0') {
        ++n;
    }
    return lib::StringView{text_buffer, n};
}

void sample_cpu(Monitor& m) {
    sys::TimeInfo time;
    sys::ThreadInfo idle;
    if (sys::time_info(time) != sys::Status::kOk || sys::thread_info(0, idle) != sys::Status::kOk) {
        return;
    }
    if (m.m_have_baseline && time.m_ticks > m.m_last_ticks) {
        const uint64_t total = time.m_ticks - m.m_last_ticks;
        const uint64_t idle_ticks = idle.m_cpu_ticks - m.m_last_idle;
        const uint64_t idle_percent = idle_ticks * 100 / total;
        const uint8_t busy = idle_percent >= 100 ? 0 : static_cast<uint8_t>(100 - idle_percent);
        for (size_t i = 1; i < kHistory; ++i) {
            m.m_history[i - 1] = m.m_history[i];
        }
        m.m_history[kHistory - 1] = busy;
        if (m.m_samples < kHistory) {
            ++m.m_samples;
        }
    }
    m.m_last_ticks = time.m_ticks;
    m.m_last_idle = idle.m_cpu_ticks;
    m.m_have_baseline = true;
}

// The CPU panel: the current load and a bar graph of the history.
int32_t draw_cpu(const Monitor& m, int32_t top) {
    const int32_t width = m.m_width - 2 * kMargin;
    const uint8_t now = m.m_samples == 0 ? 0 : m.m_history[kHistory - 1];
    lib::FixedString<48> line;
    line.format("CPU  %u%%", now);
    text(m, kMargin, top, line.view(), kText);
    // The uptime between the load and the graph's span, on the same row: once at
    // the top right, it overlapped "last 32 seconds".
    sys::TimeInfo time;
    if (sys::time_info(time) == sys::Status::kOk) {
        const uint64_t seconds = time.m_uptime_ms / 1000;
        lib::FixedString<48> uptime;
        uptime.format("Up %u:%02u:%02u", seconds / 3600, seconds / 60 % 60, seconds % 60);
        text(m, kMargin + 12 * sys::gui::kGlyphWidth, top, uptime.view(), kDim);
    }
    const lib::StringView span = "last 32 seconds";
    const int32_t span_width = static_cast<int32_t>(span.size()) * sys::gui::kGlyphWidth;
    text(m, kMargin + width - span_width, top, span, kDim);
    top += kLine;

    const int32_t graph_height = 84;
    const Rect graph{kMargin, top, width, graph_height};
    panel(m, graph);
    for (int32_t step = 1; step < 4; ++step) {
        const int32_t y = graph.m_y + graph.m_height * step / 4;
        drawn(sys::gui::draw_line(m.m_window, graph.m_x + 1, y, graph.m_x + graph.m_width - 2, y,
                                  kGrid));
    }
    const int32_t inner_width = graph.m_width - 4;
    const int32_t inner_height = graph.m_height - 4;
    const auto count = static_cast<int32_t>(kHistory);
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t value = m.m_history[i];
        if (value == 0) {
            continue;
        }
        const int32_t x0 = graph.m_x + 2 + inner_width * i / count;
        const int32_t x1 = graph.m_x + 2 + inner_width * (i + 1) / count;
        const int32_t height = inner_height * value / 100;
        const Rect bar{x0, graph.m_y + 2 + inner_height - height, x1 - x0 > 1 ? x1 - x0 - 1 : 1,
                       height < 1 ? 1 : height};
        fill(m, bar, value >= 75 ? kCpuHigh : kCpu);
    }
    return graph.m_y + graph.m_height + kMargin;
}

// A labelled bar: `used` of `total`.
int32_t draw_bar(const Monitor& m, int32_t top, lib::StringView label, uint64_t used,
                 uint64_t total, Color color, lib::StringView detail) {
    const int32_t width = m.m_width - 2 * kMargin;
    text(m, kMargin, top, label, kText);
    const int32_t detail_width = static_cast<int32_t>(detail.size()) * sys::gui::kGlyphWidth;
    text(m, kMargin + width - detail_width, top, detail, kDim);
    top += kLine;
    const Rect bar{kMargin, top, width, 14};
    panel(m, bar);
    if (total != 0 && used != 0) {
        const uint64_t filled = (bar.m_width - 4) * (used > total ? total : used) / total;
        fill(m, Rect{bar.m_x + 2, bar.m_y + 2, static_cast<int32_t>(filled), bar.m_height - 4},
             color);
    }
    return bar.m_y + bar.m_height + kMargin;
}

int32_t draw_memory(const Monitor& m, int32_t top) {
    sys::MemoryInfo memory;
    if (sys::memory_info(memory) != sys::Status::kOk) {
        text(m, kMargin, top, "Memory: unavailable", kDim);
        return top + kLine + kMargin;
    }
    const uint64_t used = memory.m_managed_bytes - memory.m_free_bytes;
    lib::FixedString<48> detail;
    detail.format("%u / %u MiB", used >> 20, memory.m_managed_bytes >> 20);
    top = draw_bar(m, top, "Physical memory", used, memory.m_managed_bytes, kMemory, detail.view());
    detail.format("%u / %u KiB, %u blocks", memory.m_heap_used_bytes >> 10,
                  memory.m_heap_mapped_bytes >> 10, memory.m_heap_allocations);
    return draw_bar(m, top, "Kernel heap", memory.m_heap_used_bytes, memory.m_heap_mapped_bytes,
                    kHeap, detail.view());
}

int32_t draw_threads(const Monitor& m, int32_t top) {
    text(m, kMargin, top, "ID  NAME                STATE      CPU s   STACK", kDim);
    top += kLine;
    drawn(sys::gui::draw_line(m.m_window, kMargin, top - 3, m.m_width - kMargin, top - 3,
                              kPanelEdge));
    sys::TimeInfo time;
    const uint64_t millihz =
        sys::time_info(time) == sys::Status::kOk && time.m_tick_millihz != 0 ? time.m_tick_millihz
                                                                             : 100000;
    for (size_t i = 0; i < kMaxThreadRows && top + kLine <= m.m_height; ++i) {
        sys::ThreadInfo thread;
        if (sys::thread_info(i, thread) != sys::Status::kOk) {
            break;
        }
        lib::FixedString<64> line;
        const uint64_t tenths = thread.m_cpu_ticks * 10000 / millihz;  // CPU time in 0.1 s
        line.format("%2u  %-18s  %-9s  %4u.%u  %3u KiB", thread.m_id,
                    name_of(thread.m_name, sizeof(thread.m_name)),
                    sys::thread_state_name(thread.m_state), tenths / 10, tenths % 10,
                    thread.m_stack_bytes >> 10);
        text(m, kMargin, top, line.view(),
             thread.m_state == sys::ThreadState::kRunning ? kCpu : kText);
        top += kLine;
    }
    return top;
}

void redraw(Monitor& m) {
    if (sys::gui::client_size(m.m_window, m.m_width, m.m_height) != sys::Status::kOk) {
        return;
    }
    fill(m, Rect{0, 0, m.m_width, m.m_height}, kBackground);
    int32_t top = kMargin;
    top = draw_cpu(m, top);
    top = draw_memory(m, top);
    draw_threads(m, top);
    drawn(sys::gui::present(m.m_window));
}

}  // namespace

void main(void*) {
    Monitor m;
    sys::gui::WindowSpec spec;
    sys::copy_string("System Monitor", spec.m_title);
    spec.m_width = 480;
    spec.m_height = 460;
    spec.m_flags = sys::gui::kClosable | sys::gui::kMinimizable | sys::gui::kResizable;
    spec.m_background = kBackground;
    spec.m_icon = sys::gui::Icon::kMonitor;
    if (sys::gui::create_window(spec, m.m_window) != sys::Status::kOk) {
        return;
    }

    sample_cpu(m);
    redraw(m);
    uint64_t since_sample = 0;
    for (;;) {
        sys::gui::Event event;
        bool resized = false;
        for (;;) {
            const sys::Status status = sys::gui::poll_event(m.m_window, event);
            if (status == sys::Status::kNotFound) {
                break;
            }
            if (status != sys::Status::kOk) {
                return;  // the window is gone
            }
            if (event.m_type == sys::gui::EventType::kClose ||
                (event.m_type == sys::gui::EventType::kKey && event.m_pressed &&
                 event.m_key == sys::gui::Key::kEscape)) {
                drawn(sys::gui::destroy_window(m.m_window));
                return;
            }
            resized = resized || event.m_type == sys::gui::EventType::kResize;
        }
        if (resized) {
            redraw(m);
        }
        sys::sleep_ms(kPollMs);
        since_sample += kPollMs;
        if (since_sample >= kSampleMs) {
            since_sample = 0;
            sample_cpu(m);
            redraw(m);
        }
    }
}

}  // namespace valk::monitor
