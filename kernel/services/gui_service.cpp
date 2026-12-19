// The graphical services of include/sys/gui.hpp (ROADMAP 6.7): windows over the
// window manager (gui/window_manager.hpp). Each drawing call becomes one
// wm::paint() with a small captureless painter and its arguments as context.

#include <stddef.h>
#include <stdint.h>

#include "drivers/keyboard.hpp"
#include "gui/desktop.hpp"
#include "gui/event.hpp"
#include "gui/geometry.hpp"
#include "gui/icons.hpp"
#include "gui/surface.hpp"
#include "gui/window_manager.hpp"
#include "lib/string_view.hpp"
#include "sys/gui.hpp"
#include "sys/types.hpp"

namespace valk::sys::gui {

namespace {

namespace wm = gfx::wm;

// The API mirrors kernel types by value.
static_assert(static_cast<uint8_t>(Key::kEnter) == static_cast<uint8_t>(drivers::Key::kEnter) &&
                  static_cast<uint8_t>(Key::kF1) == static_cast<uint8_t>(drivers::Key::kF1) &&
                  static_cast<uint8_t>(Key::kScrollLock) ==
                      static_cast<uint8_t>(drivers::Key::kScrollLock),
              "sys::gui::Key mirrors drivers::Key");
static_assert(static_cast<uint8_t>(Icon::kApplications) ==
                  static_cast<uint8_t>(gfx::Icon::kApplications),
              "sys::gui::Icon mirrors gfx::Icon");
static_assert(kClosable == wm::kFlagClosable && kMinimizable == wm::kFlagMinimizable &&
                  kResizable == wm::kFlagResizable && kMaxTitle == wm::kMaxTitle &&
                  kAutoPosition == wm::kAutoPosition,
              "sys::gui window flags and limits mirror the window manager's");
static_assert(kModifierShift == drivers::kModifierShift &&
                  kModifierCtrl == drivers::kModifierCtrl &&
                  kModifierAlt == drivers::kModifierAlt && kButtonLeft == drivers::kMouseLeft &&
                  kButtonRight == drivers::kMouseRight && kButtonMiddle == drivers::kMouseMiddle,
              "sys::gui modifier and button bits mirror the drivers'");

// The number of icons; an icon value past the last wraps around.
constexpr uint8_t kIconCount = static_cast<uint8_t>(gfx::Icon::kApplications) + 1;

[[nodiscard]] gfx::Icon to_icon(Icon icon) {
    return static_cast<gfx::Icon>(static_cast<uint8_t>(icon) % kIconCount);
}

[[nodiscard]] Status to_status(wm::Status status) {
    switch (status) {
    case wm::Status::kOk:
        return Status::kOk;
    case wm::Status::kNotReady:
        return Status::kUnsupported;
    case wm::Status::kInvalidHandle:
        return Status::kBadHandle;
    case wm::Status::kInvalidArgument:
        return Status::kInvalidArgument;
    case wm::Status::kNoWindowSlot:
        return Status::kTooManyHandles;
    case wm::Status::kNoMemory:
        return Status::kNoMemory;
    case wm::Status::kNoEvent:
        return Status::kNotFound;
    }
    return Status::kInvalidArgument;
}

[[nodiscard]] gfx::Rect to_rect(const Rect& r) {
    return gfx::Rect{r.m_x, r.m_y, r.m_width, r.m_height};
}

[[nodiscard]] size_t length_of(const char* text, size_t limit) {
    size_t n = 0;
    while (n < limit && text[n] != '\0') {
        ++n;
    }
    return n;
}

[[nodiscard]] Event to_event(const gfx::Event& from) {
    Event out;
    out.m_type = static_cast<EventType>(static_cast<uint8_t>(from.m_type));
    out.m_key = static_cast<Key>(static_cast<uint8_t>(from.m_key.m_key));
    out.m_character = from.m_key.m_character;
    out.m_pressed = from.m_key.m_pressed;
    out.m_modifiers = from.m_key.m_modifiers;
    out.m_x = from.m_position.m_x;
    out.m_y = from.m_position.m_y;
    out.m_buttons = from.m_buttons;
    out.m_button = from.m_button;
    out.m_wheel = from.m_wheel;
    out.m_width = from.m_size.m_x;
    out.m_height = from.m_size.m_y;
    return out;
}
static_assert(static_cast<uint8_t>(EventType::kFocusOut) ==
                  static_cast<uint8_t>(gfx::EventType::kFocusOut),
              "sys::gui::EventType mirrors gfx::EventType");

struct RectOp {
    gfx::Rect m_rect;
    gfx::Color m_color;
};

struct LineOp {
    gfx::Point m_from;
    gfx::Point m_to;
    gfx::Color m_color;
};

struct TextOp {
    gfx::Point m_at;
    lib::StringView m_text;
    gfx::Color m_color;
    int32_t m_scale;
};

struct IconOp {
    gfx::Icon m_icon;
    gfx::Point m_at;
    int32_t m_size;
};

}  // namespace

bool available() {
    return wm::ready();
}

Status create_window(const WindowSpec& spec, Window& out) {
    wm::WindowSpec request;
    request.m_title = lib::StringView{spec.m_title, length_of(spec.m_title, kMaxTitle)};
    request.m_x = spec.m_x;
    request.m_y = spec.m_y;
    request.m_width = spec.m_width;
    request.m_height = spec.m_height;
    request.m_flags = spec.m_flags;
    request.m_background = spec.m_background;
    request.m_icon = to_icon(spec.m_icon);
    wm::WindowHandle handle = wm::kNoWindow;
    const Status status = to_status(wm::create(request, handle));
    if (status == Status::kOk) {
        out = handle;
    }
    return status;
}

Status destroy_window(Window window) {
    return to_status(wm::destroy(window));
}

Status set_title(Window window, lib::StringView title) {
    return to_status(wm::set_title(window, title));
}

Status client_size(Window window, int32_t& width, int32_t& height) {
    gfx::Point size;
    const Status status = to_status(wm::client_size(window, size));
    if (status == Status::kOk) {
        width = size.m_x;
        height = size.m_y;
    }
    return status;
}

Status fill_rect(Window window, const Rect& rect, Color color) {
    const RectOp op{to_rect(rect), color};
    return to_status(wm::paint(
        window,
        [](gfx::Surface& canvas, const void* context) {
            const auto& o = *static_cast<const RectOp*>(context);
            canvas.fill_rect(o.m_rect, o.m_color);
        },
        &op));
}

Status draw_rect(Window window, const Rect& rect, Color color) {
    const RectOp op{to_rect(rect), color};
    return to_status(wm::paint(
        window,
        [](gfx::Surface& canvas, const void* context) {
            const auto& o = *static_cast<const RectOp*>(context);
            canvas.draw_rect(o.m_rect, o.m_color);
        },
        &op));
}

Status draw_line(Window window, int32_t x0, int32_t y0, int32_t x1, int32_t y1, Color color) {
    const LineOp op{gfx::Point{x0, y0}, gfx::Point{x1, y1}, color};
    return to_status(wm::paint(
        window,
        [](gfx::Surface& canvas, const void* context) {
            const auto& o = *static_cast<const LineOp*>(context);
            canvas.draw_line(o.m_from, o.m_to, o.m_color);
        },
        &op));
}

Status draw_text(Window window, int32_t x, int32_t y, lib::StringView text, Color color,
                 int32_t scale) {
    if (scale < 1 || scale > 16) {
        return Status::kInvalidArgument;
    }
    const TextOp op{gfx::Point{x, y}, text, color, scale};
    return to_status(wm::paint(
        window,
        [](gfx::Surface& canvas, const void* context) {
            const auto& o = *static_cast<const TextOp*>(context);
            static_cast<void>(canvas.draw_text(o.m_at, o.m_text, o.m_color, o.m_scale));
        },
        &op));
}

Status draw_icon(Window window, Icon icon, int32_t x, int32_t y, int32_t size) {
    if (size < 1 || size > 512) {
        return Status::kInvalidArgument;
    }
    const IconOp op{to_icon(icon), gfx::Point{x, y}, size};
    return to_status(wm::paint(
        window,
        [](gfx::Surface& canvas, const void* context) {
            const auto& o = *static_cast<const IconOp*>(context);
            gfx::draw_icon(canvas, o.m_icon, o.m_at, o.m_size);
        },
        &op));
}

Status present(Window window) {
    return to_status(wm::present(window));
}

Status poll_event(Window window, Event& out) {
    gfx::Event event;
    const Status status = to_status(wm::poll_event(window, event));
    if (status == Status::kOk) {
        out = to_event(event);
    }
    return status;
}

Status wait_event(Window window, Event& out) {
    gfx::Event event;
    const Status status = to_status(wm::wait_event(window, event));
    if (status == Status::kOk) {
        out = to_event(event);
    }
    return status;
}

// ---- ROADMAP 9.8 -----------------------------------------------------------------

static_assert(kWallpaperCount == gfx::desktop::kWallpaperCount,
              "sys::gui's wallpapers are the desktop's");

Status screen_size(int32_t& width, int32_t& height) {
    if (!gfx::desktop::ready()) {
        return Status::kUnsupported;
    }
    const gfx::desktop::Info info = gfx::desktop::info();
    width = info.m_width;
    height = info.m_height;
    return Status::kOk;
}

Status set_wallpaper(uint32_t index) {
    if (!gfx::desktop::ready()) {
        return Status::kUnsupported;
    }
    return gfx::desktop::set_wallpaper(index) ? Status::kOk : Status::kInvalidArgument;
}

uint32_t wallpaper() {
    return gfx::desktop::wallpaper();
}

lib::StringView wallpaper_name(uint32_t index) {
    return gfx::desktop::wallpaper_name(index);
}

Status wallpaper_colors(uint32_t index, Color& top, Color& bottom) {
    gfx::Color first = 0;
    gfx::Color second = 0;
    if (!gfx::desktop::wallpaper_colors(index, first, second)) {
        return Status::kInvalidArgument;
    }
    top = first;
    bottom = second;
    return Status::kOk;
}

}  // namespace valk::sys::gui
