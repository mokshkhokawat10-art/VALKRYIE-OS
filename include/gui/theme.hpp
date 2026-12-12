#pragma once

// The desktop's visual design (ROADMAP 6.1, ARCHITECTURE.md §10): one palette and
// one set of metrics, used by the window manager and the desktop alike, so the
// look is changed here and nowhere else. A dark theme with a blue accent; the
// metrics are in pixels and suit 800x600 up to 1920x1200.

#include <stdint.h>

#include "gui/color.hpp"

namespace valk::gfx::theme {

// ---- Palette -----------------------------------------------------------------------------

// Wallpaper: a vertical gradient with the system's name in a lighter tone.
inline constexpr Color kWallpaperTop = rgb(0x0B, 0x16, 0x28);
inline constexpr Color kWallpaperBottom = rgb(0x1D, 0x4D, 0x6B);
inline constexpr Color kWallpaperLogo = rgb(0x2E, 0x62, 0x86);
inline constexpr Color kWallpaperLogoShadow = rgb(0x08, 0x12, 0x20);
inline constexpr Color kWallpaperTagline = rgb(0x5B, 0x86, 0xA6);

// Accent: focused title bars, the start button, selections, highlights.
inline constexpr Color kAccent = rgb(0x3B, 0x82, 0xF6);
inline constexpr Color kAccentDark = rgb(0x1D, 0x4E, 0xD8);
inline constexpr Color kAccentLight = rgb(0x93, 0xC5, 0xFD);

// Text.
inline constexpr Color kText = rgb(0xE5, 0xE7, 0xEB);
inline constexpr Color kTextDim = rgb(0x9C, 0xA3, 0xAF);
inline constexpr Color kTextShadow = rgb(0x00, 0x00, 0x00);

// Taskbar and start menu.
inline constexpr Color kTaskbar = rgb(0x0F, 0x15, 0x22);
inline constexpr Color kTaskbarEdge = rgb(0x33, 0x41, 0x55);
inline constexpr Color kTaskbarButton = rgb(0x1E, 0x29, 0x3B);
inline constexpr Color kTaskbarButtonActive = rgb(0x33, 0x41, 0x55);
inline constexpr Color kTaskbarButtonEdge = rgb(0x47, 0x55, 0x69);
inline constexpr Color kTraySeparator = rgb(0x33, 0x41, 0x55);
inline constexpr Color kMenuBackground = rgb(0x1A, 0x22, 0x33);
inline constexpr Color kMenuEdge = rgb(0x47, 0x55, 0x69);
inline constexpr Color kMenuSeparator = rgb(0x33, 0x41, 0x55);

// Windows.
inline constexpr Color kWindowOutline = rgb(0x05, 0x08, 0x0E);
inline constexpr Color kWindowBorderActive = rgb(0x2B, 0x4C, 0x8C);
inline constexpr Color kWindowBorderInactive = rgb(0x2A, 0x31, 0x3E);
inline constexpr Color kTitleActiveLeft = rgb(0x1D, 0x4E, 0xD8);
inline constexpr Color kTitleActiveRight = rgb(0x3B, 0x82, 0xF6);
inline constexpr Color kTitleInactiveLeft = rgb(0x2A, 0x31, 0x3E);
inline constexpr Color kTitleInactiveRight = rgb(0x37, 0x41, 0x51);
inline constexpr Color kTitleTextActive = rgb(0xFF, 0xFF, 0xFF);
inline constexpr Color kTitleTextInactive = rgb(0x9C, 0xA3, 0xAF);
inline constexpr Color kTitleButtonHover = rgb(0xFF, 0xFF, 0xFF);  // blended at kHoverAlpha
inline constexpr Color kCloseButtonHover = rgb(0xDC, 0x26, 0x26);
inline constexpr Color kClientBackground = rgb(0x17, 0x1C, 0x26);
inline constexpr Color kShadow = rgb(0x00, 0x00, 0x00);
inline constexpr Color kResizeOutline = rgb(0x93, 0xC5, 0xFD);

inline constexpr uint8_t kHoverAlpha = 56;       // a hovered title button
inline constexpr uint8_t kShadowAlpha = 72;      // a window's drop shadow
inline constexpr uint8_t kSelectionAlpha = 96;   // a selected desktop icon

// ---- Metrics (pixels) --------------------------------------------------------------------

// Window frame: kBorder on every side, the title bar under the top border.
// The client area is what is left.
inline constexpr int32_t kBorder = 3;
inline constexpr int32_t kTitleBarHeight = 24;
inline constexpr int32_t kTitleTextInset = 8;  // title text from the title bar's left edge
inline constexpr int32_t kTitleButtonWidth = 22;
inline constexpr int32_t kTitleButtonHeight = 18;
inline constexpr int32_t kTitleButtonGap = 2;
inline constexpr int32_t kTitleButtonMargin = 3;  // from the title bar's right edge
inline constexpr int32_t kShadowOffset = 5;       // drop shadow, right and below
inline constexpr int32_t kResizeCorner = 16;      // this close to a corner: resize both ways
inline constexpr int32_t kResizeGrab = 4;         // extra grab width outside the frame's edges
inline constexpr int32_t kMinClientWidth = 160;
inline constexpr int32_t kMinClientHeight = 64;
inline constexpr int32_t kKeepVisible = 48;       // a moved window keeps this much on screen
inline constexpr int32_t kCascadeStart = 96;      // first automatic window position
inline constexpr int32_t kCascadeStep = 28;

// Taskbar along the bottom edge.
inline constexpr int32_t kTaskbarHeight = 32;
inline constexpr int32_t kTaskbarPadding = 4;
inline constexpr int32_t kStartButtonWidth = 88;
inline constexpr int32_t kTaskbarButtonMaxWidth = 176;
inline constexpr int32_t kTaskbarButtonMinWidth = 64;
inline constexpr int32_t kTaskbarButtonGap = 4;
inline constexpr int32_t kTrayPadding = 10;

// Start menu, above the start button.
inline constexpr int32_t kMenuWidth = 220;
inline constexpr int32_t kMenuHeaderHeight = 34;
inline constexpr int32_t kMenuItemHeight = 28;
inline constexpr int32_t kMenuSeparatorHeight = 9;

// Desktop icons, in a column from the top left.
inline constexpr int32_t kIconSize = 32;
inline constexpr int32_t kSmallIconSize = 16;
inline constexpr int32_t kDesktopMargin = 14;
inline constexpr int32_t kDesktopIconCellWidth = 88;
inline constexpr int32_t kDesktopIconCellHeight = 76;

// Input timing.
inline constexpr uint64_t kDoubleClickMs = 450;

}  // namespace valk::gfx::theme
