// Settings (ROADMAP 9.8, include/settings/settings.hpp).

#include "settings/settings.hpp"

#include <stddef.h>
#include <stdint.h>

#include "apps/ui.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "sys/gui.hpp"
#include "sys/system.hpp"
#include "sys/types.hpp"

namespace valk::settings {

namespace {

using namespace apps::ui;

constexpr int32_t kWidth = 460;
constexpr int32_t kHeight = 360;
constexpr int32_t kSwatchWidth = 96;
constexpr int32_t kSwatchHeight = 60;
constexpr int32_t kSwatchGap = 10;
constexpr int32_t kSwatchTop = kMargin + kLine + 6;
constexpr int32_t kBands = 15;

enum ButtonId : uint8_t { kRestart, kShutDown, kButtonCount };

struct State {
    Window m_window = sys::gui::kNoWindow;
    int32_t m_hot = -1;
    int32_t m_armed = -1;  // a power button clicked once: the next click does it
    Button m_buttons[kButtonCount] = {{{}, "Restart"}, {{}, "Shut down"}};
};

[[nodiscard]] Rect swatch_rect(uint32_t index) {
    return Rect{kMargin + static_cast<int32_t>(index) * (kSwatchWidth + kSwatchGap), kSwatchTop,
                kSwatchWidth, kSwatchHeight};
}

[[nodiscard]] int32_t swatch_at(int32_t x, int32_t y) {
    for (uint32_t i = 0; i < sys::gui::kWallpaperCount; ++i) {
        if (inside(swatch_rect(i), x, y)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

[[nodiscard]] constexpr uint32_t mix(Color a, Color b, int32_t step, int32_t steps) {
    uint32_t out = 0;
    for (int32_t shift = 0; shift <= 16; shift += 8) {
        const auto ca = static_cast<int32_t>((a >> shift) & 0xFF);
        const auto cb = static_cast<int32_t>((b >> shift) & 0xFF);
        const int32_t value = ca + (cb - ca) * step / steps;
        out |= static_cast<uint32_t>(value) << shift;
    }
    return out;
}
static_assert(mix(0x000000, 0x0000FF, 1, 2) == 0x00007F && mix(0x102030, 0x102030, 3, 7) == 0x102030);

void draw_swatch(Window window, uint32_t index, bool current) {
    const Rect r = swatch_rect(index);
    Color top = 0;
    Color bottom = 0;
    if (sys::gui::wallpaper_colors(index, top, bottom) != sys::Status::kOk) {
        return;
    }
    for (int32_t band = 0; band < kBands; ++band) {
        const int32_t y0 = r.m_y + r.m_height * band / kBands;
        const int32_t y1 = r.m_y + r.m_height * (band + 1) / kBands;
        fill(window, Rect{r.m_x, y0, r.m_width, y1 - y0}, mix(top, bottom, band, kBands - 1));
    }
    frame(window, r, current ? kAccentHover : kPanelEdge);
    if (current) {
        frame(window, Rect{r.m_x - 2, r.m_y - 2, r.m_width + 4, r.m_height + 4}, kAccentHover);
    }
    const lib::StringView name = sys::gui::wallpaper_name(index);
    text(window, r.m_x + (r.m_width - text_width(name)) / 2, r.m_y + r.m_height + 6, name,
         current ? kText : kDim);
}

void redraw(State& s) {
    const Window w = s.m_window;
    fill(w, Rect{0, 0, kWidth, kHeight}, kBackground);
    text(w, kMargin, kMargin, "Wallpaper", kAccentHover);
    const uint32_t current = sys::gui::wallpaper();
    for (uint32_t i = 0; i < sys::gui::kWallpaperCount; ++i) {
        draw_swatch(w, i, i == current);
    }
    int32_t y = kSwatchTop + kSwatchHeight + kLine + 14;
    text(w, kMargin, y, "Display", kAccentHover);
    y += kLine;
    int32_t width = 0;
    int32_t height = 0;
    lib::FixedString<64> value;
    if (sys::gui::screen_size(width, height) == sys::Status::kOk) {
        value.format("%u x %u pixels, 32-bit colour", width, height);
    } else {
        value.format("unavailable");
    }
    text(w, kMargin, y, fit(value.view(), kWidth - 2 * kMargin), kText);
    y += kLine + 6;
    text(w, kMargin, y, "Keyboard and mouse", kAccentHover);
    y += kLine;
    text(w, kMargin, y, "PS/2, US layout; Ctrl+Esc opens the start menu", kText);
    y += kLine + 6;
    text(w, kMargin, y, "Power", kAccentHover);
    y += kLine;
    lay_out_buttons(s.m_buttons, kMargin, y);
    for (size_t i = 0; i < kButtonCount; ++i) {
        Button shown = s.m_buttons[i];
        if (static_cast<int32_t>(i) == s.m_armed) {
            shown.m_label = i == kRestart ? "Click to restart" : "Click to power off";
            shown.m_rect.m_width = text_width(shown.m_label) + 20;
        }
        draw_button(w, shown, static_cast<int32_t>(i) == s.m_hot,
                    static_cast<int32_t>(i) == s.m_armed);
    }
    text(w, kMargin, kHeight - kMargin - kGlyphHeight,
         "Changes apply at once; not kept after a restart.", kDim);
    drawn(sys::gui::present(w));
}

// The power button under (x, y), armed labels included.
[[nodiscard]] int32_t power_button_at(const State& s, int32_t x, int32_t y) {
    for (size_t i = 0; i < kButtonCount; ++i) {
        Rect r = s.m_buttons[i].m_rect;
        if (static_cast<int32_t>(i) == s.m_armed) {
            r.m_width = text_width(i == kRestart ? "Click to restart" : "Click to power off") + 20;
        }
        if (inside(r, x, y)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

}  // namespace

void main(void*) {
    State s;
    sys::gui::WindowSpec spec;
    sys::copy_string("Settings", spec.m_title);
    spec.m_width = kWidth;
    spec.m_height = kHeight;
    spec.m_flags = sys::gui::kClosable | sys::gui::kMinimizable;
    spec.m_background = kBackground;
    spec.m_icon = sys::gui::Icon::kSettings;
    if (sys::gui::create_window(spec, s.m_window) != sys::Status::kOk) {
        return;
    }
    redraw(s);
    for (;;) {
        sys::gui::Event event;
        if (sys::gui::wait_event(s.m_window, event) != sys::Status::kOk) {
            return;
        }
        bool dirty = false;
        switch (event.m_type) {
        case sys::gui::EventType::kClose:
            drawn(sys::gui::destroy_window(s.m_window));
            return;
        case sys::gui::EventType::kKey:
            if (!event.m_pressed) {
                break;
            }
            if (event.m_key == sys::gui::Key::kEscape) {
                if (s.m_armed < 0) {
                    drawn(sys::gui::destroy_window(s.m_window));
                    return;
                }
                s.m_armed = -1;
                dirty = true;
            } else if (event.m_key == sys::gui::Key::kLeft || event.m_key == sys::gui::Key::kRight) {
                const uint32_t count = sys::gui::kWallpaperCount;
                const uint32_t step = event.m_key == sys::gui::Key::kLeft ? count - 1 : 1;
                drawn(sys::gui::set_wallpaper((sys::gui::wallpaper() + step) % count));
                dirty = true;
            }
            break;
        case sys::gui::EventType::kMouseMove: {
            const int32_t hot = power_button_at(s, event.m_x, event.m_y);
            dirty = hot != s.m_hot;
            s.m_hot = hot;
            break;
        }
        case sys::gui::EventType::kMouseDown: {
            if (event.m_button != sys::gui::kButtonLeft) {
                break;
            }
            const int32_t swatch = swatch_at(event.m_x, event.m_y);
            if (swatch >= 0) {
                drawn(sys::gui::set_wallpaper(static_cast<uint32_t>(swatch)));
                s.m_armed = -1;
                dirty = true;
                break;
            }
            const int32_t button = power_button_at(s, event.m_x, event.m_y);
            if (button < 0) {
                dirty = s.m_armed >= 0;
                s.m_armed = -1;
            } else if (button != s.m_armed) {
                s.m_armed = button;
                dirty = true;
            } else if (button == kRestart) {
                sys::reboot();
            } else {
                sys::shutdown();
            }
            break;
        }
        case sys::gui::EventType::kFocusOut:
            dirty = s.m_hot >= 0 || s.m_armed >= 0;
            s.m_hot = -1;
            s.m_armed = -1;
            break;
        default:
            break;
        }
        if (dirty) {
            redraw(s);
        }
    }
}

}  // namespace valk::settings
