// Private transport between the ordered host and its fixed ConPTY. MIT.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace termforge::conpty {

// The PTY pipe is UTF-8. Carry the three legacy mouse octets as decimal
// parameters in a single private CSI, without interpreting them as text.
inline constexpr int mouse_frame = 21574;
inline constexpr std::uint32_t mouse_octet = 0x54460000u;

inline std::string frame_legacy_mouse(std::string_view bytes) {
    if (bytes.size() != 6 || bytes.substr(0, 3) != "\x1b[M") return {};
    auto packet = "\x1b[>" + std::to_string(mouse_frame);
    for (const unsigned char byte : bytes.substr(3)) {
        packet += ';';
        packet += std::to_string(byte);
    }
    return packet + 'M';
}

} // namespace termforge::conpty
