// Source spelling matters for primary and secondary device attributes. MIT.
#pragma once
#include <cstddef>
#include <string_view>

namespace termforge {

// Two introducer bytes followed by the existing bounded CSI body. Do not
// derive the source from parsed integers: e.g. CSI 00 c is literal text.
inline constexpr std::size_t max_attribute_sequence = 34;

template<class Char>
constexpr bool literal_device_attributes(std::basic_string_view<Char> raw) noexcept {
    if (raw.size() < 4 || raw.size() > max_attribute_sequence ||
        raw[0] != 27 || raw[1] != '[' || raw.back() != 'c') return false;
    raw.remove_prefix(2);
    raw.remove_suffix(1);
    if (raw.front() == '>') raw.remove_prefix(1);
    if (raw.empty() || (raw.size() == 1 && raw.front() == '0')) return false;
    // Keep other prefixes, private modes, interrupted requests and arbitrary
    // control data out of the text path. Never feed these bytes back as VT.
    unsigned fields = 1, value = 0;
    for (const auto c : raw) {
        if (c >= '0' && c <= '9') {
            if (value > 9999) return false;
            value = value * 10 + static_cast<unsigned>(c - '0');
            continue;
        }
        if ((c != ';' && c != ':') || ++fields > 16) return false;
        value = 0;
    }
    return true;
}

} // namespace termforge
