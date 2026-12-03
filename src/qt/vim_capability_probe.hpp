#pragma once

#include <charconv>
#include <stdexcept>
#include <string>
#include <string_view>

// Independent test oracle for the two CPR requests enclosing Vim's terminal
// capability probe. Unknown output must be investigated before accepting a reply.
inline std::string vim_capability_reply(std::string_view output) {
    // The preceding capability CPR is checked at (1,1) by check_edit_input.
    constexpr std::string_view start = "\x1b[?4m\x1b[6n";
    const auto first = output.find(start);
    if (first == output.npos || output.find(start, first + start.size()) != output.npos)
        throw std::runtime_error("missing or repeated Vim capability probe start");
    output.remove_prefix(first + start.size());
    unsigned row = 1, column = 1;
    auto coordinate = [&](char separator, unsigned limit) {
        unsigned value{};
        const auto end = output.data() + output.size();
        const auto [p, error] = std::from_chars(output.data(), end, value);
        if (error != std::errc{} || p == end || *p != separator || value < 1 || value > limit)
            throw std::runtime_error("invalid CUP in fixed-grid Vim capability probe");
        output.remove_prefix(static_cast<size_t>(p - output.data()) + 1);
        return value;
    };
    const auto consume = [&](std::string_view token) {
        if (output.substr(0, token.size()) != token) return false;
        output.remove_prefix(token.size());
        return true;
    };
    while (!consume("\x1b[6n")) {
        // BEL, the cursor-style DECRQSS and blinking-cursor DECRQM do not move the cursor.
        if (consume("\a") || consume("\x1bP$q q\x1b\\") || consume("\x1b[?12$p")) continue;
        if (consume("\x1bP+q")) {
            const auto end = output.find("\x1b\\");
            if (!end || end == output.npos || end % 2 || output.substr(0, end).find_first_not_of(
                    "0123456789abcdefABCDEF") != output.npos)
                throw std::runtime_error("invalid termcap query in fixed-grid Vim probe");
            output.remove_prefix(end + 2);
        } else if (consume("\x1b[H")) {
            row = column = 1;
        } else if (consume("\x1b[")) {
            row = coordinate(';', 24);
            column = coordinate('H', 80);
        } else {
            throw std::runtime_error("unexpected output before Vim's final capability CPR");
        }
    }
    return "\x1b[" + std::to_string(row) + ";" + std::to_string(column) + "R";
}
