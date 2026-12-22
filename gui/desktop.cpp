// The desktop session (ROADMAP 6.3): layers, taskbar, start menu, input
// routing and the frame loop. The design is in include/gui/desktop.hpp.

#include "gui/desktop.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/log.hpp"
#include "core/version.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/mouse.hpp"
#include "drivers/rtc.hpp"
#include "gui/color.hpp"
#include "gui/dirty_region.hpp"
#include "gui/display.hpp"
#include "gui/geometry.hpp"
#include "gui/surface.hpp"
#include "gui/terminal_screen.hpp"
#include "gui/theme.hpp"
#include "lib/fixed_string.hpp"
#include "memory/frame_bitmap.hpp"
#include "memory/pmm.hpp"
#include "process/process.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "time/timer.hpp"

namespace valk::gfx::desktop {

using namespace valk::gfx::theme;

namespace {

constexpr uint64_t kFrameMs = 10;  // one timer tick
constexpr size_t kTerminalMaxColumns = 80;
constexpr size_t kTerminalMaxRows = 30;
constexpr Color kTerminalBackground = rgb(0x0C, 0x10, 0x18);
constexpr int32_t kIconLabelChars = (kDesktopIconCellWidth - 4) / 8;

// Fixed-width status texts, so that the tray never changes size.
constexpr lib::StringView kInfoTemplate = "CPU 100%   RAM 4096/4096 MiB";
constexpr lib::StringView kClockTemplate = "Wed 30 Sep 23:59:59";

// ---- State: the desktop thread's, set up by init() --------------------------------------

constinit Config the_config;
constinit Display display;
constinit TerminalScreen terminal_screen;
constinit wm::WindowHandle terminal_window = wm::kNoWindow;
constinit bool initialized = false;

// Layout.
constinit Rect screen;
constinit Rect work_area;
constinit Rect taskbar;
constinit Rect start_button;
constinit Rect tray_info;
constinit Rect tray_clock;
constinit Rect task_area;  // the window buttons

// The pointer.
constinit Point cursor;
constinit uint8_t held_buttons = 0;

// The start menu and the desktop icons.
constinit bool menu_open = false;
constinit int32_t menu_selection = -1;
constinit int32_t selected_icon = -1;
constinit int32_t last_icon_click = -1;
constinit uint64_t last_icon_click_ms = 0;

// The taskbar's windows, refreshed each frame and before a taskbar click.
constinit wm::WindowSummary task_windows[wm::kMaxWindows];
constinit size_t task_count = 0;

// Clock and system information.
constinit drivers::rtc::DateTime clock_base;
constinit uint64_t clock_base_ms = 0;
constinit bool clock_valid = false;
constinit uint64_t clock_sync_ms = 0;
constinit bool clock_synced_once = false;
constinit uint64_t last_second = UINT64_MAX;
constinit uint64_t last_idle_ticks = 0;
constinit uint64_t last_total_ticks = 0;
constinit lib::FixedString<40> clock_text;
constinit lib::FixedString<40> info_text;

// The frame's dirty region (too large for the thread's stack comfort).
constinit DirtyRegion frame_region;

// ---- Wallpapers (ROADMAP 9.8) ------------------------------------------------------------

struct Wallpaper {
    lib::StringView m_name;
    Color m_top;
    Color m_bottom;
    Color m_logo;
    Color m_logo_shadow;
    Color m_tagline;
};

constexpr Wallpaper kWallpapers[kWallpaperCount] = {
    {"Ocean", kWallpaperTop, kWallpaperBottom, kWallpaperLogo, kWallpaperLogoShadow,
     kWallpaperTagline},
    {"Dusk", rgb(0x1A, 0x10, 0x2E), rgb(0x6B, 0x2D, 0x5C), rgb(0x8E, 0x4A, 0x7E),
     rgb(0x10, 0x08, 0x1C), rgb(0xB0, 0x7A, 0xA8)},
    {"Forest", rgb(0x0B, 0x1E, 0x16), rgb(0x1F, 0x5A, 0x3A), rgb(0x2F, 0x76, 0x52),
     rgb(0x06, 0x12, 0x0C), rgb(0x6F, 0xA8, 0x88)},
    {"Graphite", rgb(0x12, 0x14, 0x18), rgb(0x3A, 0x3F, 0x48), rgb(0x55, 0x5C, 0x68),
     rgb(0x08, 0x09, 0x0B), rgb(0x8A, 0x92, 0x9E)},
};

// Set by set_wallpaper(), from any thread, with interrupts off; the desktop thread
// draws with the index and takes the flag (take_wallpaper_change()).
constinit uint32_t wallpaper_index = 0;
constinit bool wallpaper_changed = false;

[[nodiscard]] bool take_wallpaper_change() {
    const arch::InterruptGuard guard;
    const bool changed = wallpaper_changed;
    wallpaper_changed = false;
    return changed;
}

// ---- Actions: what an icon or a menu item does ----------------------------------------

enum class ActionKind : uint8_t { kNone, kTerminal, kApp, kReboot, kShutdown };

struct Action {
    ActionKind m_kind = ActionKind::kNone;
    size_t m_index = 0;  // kApp: which application
};

struct Item {
    Action m_action;
    Icon m_icon = Icon::kApplication;
    lib::StringView m_label;
};

// Desktop icons: the terminal, each application, power off.
[[nodiscard]] size_t icon_count() {
    return the_config.m_apps.size() + 2;
}

[[nodiscard]] Item icon_item(size_t index) {
    if (index == 0) {
        return Item{Action{ActionKind::kTerminal}, Icon::kTerminal, "Terminal"};
    }
    if (index <= the_config.m_apps.size()) {
        const App& app = the_config.m_apps[index - 1];
        return Item{Action{ActionKind::kApp, index - 1}, app.m_icon, app.m_short_label};
    }
    return Item{Action{ActionKind::kShutdown}, Icon::kPower, "Shut down"};
}

// Start menu items: the terminal, each application, then (after a
// separator) reboot and power off.
[[nodiscard]] size_t menu_count() {
    return the_config.m_apps.size() + 3;
}

[[nodiscard]] size_t first_power_item() {
    return the_config.m_apps.size() + 1;
}

[[nodiscard]] Item menu_item(size_t index) {
    if (index == 0) {
        return Item{Action{ActionKind::kTerminal}, Icon::kTerminal, "Terminal"};
    }
    if (index <= the_config.m_apps.size()) {
        const App& app = the_config.m_apps[index - 1];
        return Item{Action{ActionKind::kApp, index - 1}, app.m_icon, app.m_label};
    }
    if (index == first_power_item()) {
        return Item{Action{ActionKind::kReboot}, Icon::kReboot, "Restart"};
    }
    return Item{Action{ActionKind::kShutdown}, Icon::kPower, "Shut down"};
}

// ---- Layout ---------------------------------------------------------------------------

// Icons go down the screen, and on in the next column when one is full.
[[nodiscard]] Rect icon_cell(size_t index) {
    const int32_t fit = (work_area.m_height - kDesktopMargin) / kDesktopIconCellHeight;
    const int32_t rows = fit > 0 ? fit : 1;
    const auto i = static_cast<int32_t>(index);
    return Rect{kDesktopMargin + i / rows * kDesktopIconCellWidth,
                kDesktopMargin + i % rows * kDesktopIconCellHeight,
                kDesktopIconCellWidth, kDesktopIconCellHeight};
}

[[nodiscard]] int32_t icon_at(Point p) {
    for (size_t i = 0; i < icon_count(); ++i) {
        if (icon_cell(i).inset(2).contains(p)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

[[nodiscard]] int32_t menu_height() {
    return kMenuHeaderHeight + static_cast<int32_t>(menu_count()) * kMenuItemHeight +
           kMenuSeparatorHeight + 2;
}

[[nodiscard]] Rect menu_rect() {
    return Rect{0, taskbar.m_y - menu_height(), kMenuWidth, menu_height()};
}

[[nodiscard]] Rect menu_item_rect(size_t index) {
    const Rect menu = menu_rect();
    int32_t y = menu.m_y + 1 + kMenuHeaderHeight + static_cast<int32_t>(index) * kMenuItemHeight;
    if (index >= first_power_item()) {
        y += kMenuSeparatorHeight;
    }
    return Rect{menu.m_x + 1, y, menu.m_width - 2, kMenuItemHeight};
}

[[nodiscard]] int32_t menu_item_at(Point p) {
    for (size_t i = 0; i < menu_count(); ++i) {
        if (menu_item_rect(i).contains(p)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

[[nodiscard]] Rect task_button_rect(size_t index) {
    if (task_count == 0) {
        return Rect{};
    }
    const auto count = static_cast<int32_t>(task_count);
    int32_t width = (task_area.m_width - (count - 1) * kTaskbarButtonGap) / count;
    width = width > kTaskbarButtonMaxWidth ? kTaskbarButtonMaxWidth : width;
    width = width < kTaskbarButtonMinWidth ? kTaskbarButtonMinWidth : width;
    const Rect button{task_area.m_x + static_cast<int32_t>(index) * (width + kTaskbarButtonGap),
                      task_area.m_y, width, task_area.m_height};
    return button.intersect(task_area);
}

void compute_layout(int32_t width, int32_t height) {
    screen = Rect{0, 0, width, height};
    taskbar = Rect{0, height - kTaskbarHeight, width, kTaskbarHeight};
    work_area = Rect{0, 0, width, height - kTaskbarHeight};
    start_button = Rect{kTaskbarPadding, taskbar.m_y + kTaskbarPadding, kStartButtonWidth,
                        kTaskbarHeight - 2 * kTaskbarPadding};
    const int32_t clock_width = Surface::text_width(kClockTemplate) + 2 * kTrayPadding;
    const int32_t info_width = Surface::text_width(kInfoTemplate) + 2 * kTrayPadding;
    tray_clock = Rect{width - clock_width, taskbar.m_y, clock_width, kTaskbarHeight};
    tray_info = Rect{tray_clock.m_x - info_width, taskbar.m_y, info_width, kTaskbarHeight};
    const int32_t task_left = start_button.right() + 2 * kTaskbarButtonGap;
    task_area = rect_from_edges(task_left, start_button.m_y, tray_info.m_x - kTaskbarButtonGap,
                                start_button.bottom());
}

void refresh_task_list() {
    task_count = wm::list_windows(lib::Span<wm::WindowSummary>{task_windows});
}

// ---- Clock and system information ------------------------------------------------------

constexpr lib::StringView kWeekdays[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
constexpr lib::StringView kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// Day of the week, 0 = Sunday (Sakamoto's method; Gregorian calendar).
[[nodiscard]] constexpr uint32_t weekday(uint32_t year, uint32_t month, uint32_t day) {
    constexpr uint32_t kOffsets[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 3) {
        year -= 1;
    }
    return (year + year / 4 - year / 100 + year / 400 + kOffsets[month - 1] + day) % 7;
}
static_assert(weekday(2026, 12, 12) == 6, "12 December 2026 is a Saturday");

void update_clock_text(uint64_t now_ms) {
    if (!clock_synced_once || now_ms - clock_sync_ms >= 60000) {
        clock_synced_once = true;
        clock_sync_ms = now_ms;
        drivers::rtc::DateTime time;
        if (drivers::rtc::read(time) == drivers::rtc::Status::kOk) {
            clock_base = time;
            clock_base_ms = now_ms;
            clock_valid = true;
        }
    }
    if (!clock_valid) {
        const uint64_t seconds = now_ms / 1000;
        clock_text.format("     up %02u:%02u:%02u", seconds / 3600, seconds / 60 % 60,
                          seconds % 60);
        return;
    }
    // The time of day from the last RTC reading plus the uptime since. The
    // date follows at the next reading, at most a minute after midnight.
    const uint64_t elapsed = (now_ms - clock_base_ms) / 1000;
    const uint64_t base_seconds = uint64_t{clock_base.m_hour} * 3600 +
                                  uint64_t{clock_base.m_minute} * 60 + clock_base.m_second;
    const uint64_t of_day = (base_seconds + elapsed) % 86400;
    const uint32_t day_of_week = weekday(clock_base.m_year, clock_base.m_month, clock_base.m_day);
    clock_text.format("%s %2u %s %02u:%02u:%02u", kWeekdays[day_of_week], clock_base.m_day,
                      kMonths[(clock_base.m_month - 1) % 12], of_day / 3600, of_day / 60 % 60,
                      of_day % 60);
}

void update_info_text() {
    sched::ThreadInfo idle;
    const uint64_t total = timer::ticks();
    uint64_t busy_percent = 0;
    if (sched::thread_info(0, idle)) {
        const uint64_t idle_delta = idle.m_cpu_ticks - last_idle_ticks;
        const uint64_t total_delta = total - last_total_ticks;
        if (total_delta != 0) {
            const uint64_t idle_percent = idle_delta * 100 / total_delta;
            busy_percent = idle_percent >= 100 ? 0 : 100 - idle_percent;
        }
        last_idle_ticks = idle.m_cpu_ticks;
    }
    last_total_ticks = total;

    const pmm::Stats memory = pmm::stats();
    const uint64_t free_bytes = memory.m_free_frames << mm::kFrameShift;
    const uint64_t managed = memory.m_available_bytes - memory.m_ignored_bytes;
    const uint64_t used = managed > free_bytes ? managed - free_bytes : 0;
    info_text.format("CPU %3u%%   RAM %4u/%4u MiB", busy_percent, used >> 20, managed >> 20);
}

// Once a second: new texts, and the tray redrawn if they changed.
void update_status(uint64_t now) {
    const uint64_t second = now / 1000;
    if (second == last_second) {
        return;
    }
    last_second = second;
    const lib::FixedString<40> old_clock = clock_text;
    const lib::FixedString<40> old_info = info_text;
    update_clock_text(now);
    update_info_text();
    if (!(old_clock == clock_text)) {
        display.invalidate(tray_clock);
    }
    if (!(old_info == info_text)) {
        display.invalidate(tray_info);
    }
}

// ---- Drawing the layers --------------------------------------------------------------

// Text with a one-pixel shadow below right, for text on the wallpaper.
void draw_shadowed_text(Surface& s, Point at, lib::StringView text, Color color, int32_t scale) {
    s.draw_text(Point{at.m_x + scale, at.m_y + scale}, text, kTextShadow, scale);
    s.draw_text(at, text, color, scale);
}

void draw_wallpaper(Surface& s) {
    const Wallpaper& paper = kWallpapers[wallpaper_index % kWallpaperCount];
    s.fill_gradient_v(work_area, paper.m_top, paper.m_bottom);

    // The system's mark and name, centred in the work area.
    const int32_t scale = work_area.m_width >= 1280 ? 6 : (work_area.m_width >= 1000 ? 5 : 3);
    const lib::StringView name = "VALKRYIE";
    const int32_t logo_size = 24 * scale;
    const int32_t name_width = Surface::text_width(name, scale);
    const int32_t name_height = Surface::text_height(scale);
    const int32_t block_height = logo_size + 8 + name_height + 12 + Surface::text_height();
    const int32_t top = work_area.m_y + (work_area.m_height - block_height) / 2;
    const int32_t center = work_area.m_x + work_area.m_width / 2;

    draw_icon(s, Icon::kLogo, Point{center - logo_size / 2, top}, logo_size);
    const Point name_at{center - name_width / 2, top + logo_size + 8};
    s.draw_text(Point{name_at.m_x + 3, name_at.m_y + 3}, name, paper.m_logo_shadow, scale);
    s.draw_text(name_at, name, paper.m_logo, scale);

    lib::FixedString<64> tagline;
    tagline.format("%s %s  -  x86_64  -  freestanding C++20", core::kOsName, core::kOsVersion);
    const int32_t tagline_width = Surface::text_width(tagline.view());
    s.draw_text(Point{center - tagline_width / 2, name_at.m_y + name_height + 12}, tagline.view(),
                paper.m_tagline);
}

void draw_desktop_icons(Surface& s) {
    for (size_t i = 0; i < icon_count(); ++i) {
        const Rect cell = icon_cell(i);
        if (!cell.intersects(s.clip())) {
            continue;
        }
        const Item item = icon_item(i);
        if (static_cast<int32_t>(i) == selected_icon) {
            s.blend_rect(cell.inset(2), kAccent, kSelectionAlpha);
            s.draw_rect(cell.inset(2), kAccentLight);
        }
        draw_icon(s, item.m_icon, Point{cell.m_x + (cell.m_width - kIconSize) / 2, cell.m_y + 8},
                  kIconSize);
        const lib::StringView label =
            item.m_label.substr(0, static_cast<size_t>(kIconLabelChars));
        const int32_t label_width = Surface::text_width(label);
        draw_shadowed_text(s, Point{cell.m_x + (cell.m_width - label_width) / 2,
                                    cell.m_y + 8 + kIconSize + 8},
                           label, kText, 1);
    }
}

void draw_start_button(Surface& s) {
    s.fill_rounded_rect(start_button, 4, menu_open ? kAccentDark : kAccent);
    const int32_t icon_y = start_button.m_y + (start_button.m_height - kSmallIconSize) / 2;
    draw_icon(s, Icon::kLogo, Point{start_button.m_x + 8, icon_y}, kSmallIconSize);
    const int32_t text_y = start_button.m_y + (start_button.m_height - Surface::text_height()) / 2;
    const Point text_at{start_button.m_x + 8 + kSmallIconSize + 8, text_y};
    s.draw_text(Point{text_at.m_x + 1, text_at.m_y + 1}, "Start", kTextShadow);
    s.draw_text(text_at, "Start", rgb(0xFF, 0xFF, 0xFF));
}

void draw_task_buttons(Surface& s) {
    for (size_t i = 0; i < task_count; ++i) {
        const Rect button = task_button_rect(i);
        if (button.empty() || !button.intersects(s.clip())) {
            continue;
        }
        const wm::WindowSummary& w = task_windows[i];
        const bool active = w.m_focused && !w.m_minimized;
        s.fill_rounded_rect(button, 3, active ? kTaskbarButtonActive : kTaskbarButton);
        if (active) {
            s.fill_rect(Rect{button.m_x + 4, button.bottom() - 2, button.m_width - 8, 2}, kAccent);
        }
        const ClipScope clip{s, button.inset(2)};
        const int32_t icon_y = button.m_y + (button.m_height - kSmallIconSize) / 2;
        draw_icon(s, w.m_icon, Point{button.m_x + 6, icon_y}, kSmallIconSize);
        size_t length = 0;
        while (length < wm::kMaxTitle && w.m_title[length] != '\0') {
            ++length;
        }
        const int32_t text_y = button.m_y + (button.m_height - Surface::text_height()) / 2;
        s.draw_text(Point{button.m_x + 6 + kSmallIconSize + 6, text_y},
                    lib::StringView{w.m_title, length}, w.m_minimized ? kTextDim : kText);
    }
}

void draw_tray(Surface& s) {
    s.draw_vline(tray_info.m_x, taskbar.m_y + 6, kTaskbarHeight - 12, kTraySeparator);
    s.draw_vline(tray_clock.m_x, taskbar.m_y + 6, kTaskbarHeight - 12, kTraySeparator);
    const int32_t text_y = taskbar.m_y + (kTaskbarHeight - Surface::text_height()) / 2;
    s.draw_text(Point{tray_info.m_x + kTrayPadding, text_y}, info_text.view(), kTextDim);
    s.draw_text(Point{tray_clock.m_x + kTrayPadding, text_y}, clock_text.view(), kText);
}

void draw_taskbar(Surface& s) {
    if (!taskbar.intersects(s.clip())) {
        return;
    }
    s.fill_gradient_v(taskbar, lighten(kTaskbar, 10), kTaskbar);
    s.draw_hline(taskbar.m_x, taskbar.m_y, taskbar.m_width, kTaskbarEdge);
    draw_start_button(s);
    draw_task_buttons(s);
    draw_tray(s);
}

void draw_menu(Surface& s) {
    const Rect menu = menu_rect();
    const Rect bounds{menu.m_x, menu.m_y, menu.m_width + kShadowOffset, menu.m_height};
    if (!menu_open || !bounds.intersects(s.clip())) {
        return;
    }
    s.blend_rect(Rect{menu.right(), menu.m_y + kShadowOffset, kShadowOffset,
                      menu.m_height - kShadowOffset},
                 kShadow, kShadowAlpha);
    s.fill_rect(menu, kMenuBackground);
    s.draw_rect(menu, kMenuEdge);

    // Header: the system's name on the accent colour.
    const Rect header{menu.m_x + 1, menu.m_y + 1, menu.m_width - 2, kMenuHeaderHeight};
    s.fill_gradient_h(header, kAccentDark, kAccent);
    draw_icon(s, Icon::kLogo, Point{header.m_x + 8, header.m_y + (header.m_height - 24) / 2}, 24);
    const int32_t title_y = header.m_y + (header.m_height - Surface::text_height()) / 2;
    const Point title_at{header.m_x + 8 + 24 + 8, title_y};
    s.draw_text(title_at, core::kOsName, rgb(0xFF, 0xFF, 0xFF));
    s.draw_text(Point{title_at.m_x + 1, title_at.m_y}, core::kOsName, rgb(0xFF, 0xFF, 0xFF));
    const int32_t version_width = Surface::text_width(core::kOsVersion);
    s.draw_text(Point{header.right() - version_width - 8, title_y}, core::kOsVersion,
                kAccentLight);

    for (size_t i = 0; i < menu_count(); ++i) {
        const Rect item_rect = menu_item_rect(i);
        if (i == first_power_item()) {
            s.draw_hline(item_rect.m_x + 8, item_rect.m_y - kMenuSeparatorHeight / 2 - 1,
                         item_rect.m_width - 16, kMenuSeparator);
        }
        const Item item = menu_item(i);
        if (static_cast<int32_t>(i) == menu_selection) {
            s.fill_rounded_rect(item_rect.inset(2), 3, kAccent);
        }
        const int32_t icon_y = item_rect.m_y + (item_rect.m_height - kSmallIconSize) / 2;
        draw_icon(s, item.m_icon, Point{item_rect.m_x + 10, icon_y}, kSmallIconSize);
        s.draw_text(Point{item_rect.m_x + 10 + kSmallIconSize + 10,
                          item_rect.m_y + (item_rect.m_height - Surface::text_height()) / 2},
                    item.m_label, kText);
    }
}

// One dirty rectangle, every layer from the bottom.
void compose(const Rect& clip) {
    Surface& back = display.back_buffer();
    const ClipScope scope{back, clip};
    draw_wallpaper(back);
    draw_desktop_icons(back);
    wm::compose_windows(back, clip);
    draw_taskbar(back);
    draw_menu(back);
    wm::compose_overlay(back, clip);
    draw_cursor(back, cursor);
}

// Draws what is dirty; false if nothing was.
bool render_frame() {
    display.take_dirty(frame_region);
    if (frame_region.empty()) {
        return false;
    }
    wm::prepare_frame();
    refresh_task_list();
    for (size_t i = 0; i < frame_region.size(); ++i) {
        compose(frame_region[i]);
    }
    for (size_t i = 0; i < frame_region.size(); ++i) {
        display.present(frame_region[i]);
    }
    return true;
}

// ---- Actions ------------------------------------------------------------------------

void invalidate_menu() {
    const Rect menu = menu_rect();
    display.invalidate(Rect{menu.m_x, menu.m_y, menu.m_width + kShadowOffset, menu.m_height});
    display.invalidate(start_button);
}

void close_menu() {
    if (menu_open) {
        menu_open = false;
        menu_selection = -1;
        invalidate_menu();
    }
}

void open_menu() {
    if (!menu_open) {
        menu_open = true;
        menu_selection = 0;
        invalidate_menu();
    }
}

void select_icon(int32_t icon) {
    if (icon == selected_icon) {
        return;
    }
    if (selected_icon >= 0) {
        display.invalidate(icon_cell(static_cast<size_t>(selected_icon)));
    }
    selected_icon = icon;
    if (icon >= 0) {
        display.invalidate(icon_cell(static_cast<size_t>(icon)));
    }
}

void launch(const App& app) {
    if (wm::open_window_count() >= wm::kMaxWindows) {
        log::warn("desktop: cannot start \"%s\": %u windows are open already", app.m_name,
                  wm::kMaxWindows);
        return;
    }
    if (app.m_entry == nullptr) {
        log::warn("desktop: cannot start \"%s\": no entry function", app.m_name);
        return;
    }
    // A process of its own, a child of process 0, which the desktop thread
    // belongs to (ROADMAP 8.1).
    proc::ProcessId pid = 0;
    sched::ThreadId id = 0;
    if (const proc::Status status = proc::spawn(app.m_name, app.m_entry, nullptr, pid, id);
        status != proc::Status::kOk) {
        log::warn("desktop: cannot start \"%s\": %s", app.m_name, proc::status_name(status));
    }
}

void run_action(const Action& action) {
    close_menu();
    switch (action.m_kind) {
    case ActionKind::kTerminal:
        wm::activate(terminal_window);
        break;
    case ActionKind::kApp:
        if (action.m_index < the_config.m_apps.size()) {
            launch(the_config.m_apps[action.m_index]);
        }
        break;
    case ActionKind::kReboot:
        if (the_config.m_reboot != nullptr) {
            the_config.m_reboot();
        }
        break;
    case ActionKind::kShutdown:
        if (the_config.m_shutdown != nullptr) {
            the_config.m_shutdown();
        }
        break;
    case ActionKind::kNone:
        break;
    }
}

// ---- Keyboard -----------------------------------------------------------------------

void menu_key(const drivers::KeyEvent& event) {
    using drivers::Key;
    const auto count = static_cast<int32_t>(menu_count());
    switch (event.m_key) {
    case Key::kUp:
        menu_selection = menu_selection <= 0 ? count - 1 : menu_selection - 1;
        invalidate_menu();
        break;
    case Key::kDown:
        menu_selection = menu_selection < 0 || menu_selection >= count - 1 ? 0 : menu_selection + 1;
        invalidate_menu();
        break;
    case Key::kEnter:
        if (menu_selection >= 0) {
            run_action(menu_item(static_cast<size_t>(menu_selection)).m_action);
        }
        break;
    case Key::kEscape:
        close_menu();
        break;
    default:
        break;
    }
}

void handle_key(const drivers::KeyEvent& event) {
    using drivers::Key;
    const bool ctrl = event.has(drivers::kModifierCtrl);
    const bool alt = event.has(drivers::kModifierAlt);
    if (event.m_pressed) {
        if (ctrl && event.m_key == Key::kEscape) {
            if (menu_open) {
                close_menu();
            } else {
                open_menu();
            }
            return;
        }
        if (alt && event.m_key == Key::kTab) {
            close_menu();
            wm::cycle_focus();
            return;
        }
        if (alt && event.m_key == Key::kF4) {
            wm::request_close(wm::focused());
            return;
        }
        if (menu_open) {
            menu_key(event);
            return;
        }
    }
    if (menu_open) {
        return;  // releases while the menu is open
    }
    wm::deliver_key(event);
}

// Handles every queued key; true if there was one.
bool process_keyboard() {
    if (the_config.m_keyboard == nullptr) {
        return false;
    }
    bool any = false;
    drivers::KeyEvent event;
    while (the_config.m_keyboard->poll(event)) {
        handle_key(event);
        any = true;
    }
    return any;
}

// ---- Mouse --------------------------------------------------------------------------

void taskbar_press(Point p) {
    if (start_button.contains(p)) {
        if (menu_open) {
            close_menu();
        } else {
            open_menu();
        }
        return;
    }
    refresh_task_list();
    for (size_t i = 0; i < task_count; ++i) {
        if (task_button_rect(i).contains(p)) {
            const wm::WindowSummary& w = task_windows[i];
            if (w.m_focused && !w.m_minimized) {
                wm::minimize(w.m_handle);
            } else {
                wm::activate(w.m_handle);
            }
            return;
        }
    }
}

void desktop_press(Point p) {
    const int32_t icon = icon_at(p);
    select_icon(icon);
    if (icon < 0) {
        last_icon_click = -1;
        return;
    }
    const uint64_t now = timer::uptime_ms();
    if (icon == last_icon_click && now - last_icon_click_ms <= kDoubleClickMs) {
        last_icon_click = -1;
        run_action(icon_item(static_cast<size_t>(icon)).m_action);
        return;
    }
    last_icon_click = icon;
    last_icon_click_ms = now;
}

void route_pointer(const wm::Pointer& p) {
    if (wm::has_capture()) {
        static_cast<void>(wm::handle_pointer(p));
        return;
    }
    const bool left_press = (p.m_pressed & drivers::kMouseLeft) != 0;
    if (menu_open) {
        const int32_t item = menu_item_at(p.m_position);
        if (p.m_moved && item >= 0 && item != menu_selection) {
            menu_selection = item;
            invalidate_menu();
        }
        if (p.m_pressed != 0) {
            if (menu_rect().contains(p.m_position)) {
                if (left_press && item >= 0) {
                    run_action(menu_item(static_cast<size_t>(item)).m_action);
                }
            } else {
                close_menu();  // the press closes the menu and goes no further
            }
        }
        return;
    }
    if (taskbar.contains(p.m_position)) {
        wm::clear_hover();
        if (left_press) {
            taskbar_press(p.m_position);
        }
        return;
    }
    if (wm::handle_pointer(p)) {
        return;
    }
    if (left_press) {
        desktop_press(p.m_position);
    }
}

// Mild acceleration: fast movements count double.
[[nodiscard]] int32_t accelerate(int32_t delta) {
    return delta > 6 || delta < -6 ? delta * 2 : delta;
}

[[nodiscard]] int32_t clamp(int32_t value, int32_t low, int32_t high) {
    return value < low ? low : (value > high ? high : value);
}

// Handles every complete mouse report; true if there was one.
bool process_mouse() {
    if (the_config.m_mouse == nullptr) {
        return false;
    }
    bool any = false;
    drivers::MouseEvent event;
    while (the_config.m_mouse->poll(event)) {
        any = true;
        const Point old = cursor;
        cursor.m_x = clamp(cursor.m_x + accelerate(event.m_dx), 0, screen.m_width - 1);
        cursor.m_y = clamp(cursor.m_y + accelerate(event.m_dy), 0, screen.m_height - 1);
        wm::Pointer pointer;
        pointer.m_position = cursor;
        pointer.m_buttons = event.m_buttons;
        pointer.m_pressed = static_cast<uint8_t>(event.m_buttons & ~held_buttons);
        pointer.m_released = static_cast<uint8_t>(held_buttons & ~event.m_buttons);
        pointer.m_wheel = event.m_wheel;
        pointer.m_moved = cursor != old;
        held_buttons = event.m_buttons;
        if (pointer.m_moved) {
            display.invalidate(cursor_rect(old));
            display.invalidate(cursor_rect(cursor));
        }
        route_pointer(pointer);
    }
    return any;
}

// ---- Waiting ----------------------------------------------------------------------------

// Whether input waits in a driver's queue. Interrupts off.
[[nodiscard]] bool input_waiting() {
    return (the_config.m_keyboard != nullptr && the_config.m_keyboard->has_input()) ||
           (the_config.m_mouse != nullptr && the_config.m_mouse->has_input());
}

// Milliseconds until the next timed change: the clock's next second, or the
// text cursor's next blink while the terminal window has the focus.
[[nodiscard]] uint64_t next_timed_change(uint64_t now) {
    uint64_t wait = 1000 - now % 1000;
    if (wm::focused() == terminal_window) {
        const uint64_t blink = terminal_screen.next_blink_ms(now);
        wait = blink < wait ? blink : wait;
    }
    return wait;
}

// Sleeps until input arrives, something is invalidated, or `ms` pass. The
// check and the sleep happen with interrupts off, so a wake-up between them
// is not lost (Display::wake() from the input IRQs, invalidate() from any thread).
void wait_for_work(uint64_t ms) {
    arch::disable_interrupts();
    if (!display.has_dirty() && !input_waiting()) {
        static_cast<void>(sched::wait_for(display.waiters(), ms));
    }
    arch::enable_interrupts();
}

// ---- The terminal window ------------------------------------------------------------

// Its wm::ResizeHandler: the text re-laid out, then the shell's line shown again.
void terminal_resized(wm::WindowHandle, Point size) {
    terminal_screen.resize(size);
    if (the_config.m_terminal_resized != nullptr) {
        the_config.m_terminal_resized();
    }
}

// ---- Start-up -------------------------------------------------------------------------

// The terminal window: up to 80 x 30 cells, as many as fit, right of the icons.
// It can be moved, resized, maximized and minimized, but not closed.
[[nodiscard]] bool create_terminal() {
    const int32_t chrome_width = 2 * kBorder + 2 * TerminalScreen::kPadding;
    const int32_t chrome_height = 2 * kBorder + kTitleBarHeight + 2 * TerminalScreen::kPadding;
    const int32_t room_width = work_area.m_width - chrome_width - 2 * kDesktopMargin;
    const int32_t room_height = work_area.m_height - chrome_height - 2 * kDesktopMargin;
    if (room_width < static_cast<int32_t>(20 * kGlyphWidth) ||
        room_height < static_cast<int32_t>(5 * kGlyphHeight)) {
        return false;
    }
    size_t columns = static_cast<size_t>(room_width) / kGlyphWidth;
    size_t rows = static_cast<size_t>(room_height) / kGlyphHeight;
    columns = columns < kTerminalMaxColumns ? columns : kTerminalMaxColumns;
    rows = rows < kTerminalMaxRows ? rows : kTerminalMaxRows;

    const Point client = TerminalScreen::client_size(columns, rows);
    const Rect frame = wm::frame_for_client(Point{}, client.m_x, client.m_y);
    const int32_t icons_right = icon_cell(icon_count() - 1).right() + kDesktopMargin;
    int32_t x = (work_area.m_width - frame.m_width) / 2;
    x = x < icons_right && icons_right + frame.m_width <= work_area.m_width ? icons_right : x;
    const int32_t y = (work_area.m_height - frame.m_height) / 2;

    wm::WindowSpec spec;
    spec.m_title = "Terminal";
    spec.m_x = x;
    spec.m_y = y;
    spec.m_width = client.m_x;
    spec.m_height = client.m_y;
    spec.m_flags = wm::kFlagMinimizable | wm::kFlagResizable;
    spec.m_background = kTerminalBackground;
    spec.m_icon = Icon::kTerminal;
    spec.m_key_handler = the_config.m_terminal_keys;
    spec.m_resize_handler = &terminal_resized;
    if (wm::create(spec, terminal_window) != wm::Status::kOk) {
        return false;
    }
    if (!terminal_screen.init(terminal_window, columns, rows)) {
        static_cast<void>(wm::destroy(terminal_window));
        terminal_window = wm::kNoWindow;
        return false;
    }
    return true;
}

}  // namespace

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNoFramebuffer:
        return "no framebuffer";
    case Status::kNoBackBuffer:
        return "no contiguous memory for the back buffer";
    case Status::kNoTerminalWindow:
        return "cannot create the terminal window";
    }
    return "unknown status";
}

Status init(drivers::fb::Framebuffer& framebuffer, const Config& config) {
    if (initialized) {
        return Status::kOk;
    }
    if (!framebuffer.ready()) {
        return Status::kNoFramebuffer;
    }
    the_config = config;
    if (!display.init(framebuffer)) {
        return Status::kNoBackBuffer;
    }
    compute_layout(display.width(), display.height());
    wm::init(display, work_area, taskbar);
    if (!create_terminal()) {
        return Status::kNoTerminalWindow;
    }

    // The console moves into the terminal window, with a hint for the keys.
    if (the_config.m_console != nullptr) {
        console::Console& console = *the_config.m_console;
        console.attach(terminal_screen);
        const console::Color fg = console.foreground();
        const console::Color bg = console.background();
        console.set_color(console::Color::kLightCyan, bg);
        console.write("Ctrl+Esc: start menu   Alt+Tab: next window   Alt+F4: close window\n");
        console.set_color(fg, bg);
    }

    cursor = Point{screen.m_width / 2, screen.m_height / 2};
    update_clock_text(timer::uptime_ms());
    update_info_text();
    display.invalidate_all();
    initialized = true;
    return Status::kOk;
}

bool ready() {
    return initialized;
}

void wake() {
    if (initialized) {
        display.wake();
    }
}

void run(void*) {
    if (!initialized) {
        return;
    }
    display.invalidate_all();
    for (;;) {
        wm::reap();
        const bool keys = process_keyboard();
        const bool pointer = process_mouse();
        const uint64_t now = timer::uptime_ms();
        update_status(now);
        if (take_wallpaper_change()) {
            display.invalidate(work_area);
        }
        terminal_screen.update_cursor(now, wm::focused() == terminal_window);
        const bool drew = render_frame();
        if (keys || pointer || drew || wm::has_capture()) {
            // Busy: at most one frame per tick, so a stream of input or of
            // window updates cannot take the CPU from the threads behind them.
            sched::sleep_ms(kFrameMs);
        } else {
            wait_for_work(next_timed_change(now));
        }
    }
}

bool set_wallpaper(uint32_t index) {
    if (index >= kWallpaperCount) {
        return false;
    }
    {
        const arch::InterruptGuard guard;
        wallpaper_index = index;
        wallpaper_changed = true;
    }
    wake();
    return true;
}

uint32_t wallpaper() {
    return wallpaper_index;
}

lib::StringView wallpaper_name(uint32_t index) {
    return index < kWallpaperCount ? kWallpapers[index].m_name : lib::StringView{};
}

bool wallpaper_colors(uint32_t index, Color& top, Color& bottom) {
    if (index >= kWallpaperCount) {
        return false;
    }
    top = kWallpapers[index].m_top;
    bottom = kWallpapers[index].m_bottom;
    return true;
}

Info info() {
    Info result;
    result.m_width = display.width();
    result.m_height = display.height();
    result.m_back_buffer_bytes = display.back_buffer_bytes();
    result.m_terminal_columns = terminal_screen.columns();
    result.m_terminal_rows = terminal_screen.rows();
    return result;
}

}  // namespace valk::gfx::desktop
