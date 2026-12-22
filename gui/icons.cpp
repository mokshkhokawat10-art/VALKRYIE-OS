// Icons and the mouse pointer (ROADMAP 6.2). Each icon is a few shapes on a
// 32-unit grid that Grid scales to the requested size. The pointer is a small
// bitmap, kept as text like the font: 'X' outline, 'W' fill, '.' transparent.

#include "gui/icons.hpp"

#include <stddef.h>
#include <stdint.h>

#include "gui/color.hpp"
#include "lib/string_view.hpp"

namespace valk::gfx {

namespace {

constexpr int32_t kUnits = 32;

// Grid units to pixels for one icon.
class Grid {
public:
    Grid(Surface& surface, Point at, int32_t size) : m_surface(surface), m_at(at), m_size(size) {}

    [[nodiscard]] int32_t x(int32_t u) const { return m_at.m_x + u * m_size / kUnits; }
    [[nodiscard]] int32_t y(int32_t u) const { return m_at.m_y + u * m_size / kUnits; }
    [[nodiscard]] Point point(int32_t ux, int32_t uy) const { return Point{x(ux), y(uy)}; }
    // A length of `u` units, at least one pixel.
    [[nodiscard]] int32_t length(int32_t u) const {
        const int32_t pixels = u * m_size / kUnits;
        return pixels < 1 ? 1 : pixels;
    }

    // Units [ux0, ux1) x [uy0, uy1).
    void fill(int32_t ux0, int32_t uy0, int32_t ux1, int32_t uy1, Color color) {
        m_surface.fill_rect(rect_from_edges(x(ux0), y(uy0), x(ux1), y(uy1)), color);
    }

    void rounded(int32_t ux0, int32_t uy0, int32_t ux1, int32_t uy1, int32_t radius,
                 Color color) {
        m_surface.fill_rounded_rect(rect_from_edges(x(ux0), y(uy0), x(ux1), y(uy1)),
                                    length(radius), color);
    }

    void disc(int32_t ux, int32_t uy, int32_t radius, Color color) {
        m_surface.fill_circle(point(ux, uy), length(radius), color);
    }

    void triangle(Point a, Point b, Point c, Color color) {
        m_surface.fill_triangle(point(a.m_x, a.m_y), point(b.m_x, b.m_y), point(c.m_x, c.m_y),
                                color);
    }

    // A line `thickness` units wide (at least one pixel).
    void line(Point from, Point to, int32_t thickness, Color color) {
        const int32_t brush = length(thickness);
        const Point a = point(from.m_x, from.m_y);
        const Point b = point(to.m_x, to.m_y);
        for (int32_t dy = 0; dy < brush; ++dy) {
            for (int32_t dx = 0; dx < brush; ++dx) {
                m_surface.draw_line(Point{a.m_x + dx, a.m_y + dy}, Point{b.m_x + dx, b.m_y + dy},
                                    color);
            }
        }
    }

private:
    Surface& m_surface;
    Point m_at;
    int32_t m_size;
};

constexpr Color kWhite = rgb(0xFF, 0xFF, 0xFF);
constexpr Color kFrame = rgb(0x94, 0xA3, 0xB8);
constexpr Color kScreen = rgb(0x0B, 0x12, 0x20);
constexpr Color kStrip = rgb(0x33, 0x41, 0x55);
constexpr Color kGreen = rgb(0x4A, 0xDE, 0x80);
constexpr Color kBlue = rgb(0x3B, 0x82, 0xF6);
constexpr Color kBlueLight = rgb(0x93, 0xC5, 0xFD);
constexpr Color kBlueMid = rgb(0x60, 0xA5, 0xFA);
constexpr Color kCyan = rgb(0x22, 0xD3, 0xEE);
constexpr Color kRed = rgb(0xDC, 0x26, 0x26);
constexpr Color kAmber = rgb(0xD9, 0x77, 0x06);
constexpr Color kPaper = rgb(0xF1, 0xF5, 0xF9);
constexpr Color kInk = rgb(0x94, 0xA3, 0xB8);

void draw_application(Grid& g) {
    g.rounded(2, 4, 30, 28, 2, kFrame);
    g.fill(3, 5, 29, 10, kBlue);
    g.fill(3, 10, 29, 27, kPaper);
    g.fill(6, 14, 22, 16, kInk);
    g.fill(6, 19, 26, 21, kInk);
    g.fill(6, 24, 18, 26, kInk);
}

void draw_terminal(Grid& g) {
    g.rounded(2, 4, 30, 28, 3, kFrame);
    g.rounded(3, 5, 29, 27, 2, kScreen);
    g.fill(3, 6, 29, 9, kStrip);
    g.line(Point{7, 13}, Point{11, 17}, 2, kGreen);
    g.line(Point{11, 17}, Point{7, 21}, 2, kGreen);
    g.fill(14, 20, 22, 22, kGreen);
}

void draw_monitor(Grid& g) {
    g.rounded(2, 4, 30, 28, 3, kFrame);
    g.rounded(3, 5, 29, 27, 2, kScreen);
    g.fill(6, 18, 9, 25, kBlue);
    g.fill(11, 14, 14, 25, kBlueMid);
    g.fill(16, 20, 19, 25, kBlue);
    g.fill(21, 11, 24, 25, kBlueLight);
    g.line(Point{5, 15}, Point{10, 11}, 1, kCyan);
    g.line(Point{10, 11}, Point{15, 14}, 1, kCyan);
    g.line(Point{15, 14}, Point{20, 8}, 1, kCyan);
    g.line(Point{20, 8}, Point{26, 10}, 1, kCyan);
}

void draw_about(Grid& g) {
    g.disc(16, 16, 14, kBlue);
    g.disc(16, 9, 2, kWhite);
    g.fill(12, 13, 18, 15, kWhite);
    g.fill(14, 13, 18, 24, kWhite);
    g.fill(12, 23, 20, 25, kWhite);
}

void draw_power(Grid& g) {
    g.disc(16, 16, 14, kRed);
    g.disc(16, 17, 9, kWhite);
    g.disc(16, 17, 6, kRed);
    g.fill(13, 4, 19, 14, kRed);
    g.fill(15, 5, 17, 17, kWhite);
}

void draw_reboot(Grid& g) {
    g.disc(16, 16, 14, kAmber);
    g.disc(16, 16, 9, kWhite);
    g.disc(16, 16, 6, kAmber);
    g.fill(16, 4, 27, 16, kAmber);
    g.triangle(Point{15, 3}, Point{15, 13}, Point{22, 8}, kWhite);
}

void draw_logo(Grid& g) {
    g.triangle(Point{3, 5}, Point{11, 5}, Point{16, 27}, kBlueLight);
    g.triangle(Point{29, 5}, Point{21, 5}, Point{16, 27}, kBlue);
    g.triangle(Point{13, 5}, Point{19, 5}, Point{16, 13}, kBlueMid);
}

constexpr Color kFolderTab = rgb(0xD9, 0x9A, 0x1E);
constexpr Color kFolderBody = rgb(0xF5, 0xC1, 0x4E);

void draw_folder(Grid& g) {
    g.rounded(2, 6, 14, 12, 2, kFolderTab);
    g.rounded(2, 9, 30, 27, 2, kFolderTab);
    g.rounded(2, 11, 30, 27, 2, kFolderBody);
}

void draw_file(Grid& g) {
    g.fill(7, 3, 20, 29, kPaper);
    g.fill(20, 10, 25, 29, kPaper);
    g.triangle(Point{20, 3}, Point{20, 10}, Point{25, 10}, kInk);
    g.fill(10, 14, 22, 16, kInk);
    g.fill(10, 19, 22, 21, kInk);
    g.fill(10, 24, 18, 26, kInk);
}

void draw_settings(Grid& g) {
    g.fill(14, 2, 18, 30, kFrame);
    g.fill(2, 14, 30, 18, kFrame);
    g.line(Point{6, 6}, Point{24, 24}, 4, kFrame);
    g.line(Point{24, 6}, Point{6, 24}, 4, kFrame);
    g.disc(16, 16, 10, kFrame);
    g.disc(16, 16, 4, kScreen);
}

void draw_system_info(Grid& g) {
    for (int32_t i = 0; i < 4; ++i) {
        const int32_t at = 10 + 4 * i;
        g.fill(at, 4, at + 2, 8, kFrame);
        g.fill(at, 24, at + 2, 28, kFrame);
        g.fill(4, at, 8, at + 2, kFrame);
        g.fill(24, at, 28, at + 2, kFrame);
    }
    g.rounded(7, 7, 25, 25, 2, kBlue);
    g.fill(11, 11, 21, 21, kBlueLight);
}

void draw_applications(Grid& g) {
    g.rounded(4, 4, 14, 14, 2, kBlue);
    g.rounded(18, 4, 28, 14, 2, kGreen);
    g.rounded(4, 18, 14, 28, 2, kAmber);
    g.rounded(18, 18, 28, 28, 2, kCyan);
}

constexpr Color kCircuitBoard = rgb(0x15, 0x80, 0x3D);
constexpr Color kContactGold = rgb(0xEA, 0xB3, 0x08);

// ROADMAP 10.10: an expansion card, for the Device Manager. Its bracket on the
// left, the board with a chip, the gold contacts of its edge connector below.
void draw_hardware(Grid& g) {
    g.fill(3, 3, 6, 29, kFrame);
    g.fill(2, 3, 9, 5, kFrame);
    g.rounded(6, 6, 30, 23, 2, kCircuitBoard);
    for (int32_t i = 0; i < 5; ++i) {
        const int32_t at = 11 + 4 * i;
        g.fill(at, 23, at + 2, 27, kContactGold);
    }
    g.fill(14, 9, 25, 19, kScreen);
    for (int32_t i = 0; i < 4; ++i) {
        const int32_t at = 15 + 3 * i;
        g.fill(at, 8, at + 1, 9, kPaper);
        g.fill(at, 19, at + 1, 20, kPaper);
    }
    g.fill(8, 9, 11, 12, kContactGold);
    g.fill(8, 15, 11, 18, kGreen);
}

// Three machines on one wire (ROADMAP 12.11).
void draw_network(Grid& g) {
    g.fill(15, 13, 17, 19, kPaper);
    g.fill(7, 17, 25, 19, kPaper);
    g.fill(7, 17, 9, 22, kPaper);
    g.fill(23, 17, 25, 22, kPaper);
    g.rounded(9, 3, 23, 14, 2, kFrame);
    g.fill(11, 5, 21, 12, kScreen);
    g.rounded(2, 21, 14, 30, 2, kFrame);
    g.fill(4, 23, 12, 28, kGreen);
    g.rounded(18, 21, 30, 30, 2, kFrame);
    g.fill(20, 23, 28, 28, kGreen);
}

// clang-format off
constexpr lib::StringView kCursorSheet[kCursorHeight] = {
    "X...........",
    "XX..........",
    "XWX.........",
    "XWWX........",
    "XWWWX.......",
    "XWWWWX......",
    "XWWWWWX.....",
    "XWWWWWWX....",
    "XWWWWWWWX...",
    "XWWWWWWWWX..",
    "XWWWWWWWWWX.",
    "XWWWWWWXXXXX",
    "XWWWXWWX....",
    "XWWXXWWX....",
    "XWX..XWWX...",
    "XX...XWWX...",
    "X.....XWWX..",
    "......XWWX..",
    ".......XX...",
};
// clang-format on

consteval bool cursor_sheet_is_well_formed() {
    for (const lib::StringView row : kCursorSheet) {
        if (row.size() != static_cast<size_t>(kCursorWidth)) {
            return false;
        }
        for (const char c : row) {
            if (c != 'X' && c != 'W' && c != '.') {
                return false;
            }
        }
    }
    return true;
}
static_assert(cursor_sheet_is_well_formed(), "every pointer row is kCursorWidth of X, W or .");

constexpr Color kCursorOutline = rgb(0x00, 0x00, 0x00);
constexpr Color kCursorFill = rgb(0xFF, 0xFF, 0xFF);

}  // namespace

void draw_icon(Surface& surface, Icon icon, Point at, int32_t size) {
    if (size <= 0 || !Rect{at.m_x, at.m_y, size, size}.intersects(surface.clip())) {
        return;
    }
    Grid grid{surface, at, size};
    switch (icon) {
    case Icon::kApplication:
        draw_application(grid);
        return;
    case Icon::kTerminal:
        draw_terminal(grid);
        return;
    case Icon::kMonitor:
        draw_monitor(grid);
        return;
    case Icon::kAbout:
        draw_about(grid);
        return;
    case Icon::kPower:
        draw_power(grid);
        return;
    case Icon::kReboot:
        draw_reboot(grid);
        return;
    case Icon::kLogo:
        draw_logo(grid);
        return;
    case Icon::kFolder:
        draw_folder(grid);
        return;
    case Icon::kFile:
        draw_file(grid);
        return;
    case Icon::kSettings:
        draw_settings(grid);
        return;
    case Icon::kSystemInfo:
        draw_system_info(grid);
        return;
    case Icon::kHardware:
        draw_hardware(grid);
        return;
    case Icon::kNetwork:
        draw_network(grid);
        return;
    case Icon::kApplications:
        draw_applications(grid);
        return;
    }
    draw_application(grid);
}

void draw_cursor(Surface& surface, Point hot_spot) {
    if (!cursor_rect(hot_spot).intersects(surface.clip())) {
        return;
    }
    for (int32_t y = 0; y < kCursorHeight; ++y) {
        const lib::StringView row = kCursorSheet[y];
        for (int32_t x = 0; x < kCursorWidth; ++x) {
            const char c = row[static_cast<size_t>(x)];
            if (c != '.') {
                surface.put_pixel(hot_spot.m_x + x, hot_spot.m_y + y,
                                  c == 'X' ? kCursorOutline : kCursorFill);
            }
        }
    }
}

}  // namespace valk::gfx
