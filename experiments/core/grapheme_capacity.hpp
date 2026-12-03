#pragma once
#include "unicode_width.hpp"
#include <cstddef>
#include <cstdint>

namespace termforge {
inline constexpr std::size_t reserved_grapheme_marks = 16;
inline constexpr std::size_t shared_grapheme_marks = 4080;

// Unicode 15.0 Default_Ignorable_Code_Point intersected with Mn/Me.
// The frozen width table already excludes unsupported and non-mark scalars.
inline bool supports_isolated_nonspacing_mark(std::uint32_t cp) noexcept {
    if (scalar_width(cp) != 0) return false;
    return cp != 0x034f && !(cp >= 0x17b4 && cp <= 0x17b5) &&
           !(cp >= 0x180b && cp <= 0x180d) && cp != 0x180f &&
           !(cp >= 0xfe00 && cp <= 0xfe0f) && !(cp >= 0xe0100 && cp <= 0xe01ef);
}
}
