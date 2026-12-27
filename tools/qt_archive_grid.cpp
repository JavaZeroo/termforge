// A console client launched from each of the unpacked product's own cmd tabs.
// Commands come from the private home, never from the input under observation.
#include <windows.h>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
std::FILE* trace{};
void checked(bool ok, int line) {
    if (!ok) {
        if (trace) {
            std::fprintf(trace, "failed %d\n", line);
            std::fflush(trace);
        }
        throw std::runtime_error("console observation failed");
    }
}
#define check(expression) checked((expression), __LINE__)

void write(HANDLE output, std::wstring_view text) {
    DWORD written{};
    check(WriteConsoleW(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
          written == text.size());
}

void enter_home() {
    std::wstring directory(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, directory.data(), static_cast<DWORD>(directory.size()));
    check(length && length < directory.size());
    directory.resize(directory.find_last_of(L'\\', length));
    check(SetCurrentDirectoryW(directory.c_str()) != FALSE);
}

// SetWindowPos can return while the console still has Vim's shorter grid.
// Only observe the shared screen buffer. Never change modes or drain events
// while More is waiting for its own input.
void observe_pager_grid(short columns) {
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    const auto deadline = GetTickCount64() + 5000;
    CONSOLE_SCREEN_BUFFER_INFO info{};
    const auto stem = "pager-" + std::to_string(columns);
    COORD previous{};
    do {
        check(GetConsoleScreenBufferInfo(output, &info) != FALSE);
        const auto& r = info.srWindow;
        if (info.dwSize.X != previous.X || info.dwSize.Y != previous.Y) {
            const auto log = std::fopen((stem + "-observed.txt").c_str(), "ab");
            check(log != nullptr);
            std::fprintf(log, "%dx%d (%d,%d,%d,%d)\n", info.dwSize.X, info.dwSize.Y,
                         r.Left, r.Top, r.Right, r.Bottom);
            check(std::fclose(log) == 0);
            previous = info.dwSize;
        }
        if (info.dwSize.X == columns && info.dwSize.Y == 24 &&
            r.Left == 0 && r.Top == 0 && r.Right == columns - 1 && r.Bottom == 23) {
            const auto name = stem + ".txt";
            const auto file = std::fopen(name.c_str(), "wb");
            check(file != nullptr);
            std::fprintf(file, "%dx%d", info.dwSize.X, info.dwSize.Y);
            check(std::fclose(file) == 0);
            return;
        }
        Sleep(10);
    } while (GetTickCount64() < deadline);
    throw std::runtime_error("pager grid did not stabilize");
}

// One telemetry file per session. The parent reads only complete lines.
// The relative cell positions match the independent native glyph probe.
// An even pitch between groups preserves the half-pixel phase at 144 DPI.
template<typename ReadCursor>
void glyph_frame(HANDLE output, int style, const ReadCursor& cpr) {
    constexpr std::wstring_view words[] = {
        L"A", L" ", L"Z", L"\u6c49", L"\u5b57", L"\u7ec8", L"\U0001f642", L"\U0001f600",
        L"\U0001f469\u200d\U0001f4bb", L"1\ufe0f\u20e3", L"\u200d", L"\ufffd"
    };
    constexpr int spans[] = {1, 1, 1, 2, 2, 2, 2, 2, 5, 1, 1, 1};
    constexpr std::wstring_view bases = L"0123456789#*";
    constexpr std::wstring_view suffixes[] = {L"", L"\ufe0f", L"\u20e3", L"\ufe0f\u20e3"};
    const auto sgr = style == 'U' ? L"\x1b[0m" : style == 'R' ? L"\x1b[7m" : L"\x1b[97;40m";
    write(output, L"\x1b[0m\x1b[2J\x1b[4;6H\x1b[42m    \x1b[0m");
    for (int row = 0; row < 12; ++row) {
        for (int group = 0; group < 5; ++group) {
            const int column = 5 + 14 * group;
            std::wstring line = L"\x1b[" + std::to_wstring(row + 6) + L";" + std::to_wstring(column) + L"H";
            if (group) line += sgr;
            line += L'|';
            if (group) {
                line += bases[row];
                line += suffixes[group - 1];
            } else {
                line += words[row];
            }
            write(output, line);
            const int after = column + 1 + (group ? 1 : spans[row]);
            check(cpr() == "\x1b[" + std::to_string(row + 6) + ";" + std::to_string(after) + "R");
            write(output, L"|Z\x1b[0m");
        }
    }
    write(output, L"\x1b[1;1H");
    check(cpr() == "\x1b[1;1R");
}

void observe(const char* tab) {
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD old_input{}, old_output{};
    check(GetConsoleMode(input, &old_input) && GetConsoleMode(output, &old_output));
    check(SetConsoleMode(input, ENABLE_VIRTUAL_TERMINAL_INPUT) &&
          SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT |
                         ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN));
    const std::string id(tab);
    const auto log = "grid-" + id + ".txt";
    const auto file = std::fopen(log.c_str(), "wb");
    check(file != nullptr);
    const auto deadline = GetTickCount64() + 60000;
    const auto trace_name = "steps-" + id + ".txt";
    trace = std::fopen(trace_name.c_str(), "wb");
    check(trace != nullptr);
    const auto mark = [&](const char* phase, unsigned long value = 0) {
        std::fprintf(trace, "%llu %s %lu\n", static_cast<unsigned long long>(GetTickCount64()), phase, value);
        std::fflush(trace);
    };
    mark("start");
    const auto get = [&]() {
        wchar_t key{};
        DWORD count{};
        if (id.front() != '3') mark("get");
        check(GetTickCount64() < deadline);
        const bool ok = ReadConsoleW(input, &key, 1, &count, nullptr) != FALSE;
        const auto error = GetLastError();
        if (id.front() != '3' || !ok || key >= 128) mark(!ok ? "read-error" : (key < 128 ? "ascii" : "other"), ok ? count : error);
        check(ok && count == 1 && key < 128);
        return static_cast<char>(key);
    };
    const auto expect_input = [&](std::wstring_view expected) {
        for (const wchar_t unit : expected) {
            wchar_t key{};
            DWORD count{};
            check(GetTickCount64() < deadline &&
                  ReadConsoleW(input, &key, 1, &count, nullptr) && count == 1 && key == unit);
        }
    };
    const auto cpr = [&] {
        write(output, L"\x1b[6n");
        std::string reply;
        do {
            check(reply.size() < 24);
            reply += get();
        } while (reply.back() != 'R');
        return reply;
    };
    bool alternate = true;
    write(output, L"\x1b[?1049h\x1b[2J\x1b[H\x1b[?1000h\x1b[?1006h");
    write(output, id == "1" ? L"\x1b[4;6H\x1b[41m    " : L"\x1b[4;6H\x1b[42m    ");
    write(output, L"\x1b[0m\x1b[6;6HA\u4e2de\u0301|Z");
    // Calibration row for the optional packaged-application checks. It is
    // printed before either application starts and uses the product font.
    write(output, L"\x1b[10;1HTF_PAGE_0123456789-More(%) VIMEXITUCDNZwq");
    // At 150% a nine-DIP cell alternates between 13 and 14 pixels.
    // A second row calibrates the same characters one column later.
    write(output, L"\x1b[11;2HTF_PAGE_0123456789-More(%) VIMEXITUCDNZwq");
    std::fputs("ready\n", file);
    std::fflush(file);
    for (int step = 1; step <= 48; ++step) {
        const auto name = "request-" + id + "-" + std::to_string(step);
        while (GetFileAttributesA(name.c_str()) == INVALID_FILE_ATTRIBUTES) {
            check(GetTickCount64() < deadline);
            Sleep(10);
        }
        mark("request", step);
        const auto cmd = std::fopen(name.c_str(), "rb");
        mark(cmd ? "opened" : "open-error", cmd ? 0 : errno);
        check(cmd != nullptr);
        const auto action = std::fgetc(cmd);
        int target_columns = 0, target_rows = 0;
        if (action == 'G') {
            check(std::fscanf(cmd, "%d%d", &target_columns, &target_rows) == 2 && std::fgetc(cmd) == EOF &&
                  target_columns >= 12 && target_columns <= 500 && target_rows >= 12 && target_rows <= 500);
        }
        std::fclose(cmd);
        if (action == 'x') {
            write(output, L"\x1b[?1006l\x1b[?1000l");
            if (alternate) write(output, L"\x1b[?1049l");
            check(SetConsoleMode(output, old_output) && SetConsoleMode(input, old_input));
            std::fputs("done\n", file);
            check(std::fclose(file) == 0);
            return;
        }
        if (action == 'g' || action == 'G') {
            CONSOLE_SCREEN_BUFFER_INFO info{};
            check(GetConsoleScreenBufferInfo(output, &info) != FALSE);
            // During a requested resize the visible window may update before its console.
            // Report the old viewport without moving the cursor or requesting a stale reply.
            if (action == 'G' && (info.dwSize.X != target_columns || info.dwSize.Y != target_rows)) {
                const auto& old = info.srWindow;
                std::fprintf(file, "%d pending %d %d %d %d %d %d\n", step, info.dwSize.X, info.dwSize.Y,
                             old.Left, old.Top, old.Right, old.Bottom);
                std::fflush(file);
                continue;
            }
            write(output, L"\x1b[500;500H");
            mark("placed");
            const auto reply = cpr();
            mark("replied");
            const auto& r = info.srWindow;
            CONSOLE_SCREEN_BUFFER_INFO placed{};
            check(GetConsoleScreenBufferInfo(output, &placed) != FALSE);
            // CUP, CPR and the two native reads do not form one atomic operation.
            // Preserve both endpoints for the driver instead of exiting without
            // a line when a pending resize crosses this observation.
            const auto& end = placed.srWindow;
            const bool stable = placed.dwSize.X == info.dwSize.X && placed.dwSize.Y == info.dwSize.Y &&
                                end.Left == r.Left && end.Top == r.Top && end.Right == r.Right &&
                                end.Bottom == r.Bottom && placed.dwCursorPosition.X == r.Right &&
                                placed.dwCursorPosition.Y == r.Bottom;
            std::fprintf(file, "%d %s %d %d %d %d %d %d ", step, stable ? "grid" : "grid-change",
                         info.dwSize.X, info.dwSize.Y, r.Left, r.Top, r.Right, r.Bottom);
            if (!stable)
                std::fprintf(file, "%d %d %d %d %d %d %d %d ", placed.dwSize.X, placed.dwSize.Y,
                             end.Left, end.Top, end.Right, end.Bottom,
                             placed.dwCursorPosition.X, placed.dwCursorPosition.Y);
            for (unsigned char byte : reply) std::fprintf(file, "%02x", static_cast<unsigned>(byte));
            std::fputc('\n', file);
        } else if (action == 'U' || action == 'R' || action == 'W') {
            check(id == "3" && alternate);
            glyph_frame(output, action, cpr);
            std::fprintf(file, "%d glyph %c 60\n", step, action);
        } else if (action == 'm' || action == 'c') {
            // Return the second console to its main page with a unique marker
            // one row below the alternate-page control. Query without moving
            // the cursor, both before and after the user's Clear Screen.
            check(id == "2" && alternate == (action == 'm'));
            if (alternate) {
                // ED2 retains the launching cmd prompt. Start this fixed
                // no-history calibration with an explicit scrollback erase.
                write(output, L"\x1b[?1006l\x1b[?1000l\x1b[?1049l\x1b[2J\x1b[H\x1b[3J");
                alternate = false;
                write(output, L"\x1b[5;6H\x1b[42m    \x1b[0m\x1b[7;6HA\u4e2de\u0301|Z");
            }
            const auto reply = cpr();
            CONSOLE_SCREEN_BUFFER_INFO info{};
            check(GetConsoleScreenBufferInfo(output, &info) != FALSE);
            std::fprintf(file, "%d cursor %d %d ", step, info.dwCursorPosition.X, info.dwCursorPosition.Y);
            for (unsigned char byte : reply) std::fprintf(file, "%02x", static_cast<unsigned>(byte));
            std::fputc('\n', file);
        } else if (action == 'p' || action == 's' || action == 'q' || action == 'j' || action == 'n' ||
                   action == 'd' || action == 'f') {
            // The unmodified product has a main-page caret in the second tab.
            // A CPR below is also an input fence: preedit, extra commits, or
            // Escape leaking to the child would precede that exact response.
            check(id == "2" && !alternate);
            if (action == 'p') write(output, L"\x1b[10;11H");
            if (action == 's') write(output, L"\x1b[14;19H");
            if (action == 'j') expect_input(L"\u4f60\u597d");
            if (action == 'n') expect_input(L"ni'hao");
            // A literal Find copy of the base must not also paste its
            // combining mark. An extra unit fails the following CPR fence.
            if (action == 'f') expect_input(L"e");
            const auto reply = cpr();
            CONSOLE_SCREEN_BUFFER_INFO info{};
            check(GetConsoleScreenBufferInfo(output, &info) != FALSE);
            const auto& r = info.srWindow;
            check(r.Left == 0 && r.Top == 0 && r.Right + 1 == info.dwSize.X && r.Bottom + 1 == info.dwSize.Y);
            const auto& pos = info.dwCursorPosition;
            mark("reply-length", static_cast<DWORD>(reply.size()));
            mark("cursor", MAKELONG(pos.X, pos.Y));
            check(reply == "\x1b[" + std::to_string(pos.Y + 1) + ";" + std::to_string(pos.X + 1) + "R");
            const bool finding = action == 'd' || action == 'f';
            mark("cursor-ok");
            if (finding) {
                // These four U+0020 cells have no following text. Reflow
                // copies their attributes independently of the text span.
                CHAR_INFO cells[4]{};
                SMALL_RECT rect{5, 4, 8, 4};
                check(ReadConsoleOutputW(output, cells, {4, 1}, {}, &rect) &&
                      rect.Left == 5 && rect.Right == 8 && rect.Top == 4 && rect.Bottom == 4);
                for (const auto& cell : cells) {
                    check(cell.Char.UnicodeChar == L' ' && (cell.Attributes & 0xf0) == BACKGROUND_GREEN);
                }
            }
            const auto kind = finding ? "find" : "ime";
            std::fprintf(file, "%d %s %d %d %d %d\n", step, kind, info.dwSize.X, info.dwSize.Y, pos.X, pos.Y);
        } else if (action == 'b') {
            check(id == "1" && alternate);
            write(output, L"\x1b[?2004h\x1b[8;1H");
            check(cpr() == "\x1b[8;1R");
            std::fprintf(file, "%d bracketed\n", step);
        } else if (action == 'v') {
            // Retain only a strict match against the synthetic selection. An
            // unexpected clipboard value must never appear in a log or file.
            check(id == "1" && alternate);
            expect_input(L"\x1b[200~A\u4e2de\u0301|Z\x1b[201~");
            write(output, L"\x1b[?2004l");
            check(cpr() == "\x1b[8;1R");
            std::fprintf(file, "%d pasted\n", step);
        } else if (action == 'k') {
            check(id == "1" && get() == '.' && cpr() == "\x1b[8;1R");
            std::fprintf(file, "%d resumed\n", step);
        } else if (action == 'i') {
            std::string reply;
            do {
                check(reply.size() < 64);
                reply += get();
            } while (reply.back() != id.front());
            std::fprintf(file, "%d input ", step);
            for (unsigned char byte : reply) std::fprintf(file, "%02x", static_cast<unsigned>(byte));
            std::fputc('\n', file);
        } else {
            throw std::runtime_error("unexpected request");
        }
        std::fflush(file);
        mark("flushed", step);
    }
    throw std::runtime_error("request limit");
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        enter_home();
        const std::string_view mode(argv[1]);
        if (mode.size() == 1 && mode.front() >= '1' && mode.front() <= '8') observe(argv[1]);
        else if (mode == "pager80") observe_pager_grid(80);
        else if (mode == "pager60") observe_pager_grid(60);
        else return 2;
        return 0;
    } catch (...) {
        std::puts("error");
        return 1;
    }
}
