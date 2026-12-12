#pragma once

// Linear framebuffer driver (ROADMAP 3.2, ARCHITECTURE.md §7): pixel drawing on
// the RGB framebuffer that GRUB set up. It honours the pitch (bytes per row,
// which may exceed width * bytes per pixel) and the pixel format (16, 24 or 32
// bits per pixel, with the colour fields where the mode puts them).
//
// The driver gets the framebuffer already mapped, with its size: drivers do not
// translate addresses (ARCHITECTURE.md §7). Every write is a volatile store at
// an offset checked against that size: drawing outside the framebuffer is
// clipped, never a stray write.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::fb {

// One colour component in a pixel: its lowest bit and its width in bits.
struct ColorChannel {
    uint8_t m_position = 0;
    uint8_t m_size = 0;
};

// The mode, as the boot loader reports it.
struct Format {
    uint32_t m_width = 0;   // pixels
    uint32_t m_height = 0;  // pixels
    uint32_t m_pitch = 0;   // bytes per row
    uint8_t m_bpp = 0;      // bits per pixel
    ColorChannel m_red;
    ColorChannel m_green;
    ColorChannel m_blue;
};

// A colour with 8 bits per component.
struct Rgb {
    uint8_t m_red = 0;
    uint8_t m_green = 0;
    uint8_t m_blue = 0;
};

// A colour in the framebuffer's own format (Framebuffer::pack()), in the low
// bytes_per_pixel() bytes.
using Pixel = uint32_t;

enum class Status : uint8_t {
    kOk,
    kUnsupportedDepth,  // not 16, 24 or 32 bits per pixel
    kBadGeometry,       // no pixels, or a pitch shorter than a row of pixels
    kBadChannel,        // a colour field empty, wider than 8 bits, or outside the pixel
    kBufferTooSmall,    // the mapped size is less than pitch * height
};

[[nodiscard]] lib::StringView status_name(Status status);

// Checks `format` without touching memory: the size of the buffer it needs
// is pitch * height. kOk if the driver can draw in that format.
[[nodiscard]] Status check_format(const Format& format);

class Framebuffer {
public:
    constexpr Framebuffer() = default;

    Framebuffer(const Framebuffer&) = delete;
    Framebuffer& operator=(const Framebuffer&) = delete;

    // Takes the mapped framebuffer, `size` bytes at `base`, in `format`. Until
    // a successful init() every drawing call does nothing.
    [[nodiscard]] Status init(volatile uint8_t* base, size_t size, const Format& format);

    [[nodiscard]] bool ready() const { return m_base != nullptr; }
    [[nodiscard]] uint32_t width() const { return m_format.m_width; }
    [[nodiscard]] uint32_t height() const { return m_format.m_height; }
    [[nodiscard]] uint32_t pitch() const { return m_format.m_pitch; }
    [[nodiscard]] uint8_t bpp() const { return m_format.m_bpp; }

    // `color` in the framebuffer's format: each component scaled to its field.
    [[nodiscard]] Pixel pack(Rgb color) const;

    // Outside the framebuffer: nothing is drawn.
    void put_pixel(uint32_t x, uint32_t y, Pixel pixel);

    // The rectangle clipped to the framebuffer.
    void fill_rect(uint32_t x, uint32_t y, uint32_t width, uint32_t height, Pixel pixel);

    // A one-bit-per-pixel bitmap, 8 pixels wide, one byte per row from the top,
    // bit 7 the leftmost pixel: set bits in `fg`, clear bits in `bg`. Clipped.
    void draw_bitmap8(uint32_t x, uint32_t y, lib::Span<const uint8_t> rows, Pixel fg, Pixel bg);

    // Copies `pixels`, colours in 0x00RRGGBB form, into row `y` from column
    // `x`, each converted to the mode's format; clipped. The GUI's display
    // presents its back buffer with it (ROADMAP 6.4). A 32 bpp mode with that
    // very layout takes the pixels as they are.
    void write_rgb_row(uint32_t x, uint32_t y, lib::Span<const uint32_t> pixels);

private:
    // The byte offset of pixel (x, y). Precondition: x < width, y < height.
    [[nodiscard]] size_t offset_of(uint32_t x, uint32_t y) const;

    // One pixel at byte `offset`. Precondition: offset + bytes per pixel <= m_size.
    void store(size_t offset, Pixel pixel);

    volatile uint8_t* m_base = nullptr;
    size_t m_size = 0;
    Format m_format;
    uint8_t m_bytes_per_pixel = 0;
    bool m_aligned_base = false;  // base 4-byte aligned: aligned pixels take one store
    bool m_xrgb8888 = false;      // 32 bpp with red at 16, green at 8, blue at 0
};

}  // namespace valk::drivers::fb
