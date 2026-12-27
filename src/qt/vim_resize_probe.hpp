#pragma once

#include <cstddef>
#include <string_view>

namespace vim_resize_probe {
// The mapped resize and the return to the command prompt each have a CPR
// beyond the startup probe. Validate these exchanges separately so a terminal
// reply cannot mask a missing, repeated or reordered edit key.
constexpr std::string_view edit_input = "\x1b[1;14RTUI";
constexpr std::string_view quit_input = "\x1b:wq\r\x1b[4;10R";

inline bool one_request_at(std::string_view output, std::size_t position) {
    constexpr std::string_view query = "\x1b[6n";
    return output.find(query) == position && output.find(query, position + query.size()) == output.npos;
}

inline bool mapped_query(std::string_view output) {
    constexpr std::string_view map = "\x1b]633;TermForgeResizeMap;2;";
    const auto begin = output.find(map);
    if (begin == output.npos || output.find(map, begin + map.size()) != output.npos) return false;
    const auto end = output.find("\x1b\\", begin);
    return end != output.npos && one_request_at(output, end + 2);
}

inline bool edit_matches(std::string_view output, std::string_view input) {
    // The session separately validates the map and the 80x24 -> 60x12 grid.
    // The 13 typed ASCII columns put the insertion point at (1,14).
    return mapped_query(output) && input == edit_input;
}

inline bool quit_matches(std::string_view output, std::string_view input) {
    constexpr std::string_view prompt = "TF_READY>";
    const auto primary = output.find("\x1b[?1049l");
    const auto exit = output.find("TF_VIM_EXIT_0\r\n");
    const auto ready = output.find(prompt);
    // The primary marker, exit marker and one blank line precede the prompt.
    return ready != output.npos && primary < exit && exit < ready &&
           one_request_at(output, ready + prompt.size()) && input == quit_input;
}
}
