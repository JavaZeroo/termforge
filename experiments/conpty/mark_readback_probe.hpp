// Native console observations for the fixed combining-mark input. Test-only.
#pragma once
#include <windows.h>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace tf_mark_readback {
inline void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

inline void write(HANDLE out, bool console_w, std::wstring_view text) {
    if (text.empty()) return;
    const auto size = static_cast<int>(text.size());
    DWORD written = 0;
    if (console_w) {
        check(WriteConsoleW(out, text.data(), size, &written, nullptr) && written == text.size(), "WriteConsoleW");
    } else {
        std::string utf8(size * 4, '\0');
        const auto bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size,
                                               utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr);
        check(bytes && WriteFile(out, utf8.data(), bytes, &written, nullptr) && written == static_cast<DWORD>(bytes),
              "UTF-8 WriteFile");
    }
}

inline std::string query(HANDLE in, HANDLE out) {
    write(out, false, L"\x1b[6n");
    std::string reply;
    const auto deadline = GetTickCount64() + 4000;
    while (reply.size() < 24) {
        const auto now = GetTickCount64();
        check(now < deadline && WaitForSingleObject(in, static_cast<DWORD>(deadline - now)) == WAIT_OBJECT_0,
              "CPR timeout");
        wchar_t unit = 0;
        DWORD count = 0;
        check(ReadConsoleW(in, &unit, 1, &count, nullptr) && count == 1 && unit <= 127, "CPR read");
        reply += static_cast<char>(unit);
        if (unit == L'R') break;
    }
    check(reply.size() >= 6 && reply.compare(0, 2, "\x1b[") == 0 && reply.back() == 'R', "malformed CPR");
    return reply.substr(2, reply.size() - 3);
}

inline std::string read_units(HANDLE out, COORD origin, DWORD capacity) {
    std::wstring units(capacity, L'\0');
    DWORD count = 0;
    check(ReadConsoleOutputCharacterW(out, units.data(), capacity, origin, &count) && count <= capacity,
          "ReadConsoleOutputCharacterW");
    std::ostringstream result;
    for (DWORD i = 0; i < count; ++i) {
        if (i) result << ',';
        result << std::hex << static_cast<unsigned>(units[i]);
    }
    return result.str();
}

inline std::string read_cells(HANDLE out, COORD origin, SHORT width) {
    std::vector<CHAR_INFO> cells(width);
    SMALL_RECT bounds{origin.X, origin.Y, static_cast<SHORT>(origin.X + width - 1), origin.Y};
    const auto requested = bounds;
    check(ReadConsoleOutputW(out, cells.data(), {width, 1}, {0, 0}, &bounds) &&
          bounds.Left == requested.Left && bounds.Right == requested.Right &&
          bounds.Top == requested.Top && bounds.Bottom == requested.Bottom, "ReadConsoleOutputW");
    std::ostringstream result;
    for (const auto& cell : cells) {
        if (result.tellp()) result << ',';
        result << std::hex << static_cast<unsigned>(cell.Char.UnicodeChar) << '/' << cell.Attributes;
    }
    return result.str();
}

inline void configure_child(HANDLE in, HANDLE out) {
    BOOL owned = FALSE;
    check(IsProcessInJob(GetCurrentProcess(), nullptr, &owned) && owned, "owned Job required");
    check(SetConsoleCP(CP_UTF8) && SetConsoleOutputCP(CP_UTF8) &&
          SetConsoleMode(in, ENABLE_VIRTUAL_TERMINAL_INPUT) &&
          SetConsoleMode(out, ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT |
                         ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN), "console mode");
}

// Every case starts at home and ends in X. The extra mark that exhausts
// the line's shared budget has a distinct scalar, so the spill is identifiable.
inline int child() {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    configure_child(in, out);
    std::ofstream log("mark-readback.tsv");
    check(bool(log), "open readback evidence");
    log << "writer\tsplit\tbase\tmarks\tcpr\tcsbi\tbulk_cells\tbulk_chars\t"
           "single_cells\tsingle_chars\trow_chars\n";
    for (const unsigned count : {1u, 17u, 4096u, 4097u}) {
        const std::wstring marks = count == 4097 ? std::wstring(4096, L'\u0301') + L'\u0327'
                                                  : std::wstring(count, L'\u0301');
        for (const wchar_t base : {L'e', L'\u754c'}) {
            for (const bool console_w : {false, true}) {
                for (const bool split : {false, true}) {
                    write(out, console_w, L"\x1b[2J\x1b[H");
                    if (split) {
                        write(out, console_w, std::wstring(1, base));
                        write(out, console_w, std::wstring_view(marks).substr(0, count - 1));
                        write(out, console_w, std::wstring_view(marks).substr(count - 1));
                        write(out, console_w, L"X");
                    } else {
                        write(out, console_w, std::wstring(1, base) + marks + L"X");
                    }
                    const auto reply = query(in, out);
                    CONSOLE_SCREEN_BUFFER_INFO info{};
                    check(GetConsoleScreenBufferInfo(out, &info) && info.dwSize.X == 91 &&
                          info.srWindow.Left == 0 && info.srWindow.Right == 90 &&
                          info.srWindow.Bottom - info.srWindow.Top + 1 == 60, "native dimensions");
                    const SHORT top = info.srWindow.Top;
                    log << (console_w ? "WriteConsoleW" : "WriteFile") << '\t' << split << '\t'
                        << (base == L'e' ? "e" : "U+754C") << '\t' << count << '\t' << reply << '\t'
                        << info.dwCursorPosition.Y - top + 1 << ';' << info.dwCursorPosition.X + 1 << '\t'
                        << read_cells(out, {0, top}, 3) << '\t' << read_units(out, {0, top}, 3) << '\t';
                    for (SHORT x = 0; x < 5; ++x)
                        log << (x ? "|" : "") << read_cells(out, {x, top}, 1);
                    log << '\t';
                    for (SHORT x = 0; x < 5; ++x)
                        log << (x ? "|" : "") << read_units(out, {x, top}, 1);
                    log << '\t' << read_units(out, {0, top}, static_cast<DWORD>(count + 6)) << std::endl;
                    check(bool(log), "write readback evidence");
                }
            }
        }
    }
    return 0;
}
}
