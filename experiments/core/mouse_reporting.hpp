#pragma once
#include <algorithm>
#include <string>

namespace termforge {

struct MouseReporting {
    bool press_release = false;
    bool button_motion = false;
    bool any_motion = false;
    bool sgr = false;

    bool active() const { return press_release || button_motion || any_motion; }
    static bool recognizes(int mode) { return mode == 1000 || mode == 1002 || mode == 1003 || mode == 1006; }
    void set(int mode, bool enabled) {
        switch (mode) {
        case 1000: press_release = enabled; break;
        case 1002: button_motion = enabled; break;
        case 1003: any_motion = enabled; break;
        case 1006: sgr = enabled; break;
        }
    }

    // The original left-button reports carry Shift and Ctrl, with no Alt bit.
    // Legacy reports use three octets, not UTF-8 characters.
    std::string encode(int button, int column, int row, bool release, bool move,
                       bool shift = false, bool control = false) const {
        if (!active() || column < 1 || row < 1 ||
            (move && !any_motion && (!button_motion || button == 3)))
            return {};
        const int code = ((!sgr && release) ? 3 : button) + (move ? 32 : 0) +
                         (shift ? 4 : 0) + (control ? 16 : 0);
        if (!sgr) {
            std::string report = "\x1b[M";
            report += static_cast<char>(32 + code);
            report += static_cast<char>(32 + (std::min)(column, 223));
            report += static_cast<char>(32 + (std::min)(row, 223));
            return report;
        }
        return "\x1b[<" + std::to_string(code) + ";" + std::to_string(column) + ";" +
               std::to_string(row) + (release ? "m" : "M");
    }
};

} // namespace termforge
