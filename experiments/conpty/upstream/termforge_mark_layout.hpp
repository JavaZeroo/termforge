#pragma once
#include "../../core/grapheme_capacity.hpp"
#include "../../core/unicode_width.hpp"
#include <string_view>

namespace termforge::native_marks {
// Restrict the native width override to flag scalars with measured cursor
// differences. Joined marks have already been consumed before this point.
inline int console_width(uint32_t value, int native_width) noexcept {
    const auto width = scalar_width(value);
    if (value == 0x1f3f3 || (value >= 0x1f1e6 && value <= 0x1f1ff)) return width;
    // A separate mark starts a bounded one-column continuation.
    return width == 0 ? 1 : native_width;
}

// The Win32 buffer is indexed in UTF-16 units. The storage budget counts Unicode scalars.
inline size_t scalar(std::wstring_view text, uint32_t& value) noexcept {
    value = text.front();
    if (value >= 0xd800 && value <= 0xdbff && text.size() > 1 &&
        text[1] >= 0xdc00 && text[1] <= 0xdfff) {
        value = 0x10000 + ((value - 0xd800) << 10) + (text[1] - 0xdc00);
        return 2;
    }
    return 1;
}

inline size_t mark_units(std::wstring_view text) noexcept {
    uint32_t value{};
    const auto units = scalar(text, value);
    return scalar_width(value) == 0 ? units : 0;
}

inline size_t count(std::wstring_view glyph) noexcept {
    size_t marks = 0;
    while (!glyph.empty()) {
        uint32_t value{};
        const auto units = scalar(glyph, value);
        marks += scalar_width(value) == 0;
        glyph.remove_prefix(units);
    }
    return marks;
}

// Both Win32 cell APIs have one WCHAR for a BMP glyph. Expose its base and
// keep the established replacement for an unrepresentable supplementary base.
inline wchar_t win32_character(std::wstring_view glyph) noexcept {
    return !glyph.empty() && !(glyph.front() >= 0xd800 && glyph.front() <= 0xdfff)
        ? glyph.front() : L'\ufffd';
}
}
