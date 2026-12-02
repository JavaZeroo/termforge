#pragma once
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

    // SGR mouse reports carry one-based coordinates and the actual button identity.
    std::string encode(int button, int column, int row, bool release, bool move) const {
        if (!sgr || !active() || column < 1 || row < 1 ||
            (move && !any_motion && (!button_motion || button == 3)))
            return {};
        const int code = button + (move ? 32 : 0);
        return "\x1b[<" + std::to_string(code) + ";" + std::to_string(column) + ";" +
               std::to_string(row) + (release ? "m" : "M");
    }
};

} // namespace termforge
