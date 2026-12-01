#pragma once
#include <cstdint>

namespace termforge {
struct Rgb {
    uint8_t red, green, blue;
};

// Default cell colors are independent of the indexed ANSI palette.
inline constexpr Rgb default_foreground{0xf8, 0xf8, 0xf2};
inline constexpr Rgb default_background{0x1c, 0x1c, 0x1c};
} // namespace termforge
