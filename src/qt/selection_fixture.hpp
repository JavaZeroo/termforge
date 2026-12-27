// Test-only real child for Qt selection/source-migration coverage. It writes a
// fixed synthetic history with one soft-wrapped line and accepts small commands
// for unrelated appends, eviction, ED3 and RIS.
#pragma once
#include "../../experiments/conpty/session.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace termforge::qt::test {

inline const std::string kSelectionSoftLine =
    "SEL_SOFT_" + std::string(70, 'A') + "MIDDLE" + std::string(70, 'B') + "_END";
inline const std::string kSelectionHardLine = "SEL_HARD_LINE";

inline void selection_write(HANDLE output, std::string_view bytes) {
    DWORD written = 0;
    if (!WriteFile(output, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
        written != bytes.size())
        tf_conpty::fail("WriteFile(selection child output)");
}

inline void selection_numbered(HANDLE output, int first, int last) {
    std::string batch;
    char line[64];
    for (int index = first; index <= last; ++index) {
        std::snprintf(line, sizeof(line), "SEL_N_%03d\r\n", index);
        batch += line;
    }
    selection_write(output, batch);
}

inline int selection_child(const std::wstring& record_path = {}) {
    BOOL owned = FALSE;
    if (!IsProcessInJob(GetCurrentProcess(), nullptr, &owned) || !owned)
        throw std::runtime_error("selection child requires its owned Session Job");
    tf_conpty::Handle input(CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    tf_conpty::Handle output(CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (input.get() == INVALID_HANDLE_VALUE || output.get() == INVALID_HANDLE_VALUE)
        tf_conpty::fail("CreateFile(selection child console)");
    if (!SetConsoleMode(input.get(), ENABLE_VIRTUAL_TERMINAL_INPUT) ||
        !SetConsoleOutputCP(CP_UTF8) ||
        !SetConsoleMode(output.get(), ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT |
            ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN))
        tf_conpty::fail("SetConsoleMode(selection child)");
    selection_numbered(output.get(), 1, 120);
    selection_write(output.get(), "SEL_HEAD\r\n" + kSelectionSoftLine + "\r\n" +
        kSelectionHardLine + "\r\nSEL_TAIL\r\n"
        "COPY_UNICODE:\xe4\xb8\xad\xe6\x96\x87 e\xcc\x81  \r\nCOPY_TAIL\r\n");
    selection_numbered(output.get(), 126, 165);
    selection_write(output.get(), "SEL>");
    std::ofstream received;
    if (!record_path.empty()) {
        received.open(std::filesystem::path(record_path), std::ios::binary | std::ios::trunc);
        if (!received) tf_conpty::fail("selection child input record");
    }
    for (;;) {
        char key = 0; DWORD count = 0;
        if (!ReadFile(input.get(), &key, 1, &count, nullptr) || count != 1)
            tf_conpty::fail("ReadFile(selection child input)");
        if (received.is_open()) {
            received.put(key);
            received.flush();
            if (!received) tf_conpty::fail("selection child input write");
        }
        if (key == 'q') return 37;
        if (key == 'e') {
            selection_write(output.get(), "\r\nTF06|\xf0\x9f\x99\x82|Z\r\nSEL>");
            continue;
        }
        if (key == 'o') {
            selection_numbered(output.get(), 121, 125);
            selection_write(output.get(), "SEL_APPEND\r\nSEL>");
            continue;
        }
        if (key == 'a') {
            selection_numbered(output.get(), 126, 260);
            selection_write(output.get(), "SEL_EVICT\r\nSEL>");
            continue;
        }
        if (key == '3') {
            selection_write(output.get(), "\x1b[3JSEL_ED3\r\nSEL>");
            continue;
        }
        if (key == 'r') {
            selection_write(output.get(), "\x1b" "cSEL_RIS\r\nSEL>");
            continue;
        }
        if (key == 'm') {
            // Bounded deterministic loads: 30 rows x 40 "AB" hits (1200 total)
            // and 100 rows with one sparse "ZZ" near the end (>8000 scan bytes).
            std::string many;
            for (int row = 0; row < 52; ++row) many += std::string(78, 'X') + "ZZ\r\n";
            for (int row = 0; row < 26; ++row) {
                for (int hit = 0; hit < 40; ++hit) many += "AB";
                many += "\r\n";
            }
            many += "SEL_MANY\r\nSEL>";
            selection_write(output.get(), many);
            continue;
        }
    }
}

} // namespace termforge::qt::test
