#include "drivers/framebuffer.hpp"

#include <stddef.h>
#include <stdint.h>

namespace valk::drivers::fb {

namespace {

constexpr uint8_t kBitsPerComponent = 8;  // Rgb

[[nodiscard]] bool channel_fits(ColorChannel channel, uint8_t bpp) {
    return channel.m_size > 0 && channel.m_size <= kBitsPerComponent &&
           channel.m_position + channel.m_size <= bpp;
}

// An 8-bit component scaled down to the field's width and moved into place.
// Precondition: channel_fits().
[[nodiscard]] Pixel place(uint8_t value, ColorChannel channel) {
    return static_cast<Pixel>(value >> (kBitsPerComponent - channel.m_size))
           << channel.m_position;
}

}  // namespace

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kUnsupportedDepth:
        return "unsupported bits per pixel";
    case Status::kBadGeometry:
        return "bad width, height or pitch";
    case Status::kBadChannel:
        return "unsupported colour fields";
    case Status::kBufferTooSmall:
        return "mapped buffer smaller than pitch * height";
    }
    return "unknown status";
}

Status check_format(const Format& format) {
    if (format.m_bpp != 16 && format.m_bpp != 24 && format.m_bpp != 32) {
        return Status::kUnsupportedDepth;
    }
    const uint64_t row_bytes = uint64_t{format.m_width} * (format.m_bpp / 8);
    if (format.m_width == 0 || format.m_height == 0 || format.m_pitch < row_bytes) {
        return Status::kBadGeometry;
    }
    if (!channel_fits(format.m_red, format.m_bpp) || !channel_fits(format.m_green, format.m_bpp) ||
        !channel_fits(format.m_blue, format.m_bpp)) {
        return Status::kBadChannel;
    }
    return Status::kOk;
}

Status Framebuffer::init(volatile uint8_t* base, size_t size, const Format& format) {
    m_base = nullptr;
    if (const Status status = check_format(format); status != Status::kOk) {
        return status;
    }
    if (base == nullptr || size < uint64_t{format.m_pitch} * format.m_height) {
        return Status::kBufferTooSmall;
    }
    m_format = format;
    m_size = size;
    m_bytes_per_pixel = static_cast<uint8_t>(format.m_bpp / 8);
    // Aligned pixels take one wide store; that needs an aligned base.
    m_aligned_base = (reinterpret_cast<uintptr_t>(base) & 3) == 0;
    m_xrgb8888 = format.m_bpp == 32 && format.m_red.m_position == 16 &&
                 format.m_red.m_size == 8 && format.m_green.m_position == 8 &&
                 format.m_green.m_size == 8 && format.m_blue.m_position == 0 &&
                 format.m_blue.m_size == 8;
    m_base = base;
    return Status::kOk;
}

Pixel Framebuffer::pack(Rgb color) const {
    if (!ready()) {
        return 0;
    }
    return place(color.m_red, m_format.m_red) | place(color.m_green, m_format.m_green) |
           place(color.m_blue, m_format.m_blue);
}

void Framebuffer::put_pixel(uint32_t x, uint32_t y, Pixel pixel) {
    if (!ready() || x >= m_format.m_width || y >= m_format.m_height) {
        return;
    }
    store(offset_of(x, y), pixel);
}

void Framebuffer::fill_rect(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                            Pixel pixel) {
    if (!ready() || x >= m_format.m_width || y >= m_format.m_height) {
        return;
    }
    const uint32_t x_end = width > m_format.m_width - x ? m_format.m_width : x + width;
    const uint32_t y_end = height > m_format.m_height - y ? m_format.m_height : y + height;
    for (uint32_t row = y; row < y_end; ++row) {
        size_t offset = offset_of(x, row);
        for (uint32_t column = x; column < x_end; ++column) {
            store(offset, pixel);
            offset += m_bytes_per_pixel;
        }
    }
}

void Framebuffer::draw_bitmap8(uint32_t x, uint32_t y, lib::Span<const uint8_t> rows, Pixel fg,
                               Pixel bg) {
    constexpr uint32_t kBitmapWidth = 8;
    if (!ready() || x >= m_format.m_width || y >= m_format.m_height) {
        return;
    }
    const uint32_t columns =
        m_format.m_width - x < kBitmapWidth ? m_format.m_width - x : kBitmapWidth;
    const size_t rows_left = m_format.m_height - y;
    const size_t row_count = rows.size() < rows_left ? rows.size() : rows_left;
    for (size_t row = 0; row < row_count; ++row) {
        const uint8_t bits = rows[row];
        size_t offset = offset_of(x, static_cast<uint32_t>(y + row));
        for (uint32_t column = 0; column < columns; ++column) {
            store(offset, (bits & (0x80u >> column)) != 0 ? fg : bg);
            offset += m_bytes_per_pixel;
        }
    }
}

void Framebuffer::write_rgb_row(uint32_t x, uint32_t y, lib::Span<const uint32_t> pixels) {
    if (!ready() || x >= m_format.m_width || y >= m_format.m_height) {
        return;
    }
    const size_t room = m_format.m_width - x;
    const size_t count = pixels.size() < room ? pixels.size() : room;
    size_t offset = offset_of(x, y);
    if (m_xrgb8888 && m_aligned_base && (offset & 3) == 0) {
        // The pixels are already in the mode's format: one store each.
        auto* const row = reinterpret_cast<volatile uint32_t*>(m_base + offset);
        for (size_t i = 0; i < count; ++i) {
            row[i] = pixels[i];
        }
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        const uint32_t value = pixels[i];
        store(offset, pack(Rgb{static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8),
                               static_cast<uint8_t>(value)}));
        offset += m_bytes_per_pixel;
    }
}

// x < width and y < height, so offset + bytes per pixel <= (y + 1) * pitch
// <= height * pitch <= m_size (init() checked the last step).
size_t Framebuffer::offset_of(uint32_t x, uint32_t y) const {
    return size_t{y} * m_format.m_pitch + size_t{x} * m_bytes_per_pixel;
}

void Framebuffer::store(size_t offset, Pixel pixel) {
    volatile uint8_t* const at = m_base + offset;
    if (m_aligned_base && m_bytes_per_pixel == 4 && (offset & 3) == 0) {
        *reinterpret_cast<volatile uint32_t*>(at) = pixel;
        return;
    }
    if (m_aligned_base && m_bytes_per_pixel == 2 && (offset & 1) == 0) {
        *reinterpret_cast<volatile uint16_t*>(at) = static_cast<uint16_t>(pixel);
        return;
    }
    for (uint8_t i = 0; i < m_bytes_per_pixel; ++i) {
        at[i] = static_cast<uint8_t>(pixel >> (8 * i));
    }
}

}  // namespace valk::drivers::fb
