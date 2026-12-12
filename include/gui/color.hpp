#pragma once

// Colours of the graphical environment (ROADMAP 6.1, ARCHITECTURE.md §10). Every
// gfx::Surface holds pixels as 0x00RRGGBB, 8 bits per component (XRGB8888),
// whatever the framebuffer's own format is: the display converts each pixel
// when it presents the back buffer (drivers::fb::Framebuffer::write_rgb_row()).
// Blending is integer arithmetic: the kernel has no floating point.

#include <stdint.h>

namespace valk::gfx {

using Color = uint32_t;

[[nodiscard]] constexpr Color rgb(uint8_t red, uint8_t green, uint8_t blue) {
    return (Color{red} << 16) | (Color{green} << 8) | Color{blue};
}

[[nodiscard]] constexpr uint8_t red_of(Color c) { return static_cast<uint8_t>(c >> 16); }
[[nodiscard]] constexpr uint8_t green_of(Color c) { return static_cast<uint8_t>(c >> 8); }
[[nodiscard]] constexpr uint8_t blue_of(Color c) { return static_cast<uint8_t>(c); }

// `top` over `bottom` with opacity `alpha`: 0 gives `bottom`, 255 gives `top`.
[[nodiscard]] constexpr Color blend(Color top, Color bottom, uint8_t alpha) {
    const uint32_t a = alpha;
    const uint32_t b = 255 - a;
    const auto mix = [a, b](uint8_t t, uint8_t u) {
        return static_cast<uint8_t>((t * a + u * b + 127) / 255);
    };
    return rgb(mix(red_of(top), red_of(bottom)), mix(green_of(top), green_of(bottom)),
               mix(blue_of(top), blue_of(bottom)));
}

// Step `step` of `steps` on the way from `from` (step 0) to `to` (step
// `steps`): one row or column of a gradient. Precondition: 0 <= step <= steps,
// steps > 0.
[[nodiscard]] constexpr Color interpolate(Color from, Color to, int32_t step, int32_t steps) {
    const auto mix = [step, steps](uint8_t f, uint8_t t) {
        return static_cast<uint8_t>(f + (int32_t{t} - int32_t{f}) * step / steps);
    };
    return rgb(mix(red_of(from), red_of(to)), mix(green_of(from), green_of(to)),
               mix(blue_of(from), blue_of(to)));
}

[[nodiscard]] constexpr Color lighten(Color c, uint8_t amount) {
    return blend(rgb(0xFF, 0xFF, 0xFF), c, amount);
}

[[nodiscard]] constexpr Color darken(Color c, uint8_t amount) {
    return blend(rgb(0x00, 0x00, 0x00), c, amount);
}

}  // namespace valk::gfx
