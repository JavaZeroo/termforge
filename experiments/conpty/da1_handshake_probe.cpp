// Compare the first two application DA1 responses across fresh fixed-ConPTY sessions.
// This is a diagnostic host. It explicitly controls all writes to the input pipe.
#include "session.hpp"
#include <fstream>
#include <iostream>
#include <string_view>

namespace {
const std::string attributes = "\x1b[?65;1;2;6;9;15;16;18;21;22;28;29c";
const std::array<std::string, 2> positions{"3;7", "4;8"};
const std::string ready = "TF-DA1-CHILD-READY";

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string hex(std::string_view input) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (const unsigned char c : input) {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
    return out;
}

std::string request(const std::string& position) {
    return "\x1b[" + position + "H\x1b[c\x1b[6n";
}

void emit(HANDLE out, const std::string& message) {
    DWORD count{};
    require(WriteFile(out, message.data(), static_cast<DWORD>(message.size()), &count, nullptr) &&
            count == message.size(), "child write failed");
}

std::string read_through(HANDLE in, wchar_t delimiter) {
    std::string bytes;
    while (bytes.size() < 128) {
        DWORD count{};
        wchar_t ch{};
        require(WaitForSingleObject(in, 4000) == WAIT_OBJECT_0 && ReadConsoleW(in, &ch, 1, &count, nullptr) &&
                count == 1 && ch < 128, "incomplete child input");
        bytes.push_back(static_cast<char>(ch));
        if (ch == delimiter) return bytes;
    }
    throw std::runtime_error("child input exceeded its fixed frame");
}

int receive() {
    BOOL owned{};
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    require(IsProcessInJob(GetCurrentProcess(), nullptr, &owned) && owned &&
            SetConsoleCP(CP_UTF8) && SetConsoleOutputCP(CP_UTF8) && SetConsoleMode(in, ENABLE_VIRTUAL_TERMINAL_INPUT) &&
            SetConsoleMode(out, ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT |
                                ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN), "child console setup failed");
    std::ofstream rows("child.hex", std::ios::binary);
    require(bool(rows), "could not open child report");
    emit(out, ready);
    rows << hex(read_through(in, L'G')) << std::endl;
    for (const auto& position : positions) {
        emit(out, request(position));
        rows << hex(read_through(in, L'R')) << std::endl;
    }
    require(bool(rows), "child report write failed");
    return 0;
}

void observe(const std::filesystem::path& exe, const std::filesystem::path& path, bool answer_startup) {
    require(std::filesystem::create_directory(path), "provide a fresh directory for each run");
    std::array<uint8_t,16> session_id{};
    require(BCryptGenRandom(nullptr, session_id.data(), static_cast<ULONG>(session_id.size()),
                            BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0, "session identity unavailable");
    tf_conpty::Session s(tf_conpty::Backend::for_qt_product(session_id));
    s.start(exe.wstring(), L"--child", {}, path.wstring(), {91,25});
    require(s.wait_text(ready, 5000), "missing child readiness");
    const auto before_gate = s.output();
    const auto startup = before_gate.find("\x1b[c");
    require(startup < before_gate.find(ready), "missing startup DA1 before child gate");
    std::vector<std::string> writes;
    const auto deliver = [&](const std::string& bytes) {
        std::string delivered;
        s.send(bytes, [&](size_t n) { delivered.append(bytes, delivered.size(), n); });
        require(bytes == delivered, "partial diagnostic host write");
        writes.push_back(std::move(delivered));
    };
    // The same gate character opens both sessions. The request the child emits
    // after that gate cannot be mistaken for the startup request.
    deliver((answer_startup ? attributes : std::string{}) + "G");
    for (const auto& position : positions) {
        require(s.wait_text(request(position), 5000), "application query missing from transport");
        deliver(attributes + "\x1b[" + position + "R");
    }
    require(s.wait_exit(5000) && s.exit_code == 0, "child did not exit successfully");
    s.close();
    require(s.cleanup_complete && s.active_after == 0 && !s.capture_overflow &&
            (s.read_error == ERROR_SUCCESS || s.read_error == ERROR_BROKEN_PIPE),
            "incomplete diagnostic session");
    std::ofstream record(path / "transport.hex", std::ios::binary);
    record << hex(s.output()) << '\n';
    std::ofstream sent(path / "host-writes.hex", std::ios::binary);
    for (const auto& bytes : writes) sent << hex(bytes) << '\n';
    record.close();
    sent.close();
    require(bool(record) && bool(sent), "could not save host observations");
    std::cerr << (answer_startup ? "answered" : "silent") << " flags=" << s.backend_creation_flags()
              << " exit=" << s.exit_code << " active_after=" << s.active_after << " cleanup_verified=true\n";
}
}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--child") return receive();
        require(argc == 2, "usage: da1_handshake_probe EXISTING_OUTPUT_ROOT");
        BOOL owned{};
        DWORD count{};
        char gate[3]{};
        require(ReadFile(GetStdHandle(STD_INPUT_HANDLE), gate, sizeof(gate), &count, nullptr) &&
                count == sizeof(gate) && std::string_view(gate, count) == "GO\n" &&
                IsProcessInJob(GetCurrentProcess(), nullptr, &owned) && owned, "host requires the owned Job gate");
        const auto exe = std::filesystem::canonical(argv[0]), root = std::filesystem::canonical(argv[1]);
        observe(exe, root / "silent", false);
        observe(exe, root / "answered", true);
        std::cout << "{\"scenario\":\"raw-fixed-conpty-da1-handshake\",\"sessions_recorded\":2}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
