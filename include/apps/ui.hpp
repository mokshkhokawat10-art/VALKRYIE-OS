#pragma once

// Drawing helpers shared by the desktop applications of the release (ROADMAP
// 9.8): File Manager, System Information, Settings and Applications, all in
// userspace/ on the system service API alone (sys/gui.hpp). The colours are
// those of the System Monitor and the About window, so the applications look
// alike; the helpers are small enough to be inline.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "sys/gui.hpp"
#include "sys/types.hpp"

namespace valk::apps::ui {

using sys::gui::Color;
using sys::gui::Rect;
using sys::gui::rgb;
using sys::gui::Window;

inline constexpr Color kBackground = rgb(0x17, 0x1C, 0x26);
inline constexpr Color kPanel = rgb(0x1F, 0x26, 0x33);
inline constexpr Color kPanelEdge = rgb(0x2E, 0x38, 0x4A);
inline constexpr Color kText = rgb(0xE6, 0xEA, 0xF0);
inline constexpr Color kDim = rgb(0x8A, 0x96, 0xA8);
inline constexpr Color kAccent = rgb(0x3D, 0x8B, 0xFD);
inline constexpr Color kAccentHover = rgb(0x5C, 0xA0, 0xFF);
inline constexpr Color kSelection = rgb(0x24, 0x4A, 0x82);
inline constexpr Color kButton = rgb(0x2A, 0x34, 0x46);
inline constexpr Color kButtonHover = rgb(0x36, 0x43, 0x5A);
inline constexpr Color kError = rgb(0xFF, 0x8A, 0x8A);
inline constexpr Color kGood = rgb(0x7C, 0xD9, 0x92);
inline constexpr Color kWhite = rgb(0xFF, 0xFF, 0xFF);

inline constexpr int32_t kGlyphWidth = sys::gui::kGlyphWidth;
inline constexpr int32_t kGlyphHeight = sys::gui::kGlyphHeight;
inline constexpr int32_t kLine = kGlyphHeight + 4;
inline constexpr int32_t kMargin = 12;
inline constexpr int32_t kButtonHeight = 26;

// Ignores a drawing status: drawing into a window that is going away fails
// harmlessly, and the event loop sees the window gone at its next wait.
inline void drawn(sys::Status) {}

[[nodiscard]] constexpr bool inside(const Rect& r, int32_t x, int32_t y) {
    return x >= r.m_x && y >= r.m_y && x < r.m_x + r.m_width && y < r.m_y + r.m_height;
}

// The text of a NUL-terminated array of at most `limit` characters.
[[nodiscard]] constexpr lib::StringView view_of(const char* text, size_t limit) {
    size_t n = 0;
    while (n < limit && text[n] != '\0') {
        ++n;
    }
    return lib::StringView{text, n};
}

[[nodiscard]] constexpr int32_t text_width(lib::StringView text) {
    return static_cast<int32_t>(text.size()) * kGlyphWidth;
}

// At most `width` pixels of `text`.
[[nodiscard]] constexpr lib::StringView fit(lib::StringView text, int32_t width) {
    const int32_t columns = width > 0 ? width / kGlyphWidth : 0;
    return text.substr(0, static_cast<size_t>(columns));
}

inline void text(Window window, int32_t x, int32_t y, lib::StringView s, Color color) {
    drawn(sys::gui::draw_text(window, x, y, s, color));
}

inline void fill(Window window, const Rect& r, Color color) {
    drawn(sys::gui::fill_rect(window, r, color));
}

inline void frame(Window window, const Rect& r, Color color) {
    drawn(sys::gui::draw_rect(window, r, color));
}

// A panel: a filled rectangle with an edge.
inline void panel(Window window, const Rect& r) {
    fill(window, r, kPanel);
    frame(window, r, kPanelEdge);
}

struct Button {
    Rect m_rect;
    lib::StringView m_label;
};

inline void draw_button(Window window, const Button& button, bool hot, bool primary = false) {
    const Color face =
        primary ? (hot ? kAccentHover : kAccent) : (hot ? kButtonHover : kButton);
    fill(window, button.m_rect, face);
    frame(window, button.m_rect, kPanelEdge);
    const int32_t x = button.m_rect.m_x + (button.m_rect.m_width - text_width(button.m_label)) / 2;
    const int32_t y = button.m_rect.m_y + (button.m_rect.m_height - kGlyphHeight) / 2;
    text(window, x, y, button.m_label, primary ? kWhite : kText);
}

// The index of the button under (x, y), or -1.
template <size_t N>
[[nodiscard]] int32_t button_at(const Button (&buttons)[N], int32_t x, int32_t y) {
    for (size_t i = 0; i < N; ++i) {
        if (inside(buttons[i].m_rect, x, y)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

// A row of buttons from (x, y), each as wide as its label plus padding; returns
// the x after the last.
template <size_t N>
int32_t lay_out_buttons(Button (&buttons)[N], int32_t x, int32_t y) {
    for (Button& button : buttons) {
        const int32_t width = text_width(button.m_label) + 20;
        button.m_rect = Rect{x, y, width, kButtonHeight};
        x += width + 6;
    }
    return x;
}

// A double click: a second press on the same item within kDoubleClickMs.
inline constexpr uint64_t kDoubleClickMs = 450;

class ClickTracker {
public:
    // A press on `item` at `now_ms`: true if it completes a double click.
    [[nodiscard]] bool press(int32_t item, uint64_t now_ms) {
        const bool twice = item >= 0 && item == m_item && now_ms - m_time <= kDoubleClickMs;
        m_item = twice ? -1 : item;
        m_time = now_ms;
        return twice;
    }

private:
    int32_t m_item = -1;
    uint64_t m_time = 0;
};

// A one-line text field typed from key events: printable characters, Backspace.
template <size_t Capacity>
class LineInput {
public:
    void clear() { m_size = 0; }
    [[nodiscard]] lib::StringView view() const { return lib::StringView{m_text, m_size}; }
    [[nodiscard]] bool empty() const { return m_size == 0; }

    // Applies a key press; true if the text changed.
    bool key(const sys::gui::Event& event) {
        if (event.m_key == sys::gui::Key::kBackspace) {
            if (m_size == 0) {
                return false;
            }
            --m_size;
            return true;
        }
        if (event.m_key == sys::gui::Key::kCharacter && event.m_character >= ' ' &&
            event.m_character <= '~' && m_size < Capacity) {
            m_text[m_size++] = event.m_character;
            return true;
        }
        return false;
    }

    // The text, NUL-terminated, in `out` of `size` bytes; false if it does not fit.
    [[nodiscard]] bool copy_to(char* out, size_t size) const {
        if (m_size + 1 > size) {
            return false;
        }
        for (size_t i = 0; i < m_size; ++i) {
            out[i] = m_text[i];
        }
        out[m_size] = '\0';
        return true;
    }

private:
    char m_text[Capacity] = {};
    size_t m_size = 0;
};

static_assert(inside(Rect{0, 0, 10, 10}, 9, 9) && !inside(Rect{0, 0, 10, 10}, 10, 0));
static_assert(fit("abcdef", 3 * kGlyphWidth + 1) == "abc");

}  // namespace valk::apps::ui
