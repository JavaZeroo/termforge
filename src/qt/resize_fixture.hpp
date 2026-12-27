// Test-only real-child CSBI replies, independent of the terminal's tiny grid.
#pragma once
#include "../../experiments/conpty/session.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <future>
#include <limits>
#include <optional>

namespace termforge::qt::test {

struct SizeReply {
    uint32_t magic = 0x54514653;
    uint32_t version = 3;
    uint64_t nonce = 0;
    uint32_t child_pid = 0;
    uint32_t query_error = ERROR_SUCCESS;
    int32_t buffer_columns = 0, buffer_rows = 0;
    int32_t window_left = 0, window_top = 0, window_right = 0, window_bottom = 0;
    uint32_t win32_checks = 0;
    uint32_t win32_error = 0;
    int32_t event_columns = 0, event_rows = 0;
    int window_columns() const { return window_right - window_left + 1; }
    int window_rows() const { return window_bottom - window_top + 1; }
};
static_assert(sizeof(SizeReply) == 64, "fixed local size-reply protocol");
inline constexpr uint32_t win32_resize_all_checks = 0x1f;

// One caller/thread owns this polling endpoint. PIPE_NOWAIT is used for tiny
// test-control messages, not background transport: no operation or OVERLAPPED
// storage is left pending when a poll returns or the endpoint is destroyed.
class SizeFixture final {
    tf_conpty::Handle pipe_;
    std::wstring name_;
    bool connected_ = false;
    DWORD client_pid_ = 0;
public:
    SizeFixture() {
        static std::atomic<unsigned long> sequence{0};
        name_ = L"\\\\.\\pipe\\TermForgeQtResize-v3-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++sequence);
        pipe_.reset(CreateNamedPipeW(name_.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
            1, 4096, 4096, 0, nullptr));
        if (pipe_.get() == INVALID_HANDLE_VALUE) tf_conpty::fail("CreateNamedPipe(size fixture)");
        // The first NOWAIT connect makes this one instance available. It does
        // not prove a client is connected; later ERROR_PIPE_CONNECTED does.
        if (!ConnectNamedPipe(pipe_.get(), nullptr)) {
            const DWORD error = GetLastError();
            if (error != ERROR_PIPE_LISTENING && error != ERROR_PIPE_CONNECTED)
                tf_conpty::fail("ConnectNamedPipe(size fixture)", error);
        }
    }
    SizeFixture(const SizeFixture&) = delete;
    SizeFixture& operator=(const SizeFixture&) = delete;
    const std::wstring& pipe_name() const { return name_; }
    DWORD client_pid() const { return client_pid_; }

    std::optional<SizeReply> take_reply() {
        if (!connected_) {
            if (ConnectNamedPipe(pipe_.get(), nullptr)) return std::nullopt;
            const DWORD error = GetLastError();
            if (error == ERROR_PIPE_LISTENING) return std::nullopt;
            if (error != ERROR_PIPE_CONNECTED) tf_conpty::fail("ConnectNamedPipe(size reply)", error);
            ULONG client = 0, session = 0; DWORD owner_session = 0;
            if (!GetNamedPipeClientProcessId(pipe_.get(), &client) ||
                !GetNamedPipeClientSessionId(pipe_.get(), &session) ||
                !ProcessIdToSessionId(GetCurrentProcessId(), &owner_session))
                tf_conpty::fail("GetNamedPipeClientIdentity(size fixture)");
            if (!client || session != owner_session)
                throw std::runtime_error("Size fixture client identity mismatch");
            client_pid_ = client;
            connected_ = true;
        }
        DWORD available = 0, message = 0;
        if (!PeekNamedPipe(pipe_.get(), nullptr, 0, nullptr, &available, &message))
            tf_conpty::fail("PeekNamedPipe(size reply)");
        if (!available) return std::nullopt;
        if (message != sizeof(SizeReply) || available < sizeof(SizeReply))
            throw std::runtime_error("Size fixture reply length mismatch");
        SizeReply reply; DWORD count = 0;
        if (!ReadFile(pipe_.get(), &reply, sizeof(reply), &count, nullptr))
            tf_conpty::fail("ReadFile(size reply)");
        if (count != sizeof(reply) || reply.magic != 0x54514653 || reply.version != 3 ||
            reply.child_pid != client_pid_)
            throw std::runtime_error("Size fixture reply identity mismatch");
        return reply;
    }
};

inline uint64_t size_nonce(std::string_view text) {
    if (text.empty() || text.size() > 20) throw std::runtime_error("Size fixture nonce length invalid");
    uint64_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9' || value > ((std::numeric_limits<uint64_t>::max)() - (c - '0')) / 10)
            throw std::runtime_error("Size fixture nonce invalid");
        value = value * 10 + static_cast<unsigned>(c - '0');
    }
    if (!value) throw std::runtime_error("Size fixture query nonce must be nonzero");
    return value;
}

inline void verify_win32_resize(HANDLE output, SizeReply& reply, const CONSOLE_SCREEN_BUFFER_INFO& info) {
    // The controller independently asserts the geometry. Use the child's
    // actual viewport for Win32 API coordinates, including its bottom edge.
    const COORD start{static_cast<SHORT>(info.srWindow.Left + 2), info.srWindow.Bottom};
    const COORD adjacent{static_cast<SHORT>(start.X + 8), start.Y};
    if (adjacent.X > info.srWindow.Right) return;
    const auto api = [&](BOOL passed) {
        if (!passed && reply.win32_error == ERROR_SUCCESS) reply.win32_error = GetLastError();
        return passed != FALSE;
    };
    if (api(SetConsoleCursorPosition(output, start))) reply.win32_checks |= 1;

    constexpr wchar_t expected[] = L"W32EDGE";
    DWORD written = 0;
    if (api(WriteConsoleW(output, expected, 7, &written, nullptr)) && written == 7) reply.win32_checks |= 2;

    CHAR_INFO cell{};
    cell.Char.UnicodeChar = L'Z';
    cell.Attributes = FOREGROUND_GREEN | FOREGROUND_INTENSITY | BACKGROUND_BLUE;
    const SMALL_RECT one{adjacent.X, adjacent.Y, adjacent.X, adjacent.Y};
    SMALL_RECT region = one;
    if (api(WriteConsoleOutputW(output, &cell, {1, 1}, {0, 0}, &region)) &&
        region.Left == one.Left && region.Top == one.Top && region.Right == one.Right && region.Bottom == one.Bottom)
        reply.win32_checks |= 4;

    CHAR_INFO cells[9]{};
    SMALL_RECT read{start.X, start.Y, adjacent.X, adjacent.Y};
    if (api(ReadConsoleOutputW(output, cells, {9, 1}, {0, 0}, &read)) &&
        read.Left == start.X && read.Top == start.Y && read.Right == adjacent.X && read.Bottom == adjacent.Y &&
        std::equal(expected, expected + 7, cells, [](wchar_t expected_cell, const CHAR_INFO& native) {
            return expected_cell == native.Char.UnicodeChar;
        }) && cells[8].Char.UnicodeChar == cell.Char.UnicodeChar && cells[8].Attributes == cell.Attributes)
        reply.win32_checks |= 8;

    CONSOLE_SCREEN_BUFFER_INFOEX after{};
    after.cbSize = sizeof(after);
    if (api(GetConsoleScreenBufferInfoEx(output, &after)) &&
        after.dwSize.X == info.dwSize.X && after.dwSize.Y == info.dwSize.Y &&
        after.dwCursorPosition.X == start.X + 7 && after.dwCursorPosition.Y == start.Y)
        reply.win32_checks |= 16;
}

// Drive an interleaving using two real readers of the same console input.
// Unlike the application under test these readers synchronize explicitly.
// No input is synthesized in the child, including the keys after the drain.
enum class ResizeRead : char {
    normal = 'V', delayed_cursor = 'S', empty_queue = 'R', early_key = 'K',
    no_query = 'N', same_limit = 'L', subsequent_peek = 'P', mode_change = 'M',
    larger_limit = 'G', private_change = 'D'
};

template<class Reply>
void competing_resize(ResizeRead scenario, HANDLE input, HANDLE output, uint64_t nonce, const Reply& reply) {
    const auto ready = [&] {
        if (WaitForSingleObject(input, 3000) != WAIT_OBJECT_0)
            throw std::runtime_error("competing input handle was not signalled");
    };
    const auto size = [](const INPUT_RECORD& record) {
        if (record.EventType != WINDOW_BUFFER_SIZE_EVENT)
            throw std::runtime_error("competing read expected a size event");
        return record.Event.WindowBufferSizeEvent.dwSize;
    };
    ready();
    DWORD n = 0;
    if (scenario == ResizeRead::early_key || scenario == ResizeRead::private_change) {
        DWORD mode = 0;
        if (!GetConsoleMode(input, &mode) ||
            !SetConsoleMode(input, scenario == ResizeRead::early_key ? mode : mode ^ ENABLE_QUICK_EDIT_MODE))
            tf_conpty::fail("SetConsoleMode(before resize peek)");
    }
    std::array<INPUT_RECORD, 2048> snapshot{};
    if (!PeekConsoleInputW(input, snapshot.data(), 1, &n) || n != 1 || size(snapshot[0]).Y != 24 ||
        !PeekConsoleInputW(input, snapshot.data(), static_cast<DWORD>(snapshot.size()), &n) || n != 2)
        throw std::runtime_error("competing read expected two pending size notifications");
    if (scenario != ResizeRead::no_query) {
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (!GetConsoleScreenBufferInfo(output, &info) || info.dwSize.X != 60 || info.dwSize.Y != 12)
            throw std::runtime_error("competing read active size differs");
    }
    std::async(std::launch::async, [&] {
        tf_conpty::Handle duplicate;
        if (!DuplicateHandle(GetCurrentProcess(), input, GetCurrentProcess(), duplicate.put(),
                             0, FALSE, DUPLICATE_SAME_ACCESS))
            tf_conpty::fail("DuplicateHandle(competing read)");
        std::array<INPUT_RECORD, 2177> batch{};
        const DWORD limit = scenario == ResizeRead::same_limit ? 2048u :
                            scenario == ResizeRead::larger_limit ? 2177u : 2176u;
        DWORD drained = 0;
        if (!ReadConsoleInputW(duplicate.get(), batch.data(), limit, &drained) || drained != 2 ||
            WaitForSingleObject(duplicate.get(), 0) != WAIT_TIMEOUT)
            throw std::runtime_error("competing size drain left the handle signalled");
        for (DWORD i = 0; i < drained; ++i) {
            const auto seen = size(snapshot[i]);
            const auto current = size(batch[i]);
            if (seen.X != current.X || seen.Y != current.Y)
                throw std::runtime_error("competing drain differed from the peek");
            reply(nonce, false, current);
        }
    }).get();

    if (scenario == ResizeRead::subsequent_peek) {
        ready();
        INPUT_RECORD head{};
        if (!PeekConsoleInputW(input, &head, 1, &n) || n != 1 || head.EventType != KEY_EVENT ||
            head.Event.KeyEvent.uChar.UnicodeChar != L'T')
            throw std::runtime_error("a consumed resize leaked into a later peek");
    } else if (scenario == ResizeRead::mode_change) {
        if (!SetConsoleMode(input, ENABLE_VIRTUAL_TERMINAL_INPUT) ||
            !SetConsoleMode(input, ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_WINDOW_INPUT))
            tf_conpty::fail("SetConsoleMode(competing read reset)");
    } else if (scenario == ResizeRead::early_key || scenario == ResizeRead::empty_queue) {
        if (scenario == ResizeRead::early_key) ready();
        DWORD queued = 0;
        if (!GetNumberOfConsoleInputEvents(input, &queued) ||
            (queued == 0) != (scenario == ResizeRead::empty_queue))
            throw std::runtime_error("resize cleanup input arrived out of order");
        INPUT_RECORD discarded{};
        if (!ReadConsoleInputW(input, &discarded, 1, &n) || n != 1)
            tf_conpty::fail("ReadConsoleInputW(competing discard)");
        const auto acknowledged = size(discarded);
        if (acknowledged.X != 60 || acknowledged.Y != 24 ||
            !GetNumberOfConsoleInputEvents(input, &n) || n < queued)
            throw std::runtime_error("stale cleanup consumed a key or returned the wrong size");
        reply(nonce + 3, false, acknowledged);
    }
}

// Entry before QApplication/GO parsing. The containing Session owns this child
// and its blocking console read; the outer test Job keeps the fixed 25s bound.
// Commands Q <nonce> CR and X <nonce> CR arrive through public Session input.
// B <nonce> acknowledges the prefix of a finite burst; F writes the body and
// trailing marker before its own independent reply.
// Replies contain only independently queried child state, never requested size.
inline int size_child(const std::wstring& pipe_name) {
    const std::wstring prefix = L"\\\\.\\pipe\\TermForgeQtResize-v3-";
    if (pipe_name.rfind(prefix, 0) != 0 || pipe_name.size() > 180)
        throw std::runtime_error("Size fixture pipe name invalid");
    const auto separator = pipe_name.find(L'-', prefix.size());
    if (separator == std::wstring::npos) throw std::runtime_error("Size fixture owner missing");
    const auto owner_text = pipe_name.substr(prefix.size(), separator - prefix.size());
    std::string owner_digits;
    for (const wchar_t c : owner_text) {
        if (c < L'0' || c > L'9') throw std::runtime_error("Size fixture owner invalid");
        owner_digits += static_cast<char>(c);
    }
    const uint64_t owner = size_nonce(owner_digits);
    if (owner > MAXDWORD) throw std::runtime_error("Size fixture owner overflow");
    BOOL owned = FALSE;
    if (!IsProcessInJob(GetCurrentProcess(), nullptr, &owned) || !owned)
        throw std::runtime_error("Size child requires its owned Session Job");
    tf_conpty::Handle pipe(CreateFileW(pipe_name.c_str(), GENERIC_WRITE | FILE_WRITE_ATTRIBUTES,
                                     0, nullptr, OPEN_EXISTING, 0, nullptr));
    if (pipe.get() == INVALID_HANDLE_VALUE) tf_conpty::fail("CreateFile(size child pipe)");
    ULONG server = 0, server_session = 0; DWORD child_session = 0;
    if (!GetNamedPipeServerProcessId(pipe.get(), &server) ||
        !GetNamedPipeServerSessionId(pipe.get(), &server_session) ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &child_session))
        tf_conpty::fail("GetNamedPipeServerIdentity(size child)");
    if (server != owner || server_session != child_session)
        throw std::runtime_error("Size fixture server identity mismatch");
    // Nonblocking writes fail visibly if the caller stops draining; they never
    // wait on a full diagnostic pipe while the GUI is trying to close a child.
    DWORD pipe_mode = PIPE_NOWAIT;
    if (!SetNamedPipeHandleState(pipe.get(), &pipe_mode, nullptr, nullptr))
        tf_conpty::fail("SetNamedPipeHandleState(size child)");
    tf_conpty::Handle input(CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    tf_conpty::Handle output(CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (input.get() == INVALID_HANDLE_VALUE || output.get() == INVALID_HANDLE_VALUE)
        tf_conpty::fail("CreateFile(size child console)");
    if (!SetConsoleMode(input.get(), ENABLE_VIRTUAL_TERMINAL_INPUT))
        tf_conpty::fail("SetConsoleMode(size child input)");
    const auto reply = [&](uint64_t nonce, bool check_access = false, COORD event = {}) {
        SizeReply value; value.nonce = nonce; value.child_pid = GetCurrentProcessId();
        value.event_columns = event.X; value.event_rows = event.Y;
        CONSOLE_SCREEN_BUFFER_INFO state{};
        if (!GetConsoleScreenBufferInfo(output.get(), &state)) value.query_error = GetLastError();
        else {
            value.buffer_columns = state.dwSize.X; value.buffer_rows = state.dwSize.Y;
            value.window_left = state.srWindow.Left; value.window_top = state.srWindow.Top;
            value.window_right = state.srWindow.Right; value.window_bottom = state.srWindow.Bottom;
            if (check_access) verify_win32_resize(output.get(), value, state);
        }
        DWORD count = 0;
        if (!WriteFile(pipe.get(), &value, sizeof(value), &count, nullptr)) tf_conpty::fail("WriteFile(size child reply)");
        if (count != sizeof(value)) throw std::runtime_error("Size child reply pipe is full");
    };
    const auto write = [&](std::string_view text) {
        DWORD written = 0;
        if (!WriteFile(output.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr) ||
            written != text.size()) tf_conpty::fail("WriteFile(size child output)");
    };
    reply(0);
    std::string command;
    for (;;) {
        char character = 0; DWORD count = 0;
        if (!ReadFile(input.get(), &character, 1, &count, nullptr)) tf_conpty::fail("ReadFile(size child input)");
        if (count != 1) throw std::runtime_error("Size child input ended");
        if (character == '\n' && command.empty()) continue;
        if (character != '\r') {
            if (character < 0x20 || character > 0x7e || command.size() >= 23)
                throw std::runtime_error("Size child input command invalid");
            command += character;
            continue;
        }
        constexpr std::string_view races = "RKNLPMGD";
        const bool competing = !command.empty() && races.find(command[0]) != races.npos;
        if (command.size() < 3 || (!competing && std::string_view("QXFEBWAVS").find(command[0]) == std::string_view::npos) ||
            command[1] != ' ')
            throw std::runtime_error("Size child input command malformed");
        const auto nonce = size_nonce(std::string_view(command).substr(2));
        const bool exit = command[0] == 'X';
        const bool delayed_host = command[0] == 'S';
        if (command[0] == 'A' || command[0] == 'V' || delayed_host || competing) {
            const bool alternate = command[0] != 'A';
            const DWORD private_flags = competing ? ENABLE_EXTENDED_FLAGS | ENABLE_QUICK_EDIT_MODE | ENABLE_INSERT_MODE : 0;
            if (!SetConsoleMode(input.get(), private_flags | ENABLE_WINDOW_INPUT |
                                (alternate ? ENABLE_VIRTUAL_TERMINAL_INPUT : 0)))
                tf_conpty::fail("SetConsoleMode(Win32 window input)");
            if (alternate) {
                if (!SetConsoleMode(output.get(), ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT |
                                    ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN))
                    tf_conpty::fail("SetConsoleMode(Win32 alternate resize)");
                // The 1049h event itself is the arming witness. Report every
                // subsequent size record until all three real keys arrive.
                write("TF_PRIMARY\x1b[?1049h\x1b[HTF_CANDIDATE_");
            } else reply(nonce);
            std::wstring_view keys = L"TUI";
            bool ended = false;
            unsigned size_events = 0;
            for (size_t index = 0; !ended && (alternate || index < 128); ++index) {
                INPUT_RECORD record{}; DWORD count = 0;
                if (!ReadConsoleInputW(input.get(), &record, 1, &count) || count != 1)
                    tf_conpty::fail("ReadConsoleInputW(Win32 resize event)");
                if (record.EventType == WINDOW_BUFFER_SIZE_EVENT) {
                    // After entering the alternate buffer and the first resize
                    // event, the native size read has issued its cursor query.
                    // Advance before Qt dispatches that report.
                    ++size_events;
                    if (delayed_host && size_events == 3) write("\x1b[5;7H");
                    reply(nonce, false, record.Event.WindowBufferSizeEvent.dwSize);
                    if (competing && size_events == 1)
                        competing_resize(static_cast<ResizeRead>(command[0]), input.get(), output.get(), nonce, reply);
                }
                if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown) continue;
                const auto& key = record.Event.KeyEvent;
                if (!alternate) ended = key.uChar.UnicodeChar == L'~';
                else if (key.uChar.UnicodeChar) {
                    if (key.uChar.UnicodeChar != keys.front() || key.wRepeatCount != 1)
                        throw std::runtime_error("Win32 alternate resize changed the first input sequence");
                    keys.remove_prefix(1);
                    ended = keys.empty();
                }
            }
            if (!ended || !SetConsoleMode(input.get(), ENABLE_VIRTUAL_TERMINAL_INPUT))
                throw std::runtime_error("Win32 resize event phase did not finish");
            if (alternate) {
                if (delayed_host) {
                    CONSOLE_SCREEN_BUFFER_INFO info{};
                    if (size_events != 3 || !GetConsoleScreenBufferInfo(output.get(), &info) ||
                        info.dwCursorPosition.X != 6 || info.dwCursorPosition.Y != 4)
                        throw std::runtime_error("A delayed mapped CPR rewound the native application cursor");
                }
                write("\x1b[?1049l");
                constexpr std::wstring_view primary = L"TF_PRIMARY";
                wchar_t text[primary.size()]{};
                DWORD read = 0;
                if (!ReadConsoleOutputCharacterW(output.get(), text, static_cast<DWORD>(primary.size()),
                                                {0, 0}, &read) || read != primary.size() ||
                    std::wstring_view(text, read) != primary)
                    throw std::runtime_error("Win32 primary text was not restored after alternate resize");
            }
            reply(nonce + 1);
            command.clear();
            continue;
        }
        if (command[0] == 'E') write("\x1b[3J\x1b[H");
        if (command[0] == 'B' || command[0] == 'F') {
            if (command[0] == 'B') {
                write("TF_RESIZE_BEGIN\r\n");
                reply(nonce);
                command.clear();
                continue;
            }
            const std::string block(4096, 's');
            for (int chunk = 0; chunk < 512; ++chunk) write(block);
            write("\r\nTF_RESIZE_END\r\n");
        }
        reply(nonce, command[0] == 'W');
        if (exit) return 37;
        command.clear();
    }
}

} // namespace termforge::qt::test
