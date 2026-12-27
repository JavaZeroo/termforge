// Test-only child that records received input bytes unchanged. It never
// interprets or executes pasted text.
#pragma once
#include "../../experiments/conpty/session.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace termforge::qt::test {

enum class PasteFixture { plain, bracketed, shortcuts, shell_shortcuts };

inline int paste_child(const std::wstring& path, PasteFixture fixture = PasteFixture::plain) {
    BOOL owned = FALSE;
    if (!IsProcessInJob(GetCurrentProcess(), nullptr, &owned) || !owned)
        throw std::runtime_error("paste child requires its owned Session Job");
    tf_conpty::Handle input(CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    tf_conpty::Handle output(CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (input.get() == INVALID_HANDLE_VALUE || output.get() == INVALID_HANDLE_VALUE)
        tf_conpty::fail("CreateFile(paste child console)");
    if (!SetConsoleMode(input.get(), ENABLE_VIRTUAL_TERMINAL_INPUT) ||
        !SetConsoleCP(CP_UTF8) || !SetConsoleOutputCP(CP_UTF8) ||
        !SetConsoleMode(output.get(), ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
        tf_conpty::fail("SetConsoleMode(paste child)");
    std::ofstream file(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!file) tf_conpty::fail("paste child input file");
    std::string_view ready = "PASTE_READY\r\n";
    if (fixture == PasteFixture::shortcuts)
        ready = "PASTE_READY\r\nTF-UNICODE:中文 e\xcc\x81\r\nTF-VT-END\r\n";
    if (fixture == PasteFixture::shell_shortcuts)
        ready = "PASTE_READY\r\nBETA 中文 e\xcc\x81\r\nTF-VT-END\r\n";
    DWORD written = 0;
    if (!WriteFile(output.get(), ready.data(), static_cast<DWORD>(ready.size()), &written, nullptr) ||
        written != ready.size())
        tf_conpty::fail("WriteFile(paste child prompt)");
    unsigned separators = 0;
    for (;;) {
        char byte = 0; DWORD count = 0;
        if (!ReadFile(input.get(), &byte, 1, &count, nullptr) || count != 1)
            tf_conpty::fail("ReadFile(paste child input)");
        if (static_cast<unsigned char>(byte) == 0x03) {
            file.flush();
            return 37;
        }
        if (fixture == PasteFixture::bracketed && byte == '|') {
            ++separators;
            if (separators == 2 || separators == 4 || separators == 6) {
                const std::string mode = separators == 4 ? "\x1b[?2004l" : "\x1b[?2004h";
                if (!WriteFile(output.get(), mode.data(), static_cast<DWORD>(mode.size()), &written, nullptr) ||
                    written != mode.size()) tf_conpty::fail("WriteFile(paste mode)");
            }
        }
        file.put(byte);
        file.flush();
    }
}

} // namespace termforge::qt::test
