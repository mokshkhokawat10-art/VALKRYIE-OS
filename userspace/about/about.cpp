// "About VALKRYIE OS" (ROADMAP 6.7): the system's identity in a small window,
// on the system service API alone (include/sys/, include/lib/). It closes on
// its OK button, Enter, Esc or the close button.

#include "about/about.hpp"

#include <stddef.h>
#include <stdint.h>

#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "sys/gui.hpp"
#include "sys/system.hpp"
#include "sys/types.hpp"

namespace valk::about {

namespace {

using sys::gui::Color;
using sys::gui::Rect;
using sys::gui::rgb;
using sys::gui::Window;

constexpr int32_t kWidth = 400;
constexpr int32_t kHeight = 260;
constexpr int32_t kLogoSize = 64;
constexpr Rect kOkButton{kWidth - 16 - 88, kHeight - 16 - 28, 88, 28};

constexpr Color kBackground = rgb(0x1B, 0x21, 0x2D);
constexpr Color kText = rgb(0xE6, 0xEA, 0xF0);
constexpr Color kDim = rgb(0x8A, 0x96, 0xA8);
constexpr Color kAccent = rgb(0x3D, 0x8B, 0xFD);
constexpr Color kAccentHover = rgb(0x5C, 0xA0, 0xFF);
constexpr Color kRule = rgb(0x2E, 0x38, 0x4A);

[[nodiscard]] lib::StringView view_of(const char* text, size_t limit) {
    size_t n = 0;
    while (n < limit && text[n] != '\0') {
        ++n;
    }
    return lib::StringView{text, n};
}

[[nodiscard]] bool inside(const Rect& r, int32_t x, int32_t y) {
    return x >= r.m_x && y >= r.m_y && x < r.m_x + r.m_width && y < r.m_y + r.m_height;
}

void drawn(sys::Status) {}

void draw(Window window, bool button_hot) {
    sys::VersionInfo version;
    const bool have_version = sys::version(version) == sys::Status::kOk;

    drawn(sys::gui::fill_rect(window, Rect{0, 0, kWidth, kHeight}, kBackground));
    drawn(sys::gui::draw_icon(window, sys::gui::Icon::kLogo, 20, 20, kLogoSize));
    const int32_t left = 20 + kLogoSize + 20;
    const lib::StringView name =
        have_version ? view_of(version.m_name, sizeof(version.m_name)) : "VALKRYIE OS";
    drawn(sys::gui::draw_text(window, left, 24, name, kText, 2));

    lib::FixedString<64> line;
    if (have_version) {
        line.format("Version %s", view_of(version.m_version, sizeof(version.m_version)));
        drawn(sys::gui::draw_text(window, left, 24 + 2 * sys::gui::kGlyphHeight + 4, line.view(),
                                  kAccentHover));
    }
    drawn(sys::gui::draw_line(window, 20, 108, kWidth - 20, 108, kRule));

    int32_t y = 120;
    const auto row = [&](lib::StringView label, lib::StringView value) {
        drawn(sys::gui::draw_text(window, 20, y, label, kDim));
        drawn(sys::gui::draw_text(window, 20 + 14 * sys::gui::kGlyphWidth, y, value, kText));
        y += sys::gui::kGlyphHeight + 4;
    };
    if (have_version) {
        row("Architecture", view_of(version.m_architecture, sizeof(version.m_architecture)));
        row("Compiler", view_of(version.m_compiler, sizeof(version.m_compiler)));
        row("Built", view_of(version.m_build_date, sizeof(version.m_build_date)));
        row("Firmware", view_of(version.m_firmware, sizeof(version.m_firmware)));
    } else {
        row("Version", "unavailable");
    }
    drawn(sys::gui::draw_text(window, 20, kHeight - 16 - 22, "A hobby OS in freestanding C++20",
                              kDim));

    drawn(sys::gui::fill_rect(window, kOkButton, button_hot ? kAccentHover : kAccent));
    const int32_t label_x = kOkButton.m_x + (kOkButton.m_width - 2 * sys::gui::kGlyphWidth) / 2;
    const int32_t label_y = kOkButton.m_y + (kOkButton.m_height - sys::gui::kGlyphHeight) / 2;
    drawn(sys::gui::draw_text(window, label_x, label_y, "OK", rgb(0xFF, 0xFF, 0xFF)));
    drawn(sys::gui::present(window));
}

}  // namespace

void main(void*) {
    sys::gui::WindowSpec spec;
    sys::copy_string("About VALKRYIE OS", spec.m_title);
    spec.m_width = kWidth;
    spec.m_height = kHeight;
    spec.m_flags = sys::gui::kClosable;
    spec.m_background = kBackground;
    spec.m_icon = sys::gui::Icon::kAbout;
    Window window = sys::gui::kNoWindow;
    if (sys::gui::create_window(spec, window) != sys::Status::kOk) {
        return;
    }

    bool hot = false;
    bool pressed_on_button = false;
    draw(window, hot);
    for (;;) {
        sys::gui::Event event;
        if (sys::gui::wait_event(window, event) != sys::Status::kOk) {
            return;  // the window is gone
        }
        bool close = false;
        switch (event.m_type) {
        case sys::gui::EventType::kClose:
            close = true;
            break;
        case sys::gui::EventType::kKey:
            close = event.m_pressed && (event.m_key == sys::gui::Key::kEnter ||
                                        event.m_key == sys::gui::Key::kEscape);
            break;
        case sys::gui::EventType::kMouseMove: {
            const bool now_hot = inside(kOkButton, event.m_x, event.m_y);
            if (now_hot != hot) {
                hot = now_hot;
                draw(window, hot);
            }
            break;
        }
        case sys::gui::EventType::kMouseDown:
            pressed_on_button = event.m_button == sys::gui::kButtonLeft &&
                                inside(kOkButton, event.m_x, event.m_y);
            break;
        case sys::gui::EventType::kMouseUp:
            close = pressed_on_button && event.m_button == sys::gui::kButtonLeft &&
                    inside(kOkButton, event.m_x, event.m_y);
            pressed_on_button = false;
            break;
        case sys::gui::EventType::kFocusOut:
            if (hot) {
                hot = false;
                draw(window, hot);
            }
            break;
        default:
            break;
        }
        if (close) {
            drawn(sys::gui::destroy_window(window));
            return;
        }
    }
}

}  // namespace valk::about
