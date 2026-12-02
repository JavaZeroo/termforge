#pragma once

#include <charconv>
#include <stdexcept>
#include <string>
#include <string_view>

// Independent test oracle for the two CPR requests enclosing Vim's terminal
// capability probe. Unknown output must be investigated before accepting a reply.
inline std::string vim_capability_reply(std::string_view output) {
    constexpr std::string_view start = "\x1b[1;1H\x1b[?25h\x1b[?4m\x1b[6n";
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
    const auto starts = [&](std::string_view prefix) { return output.substr(0, prefix.size()) == prefix; };
    while (!starts("\x1b[6n")) {
        if (starts("\a")) {
            output.remove_prefix(1);
        } else if (starts("\x1bP+q")) {
            output.remove_prefix(4);
            const auto end = output.find("\x1b\\");
            if (!end || end == output.npos || end % 2 || output.substr(0, end).find_first_not_of(
                    "0123456789abcdefABCDEF") != output.npos)
                throw std::runtime_error("invalid termcap query in fixed-grid Vim probe");
            output.remove_prefix(end + 2);
        } else if (starts("\x1b[H")) {
            row = column = 1;
            output.remove_prefix(3);
        } else if (starts("\x1b[")) {
            output.remove_prefix(2);
            row = coordinate(';', 24);
            column = coordinate('H', 80);
        } else {
            throw std::runtime_error("unexpected output before Vim's final capability CPR");
        }
    }
    return "\x1b[" + std::to_string(row) + ";" + std::to_string(column) + "R";
}
