// Layered DSR 6n reply evidence for the formal C++/Qt/fixed-ConPTY path.
//
// The confirmed core contract (experiments/core/reply_test.cpp) answers a cursor
// position query with ESC[row;colR, both 1-based. This test fixes one bounded
// primary-screen scenario (write two printable ASCII cells from home, then ask
// ESC[6n) and separates four layers:
//
//   1. raw fixed-ConPTY transport with no host reply: does conhost answer by
//      itself? (it must not; the pinned source's ConPTY path suppresses replies)
//   2. raw fixed-ConPTY transport with a distinct diagnostic reply: do bytes
//      written by the host reach the real child unchanged?
//   3. the product SessionModel path: core reply -> Qt write-back -> ConPTY ->
//      the real child receives the contract bytes ESC[1;3R.
//
// The child is this same executable re-entered through --query-child. It only
// enables the console's VT input/output modes, writes the fixed source once and
// records the exact UTF-16 input units it receives, so the observed bytes do not
// depend on the implementation under test. Test-only: no product behavior,
// default entry or query support is changed.
#include "terminal_session.hpp"
#include "font_observation.hpp"
#include "tui_test_support.hpp"
#include "../../experiments/conpty/session.hpp"
#include "../../experiments/conpty/mark_readback_probe.hpp"
#include "../../experiments/core/text_projection.hpp"
#include "../../experiments/core/text_selection.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using termforge::qt::SessionModel;

// Fixed bounded scenario: a fresh 80x24 primary screen writes two printable
// ASCII cells from home and then asks for the cursor position. The independent
// literal expectation follows the existing reply contract, not this test's
// implementation: 1-based row 1, column 3 => ESC[1;3R.
constexpr std::string_view query_source = "AB\x1b[6n";
constexpr std::string_view contract_reply = "\x1b[1;3R";
// A deliberately wrong position used only by the raw diagnostic control; it
// proves the host-written bytes reach the child and are not produced by conhost.
constexpr std::string_view distinct_reply = "\x1b[9;9R";
constexpr std::string_view adjacent_emoji_row = "L🙂👩‍💻1️⃣🙂R";
constexpr DWORD child_reply_timeout_ms = 4000;
constexpr ULONGLONG query_observe_timeout_ms = 5000;
constexpr ULONGLONG child_exit_timeout_ms = 8000;
constexpr ULONGLONG product_finish_timeout_ms = 12000;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string hex(std::string_view bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (const unsigned char byte : bytes) {
        result += digits[byte >> 4];
        result += digits[byte & 15];
    }
    return result;
}

std::string read_binary(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(bool(input), "expected child result file is missing");
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void write_binary(const std::filesystem::path& path, std::string_view bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    require(bool(output), "child result file could not be created");
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    require(bool(output), "child result file write failed");
}

// Minimal field extraction for the child's own bounded metadata envelope. The
// raw received bytes are also written separately and cross-checked; this parser
// never feeds the expected reply value.
std::string metadata_field(const std::string& json, std::string_view key) {
    const std::string quoted = "\"" + std::string(key) + "\":";
    const auto begin = json.find(quoted);
    require(begin != std::string::npos, "child metadata field is missing");
    auto value = begin + quoted.size();
    auto end = json.find_first_of(",}", value);
    require(end != std::string::npos, "child metadata field is unterminated");
    return json.substr(value, end - value);
}

std::string metadata_hex(const std::string& json, std::string_view key) {
    const auto field = metadata_field(json, key);
    require(field.size() >= 2 && field.front() == '"' && field.back() == '"',
            "child metadata hex field is not quoted");
    return field.substr(1, field.size() - 2);
}

bool metadata_bool(const std::string& json, std::string_view key) {
    const auto field = metadata_field(json, key);
    require(field == "true" || field == "false", "child metadata boolean field is invalid");
    return field == "true";
}

unsigned long metadata_number(const std::string& json, std::string_view key) {
    const auto field = metadata_field(json, key);
    require(!field.empty() && field.find_first_not_of("0123456789") == std::string::npos,
            "child metadata number field is invalid");
    return std::stoul(field);
}

struct ChildObservation {
    std::string raw;
    std::string metadata;
    unsigned long pid = 0;
    bool timed_out = false;
    bool complete = false;
};

ChildObservation read_child(const std::filesystem::path& result) {
    ChildObservation observation;
    observation.raw = read_binary(result);
    observation.metadata = read_binary(result.string() + ".json");
    observation.pid = metadata_number(observation.metadata, "pid");
    observation.timed_out = metadata_bool(observation.metadata, "timed_out");
    observation.complete = metadata_bool(observation.metadata, "complete");
    // The independently written raw bytes and the metadata projection must agree.
    require(metadata_hex(observation.metadata, "received_hex") == hex(observation.raw),
            "child metadata disagrees with its raw received bytes");
    require(metadata_hex(observation.metadata, "source_hex") == hex(query_source),
            "child metadata source differs from the fixed source");
    require(metadata_hex(observation.metadata, "contract_reply_hex") == hex(contract_reply),
            "child metadata contract expectation differs from the confirmed reply contract");
    return observation;
}

void write_source(HANDLE output, std::string_view source) {
    DWORD written = 0;
    require(WriteFile(output, source.data(), static_cast<DWORD>(source.size()), &written,
                      nullptr) &&
                written == source.size(),
            "query child source write failed");
}

std::string exchange(HANDLE input, HANDLE output, std::string_view source, bool& timed_out, bool& complete) {
    write_source(output, source);
    std::string received;
    timed_out = false;
    complete = false;
    const ULONGLONG deadline = GetTickCount64() + child_reply_timeout_ms;
    while (!complete) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            timed_out = true;
            break;
        }
        const DWORD state = WaitForSingleObject(input, static_cast<DWORD>(deadline - now));
        if (state == WAIT_TIMEOUT) {
            timed_out = true;
            break;
        }
        require(state == WAIT_OBJECT_0, "query child console wait failed");
        wchar_t units[64];
        DWORD count = 0;
        require(ReadConsoleW(input, units, 64, &count, nullptr) && count,
                "query child console read failed");
        for (DWORD i = 0; i < count; ++i) {
            require(units[i] >= 0 && units[i] <= 127, "query child reply is not ASCII");
            received.push_back(static_cast<char>(units[i]));
            require(received.size() <= 1024, "query child reply exceeds its fixed budget");
            if (units[i] == L'R') {
                require(i + 1 == count, "query child received trailing input after the reply");
                complete = true;
                break;
            }
        }
    }
    return received;
}

// Read glyphs without querying cursor info, which can itself cause a DSR.
std::string native_marker_grid(HANDLE output) {
    constexpr SHORT columns = 91, rows = 20;
    std::array<CHAR_INFO, columns * rows> cells{};
    SMALL_RECT bounds{0, 0, columns - 1, rows - 1};
    require(ReadConsoleOutputW(output, cells.data(), {columns, rows}, {0, 0}, &bounds) &&
            bounds.Left == 0 && bounds.Top == 0 && (bounds.Bottom == rows - 1 || bounds.Bottom == 13) &&
            (bounds.Right == columns - 1 || bounds.Right == 60), "native marker grid read failed");
    std::string grid;
    for (int row = 0; row <= bounds.Bottom; ++row)
        for (int column = 0; column <= bounds.Right; ++column) {
            const auto cell = cells[row * columns + column].Char.UnicodeChar;
            grid.push_back(cell == L'W' || cell == L'X' ? static_cast<char>(cell) : ' ');
        }
    return grid;
}

std::string native_content_strip(HANDLE output) {
    std::array<CHAR_INFO, 4 * 25> cells{};
    SMALL_RECT bounds{8, 0, 11, 24};
    require(ReadConsoleOutputW(output, cells.data(), {4, 25}, {0, 0}, &bounds) &&
            bounds.Left == 8 && bounds.Right == 11 && bounds.Top == 0 && bounds.Bottom == 24,
            "native content strip read failed");
    std::string result;
    for (const auto& cell : cells) {
        const auto ch = cell.Char.UnicodeChar;
        result.push_back(ch == 0 ? ' ' : ch < 128 ? static_cast<char>(ch) : '?');
    }
    return result;
}

std::string native_style_grid(HANDLE output) {
    std::array<CHAR_INFO, 91 * 25> cells{};
    SMALL_RECT bounds{0, 0, 90, 24};
    require(ReadConsoleOutputW(output, cells.data(), {91, 25}, {0, 0}, &bounds) &&
            bounds.Left == 0 && bounds.Top == 0 && bounds.Right == 90 && bounds.Bottom == 24,
            "incomplete native style grid");
    std::string result;
    for (const auto& cell : cells) {
        const auto ch = cell.Char.UnicodeChar;
        result.push_back(ch == 0 ? ' ' : ch < 128 ? static_cast<char>(ch) : '?');
    }
    return result;
}

enum class CursorTrace { single_query, fixed_grid, saved_resize, content, style_grid, native_text, streamed_writes, gated_grid, cell_grid, attributes, local_clear };

// Independent of the CPR channel (which comes from the Qt session). The
// attribute and clear-screen samples are all single-unit ASCII.
std::string native_ascii_grid(HANDLE output) {
    std::string grid;
    for (SHORT row = 0; row < 25; ++row) {
        wchar_t line[91]{};
        DWORD read{};
        require(ReadConsoleOutputCharacterW(output, line, 91, {0, row}, &read) && read == 91,
                "ASCII row readback failed");
        for (const auto unit : line) {
            require(unit <= 127, "unexpected non-ASCII unit in console row");
            grid.push_back(static_cast<char>(unit));
        }
    }
    return grid;
}

#include "dense_mark_comparison.hpp"
#include "native_text_positions.hpp"
#include "erase_display_comparison.hpp"

int query_child(const std::filesystem::path& result, CursorTrace trace = CursorTrace::single_query,
                bool wait_for_copy = false, bool dense_marks = false) {
    try {
        const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
        const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
        require(input && input != INVALID_HANDLE_VALUE, "query child console input unavailable");
        require(output && output != INVALID_HANDLE_VALUE, "query child console output unavailable");
        BOOL owned = FALSE;
        require(IsProcessInJob(GetCurrentProcess(), nullptr, &owned) && owned,
                "query child must run inside the owned Session Job");
        require(SetConsoleCP(CP_UTF8) && SetConsoleOutputCP(CP_UTF8),
                "query child UTF-8 codepage setup failed");
        require(SetConsoleMode(input, ENABLE_VIRTUAL_TERMINAL_INPUT),
                "query child VT input mode setup failed");
        require(SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT |
                                          ENABLE_VIRTUAL_TERMINAL_PROCESSING |
                                          DISABLE_NEWLINE_AUTO_RETURN),
                "query child VT output mode setup failed");
        if (trace == CursorTrace::local_clear) {
            const auto cpr = [&](const std::string& prefix) {
                bool timed_out, complete;
                const auto bytes = exchange(input, output, prefix + "\x1b[6n", timed_out, complete);
                require(complete && !timed_out, "local clear cursor reply incomplete");
                return bytes;
            };
            const auto before = cpr(read_binary("source"));
            write_binary("ready", before);
            wchar_t key{};
            DWORD count{};
            require(WaitForSingleObject(input, child_reply_timeout_ms) == WAIT_OBJECT_0 &&
                    ReadConsoleW(input, &key, 1, &count, nullptr) && count == 1 && key == L'a',
                    "clear leaked a key or lost the first following key");
            // Inspect cells before issuing another query. A later CPR must
            // not be able to mask an overtaking key or stale native content.
            write_binary("cleared", native_ascii_grid(output));
            const auto cleared = native_text_cursor(output);
            const auto after = cpr("");
            const auto written = cpr("Y");
            write_binary("final", native_ascii_grid(output));
            write_binary("native-cursors", cleared + native_text_cursor(output));
            write_binary(result, before + "a" + after + written);
            return 0;
        }
        if (trace != CursorTrace::single_query) {
            std::ifstream phases("sources.hex");
            std::ofstream replies(result, std::ios::binary);
            require(bool(phases) && bool(replies), "Cursor trace files unavailable");
            std::string line;
            size_t count = 0;
            std::string native_positions;
            while (std::getline(phases, line)) {
                const auto phase = std::to_string(count);
                const bool gated = trace == CursorTrace::saved_resize || trace == CursorTrace::content ||
                                   trace == CursorTrace::style_grid || trace == CursorTrace::gated_grid ||
                                   trace == CursorTrace::cell_grid;
                if (gated) {
                    const auto deadline = GetTickCount64() + child_reply_timeout_ms;
                    while (!std::filesystem::exists("release-" + phase) && GetTickCount64() < deadline) Sleep(2);
                    require(std::filesystem::exists("release-" + phase), "cursor trace resize gate timed out");
                }
                const auto bytes = QByteArray::fromHex(QByteArray::fromStdString(line));
                const bool streamed = trace == CursorTrace::streamed_writes || trace == CursorTrace::attributes ||
                                      trace == CursorTrace::native_text;
                if (streamed && !bytes.endsWith("\x1b[6n")) {
                    write_source(output, bytes.toStdString());
                    ++count;
                    continue;
                }
                const auto source = streamed ? bytes.toStdString() : bytes.toStdString() + "\x1b[6n";
                bool timed_out, complete;
                const auto received = exchange(input, output, source, timed_out, complete);
                if (trace == CursorTrace::native_text) native_positions += native_text_cursor(output);
                replies << hex(received) << std::endl;
                require(bool(replies) && complete && !timed_out, "Cursor phase reply incomplete");
                if (gated) {
                    if (trace == CursorTrace::gated_grid || trace == CursorTrace::cell_grid) {
                        CONSOLE_SCREEN_BUFFER_INFO info{};
                        require(GetConsoleScreenBufferInfo(output, &info), "child console dimensions unavailable");
                        if (trace == CursorTrace::cell_grid)
                            write_binary("cells-" + phase, read_native_cells(output, info));
                        if (dense_marks) write_binary("dense-grid-" + phase, dense_native_grid(output, info));
                        write_binary("cursor-" + phase, std::to_string(info.dwCursorPosition.Y - info.srWindow.Top + 1) +
                                     ";" + std::to_string(info.dwCursorPosition.X - info.srWindow.Left + 1));
                        write_binary("size-" + phase, std::to_string(info.srWindow.Right - info.srWindow.Left + 1) +
                                     "x" + std::to_string(info.srWindow.Bottom - info.srWindow.Top + 1));
                    } else {
                        write_binary("cells-" + phase, trace == CursorTrace::content ?
                                     native_content_strip(output) : trace == CursorTrace::style_grid ? native_style_grid(output) : native_marker_grid(output));
                    }
                    write_binary("done-" + phase, "");
                }
                ++count;
            }
            if (trace == CursorTrace::attributes) write_binary("native-grid", native_ascii_grid(output));
            if (trace == CursorTrace::native_text) {
                write_binary("native-cursor.hex", native_positions);
                write_binary("native-suffixes", native_text_suffixes(output));
            }
            if (wait_for_copy) {
                write_binary("copy-ready", "");
                const auto deadline = GetTickCount64() + product_finish_timeout_ms;
                while (!std::filesystem::exists("copy-done") && GetTickCount64() < deadline) Sleep(2);
                require(std::filesystem::exists("copy-done"), "live clipboard check did not finish");
            }
            // The parent validates the exact phase count for the selected reference.
            return phases.eof() && count > 0 ? 0 : 5;
        }
        bool timed_out, complete;
        const auto received = exchange(input, output, query_source, timed_out, complete);
        write_binary(result, received);
        std::ofstream metadata(result.string() + ".json", std::ios::binary | std::ios::trunc);
        require(bool(metadata), "query child metadata file could not be created");
        metadata << "{\"schema\":\"termforge-query-child-v1\",\"pid\":" << GetCurrentProcessId()
                 << ",\"source_hex\":\"" << hex(query_source) << "\",\"contract_reply_hex\":\""
                 << hex(contract_reply) << "\",\"received_hex\":\"" << hex(received)
                 << "\",\"received_bytes\":" << received.size()
                 << ",\"timed_out\":" << (timed_out ? "true" : "false")
                 << ",\"complete\":" << (complete ? "true" : "false") << ",\"vt_input_mode\":true}\n";
        metadata.close();
        require(bool(metadata), "query child metadata write failed");
        return complete ? 0 : (timed_out ? 42 : 43);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "query child: %s\n", error.what());
        return 5;
    }
}

std::wstring child_arguments(const std::filesystem::path& result) {
    return L"--query-child \"" + result.wstring() + L"\"";
}

struct RawStage {
    std::string backend;
    DWORD creation_flags = 0;
    std::string transport_hex;
    std::string received_hex;
    bool query_seen = false;
    bool timed_out = false;
    bool complete = false;
    DWORD exit_code = 0;
    DWORD child_pid = 0;
    bool cleanup_verified = false;
};

// Direct fixed-ConPTY run without SessionModel. Passing no reply keeps the host
// silent (does conhost answer the child itself?); passing distinct_reply proves
// the host->ConPTY->child byte path. Neither run uses the product reply code.
RawStage run_raw(const std::filesystem::path& executable, const std::filesystem::path& directory,
                 const std::filesystem::path& result, std::optional<std::string> reply) {
    RawStage stage;
    tf_conpty::Session session(tf_conpty::Backend::configured());
    stage.backend = session.backend_identity();
    stage.creation_flags = session.backend_creation_flags();
    require(stage.backend != "system", "raw control must load the fixed bundled ConPTY backend");
    session.start(executable.wstring(), child_arguments(result), {}, directory.wstring(), {80, 24});
    stage.child_pid = session.pid;
    const ULONGLONG observe_deadline = GetTickCount64() + query_observe_timeout_ms;
    while (GetTickCount64() < observe_deadline) {
        if (session.output().find(query_source) != std::string::npos) {
            stage.query_seen = true;
            break;
        }
        if (session.wait_exit(2)) break;
        Sleep(2);
    }
    require(stage.query_seen, "raw control did not observe the child's fixed source on the ConPTY transport");
    if (reply) session.send(*reply);
    bool exited = false;
    const ULONGLONG exit_deadline = GetTickCount64() + child_exit_timeout_ms;
    while (GetTickCount64() < exit_deadline) {
        if (session.wait_exit(5)) {
            exited = true;
            break;
        }
    }
    stage.transport_hex = hex(session.output());
    require(exited, "raw control child did not exit within its bounded deadline");
    stage.exit_code = session.exit_code;
    session.close();
    session.check_reader();
    require(session.cleanup_complete && session.active_after == 0 && !session.capture_overflow,
            "raw control did not reclaim its owned child, host and pipes");
    stage.cleanup_verified = true;
    const auto child = read_child(result);
    require(child.pid == session.pid, "raw control child identity mismatch");
    stage.received_hex = hex(child.raw);
    stage.timed_out = child.timed_out;
    stage.complete = child.complete;
    return stage;
}

struct ProductStage {
    std::string backend;
    std::string transport_hex;
    size_t query_offset = 0;
    bool da1_startup_observed = false;
    int core_row = 0;
    int core_column = 0;
    std::string core_row0_hex;
    std::string expected_hex = hex(contract_reply);
    std::string received_hex;
    bool timed_out = false;
    bool complete = false;
    DWORD exit_code = 0;
    DWORD child_pid = 0;
    bool natural_exit = false;
    bool cleanup_verified = false;
    bool output_eof = false;
    DWORD active_after = 0;
};

// Product path: the real SessionModel feeds parsed transport into the recovery
// Parser and writes take_replies() back through its shared bounded input queue.
ProductStage run_product(const std::filesystem::path& executable, const std::filesystem::path& directory,
                         const std::filesystem::path& result) {
    SessionModel model;
    model.enable_transport_capture();
    require(model.start(executable.wstring(), child_arguments(result), directory.wstring()),
            "product SessionModel did not start the fixed ConPTY child");
    QElapsedTimer lifecycle;
    lifecycle.start();
    while (!model.finished() && lifecycle.elapsed() < static_cast<qint64>(product_finish_timeout_ms)) {
        // Dispatch only posted session events. DSR, EOF and completion must
        // progress even when the GUI does not run a periodic poll timer.
        QCoreApplication::sendPostedEvents(&model, QEvent::MetaCall);
        QThread::msleep(1);
        if (!model.error().isEmpty()) throw std::runtime_error(model.error().toStdString());
    }
    require(model.finished(), "product SessionModel did not finish within its bounded deadline");

    ProductStage stage;
    stage.backend = model.configuration_identity().toStdString();
    const auto transport = model.transport_capture();
    stage.transport_hex = hex(transport);
    stage.da1_startup_observed = transport.find("\x1b[c") != std::string::npos;
    const auto query = transport.find(query_source);
    require(query != std::string::npos,
            "product transport did not carry the child's exact fixed source");
    stage.query_offset = query;
    const auto& screen = model.screen();
    stage.core_row = screen.row;
    stage.core_column = screen.column;
    require(screen.width() == 80 && screen.height() == 24,
            "product core grid is not the fixed 80x24 primary screen");
    const auto row0 = termforge::project_line(screen.visible_lines()[0]).text;
    stage.core_row0_hex = hex(row0);
    require(row0 == "AB", "product core primary row does not contain the fixed AB source");
    require(stage.core_row == 0 && stage.core_column == 2,
            "product core protocol cursor after the fixed source is not row 1 column 3");
    stage.exit_code = model.exit_code();
    stage.child_pid = model.resize_state().child_pid;
    stage.natural_exit = model.natural_exit();
    stage.cleanup_verified = model.cleanup_verified();
    stage.output_eof = model.output_eof();
    stage.active_after = model.active_processes_after();
    require(model.natural_exit() && model.cleanup_verified() && model.active_processes_after() == 0,
            "product SessionModel natural exit or owned cleanup was not verified");

    const auto child = read_child(result);
    require(child.pid == stage.child_pid, "product child identity mismatch");
    stage.received_hex = hex(child.raw);
    stage.timed_out = child.timed_out;
    stage.complete = child.complete;
    std::cerr << "{\"schema\":\"termforge-qt-query-reply-product-v1\",\"backend\":\""
              << stage.backend << "\",\"transport_hex\":\"" << stage.transport_hex
              << "\",\"query_offset\":" << stage.query_offset << ",\"da1_startup_observed\":"
              << (stage.da1_startup_observed ? "true" : "false") << ",\"core_cursor\":["
              << stage.core_row << ',' << stage.core_column << "],\"core_row0_hex\":\""
              << stage.core_row0_hex << "\",\"expected_hex\":\"" << stage.expected_hex
              << "\",\"received_hex\":\"" << stage.received_hex << "\",\"timed_out\":"
              << (stage.timed_out ? "true" : "false") << ",\"complete\":"
              << (stage.complete ? "true" : "false") << ",\"child_pid\":" << stage.child_pid
              << ",\"exit_code\":" << stage.exit_code << ",\"natural_exit\":"
              << (stage.natural_exit ? "true" : "false") << ",\"cleanup_verified\":"
              << (stage.cleanup_verified ? "true" : "false") << ",\"active_after\":"
              << stage.active_after << ",\"presented_done\":null}\n";
    return stage;
}

#include "grid_style_comparison.hpp"
#include "focus_comparison.hpp"
#include "native_glyph_comparison.hpp"

// The child receives only the recorded inputs. Collect the entire trajectory
// before comparing its DSR replies with the independent WindTerm observation.
int compare_cursor_trace(const std::filesystem::path& exe, const std::filesystem::path& directory,
                         const std::filesystem::path& reference, std::string_view option) {
    const auto document = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference)));
    const bool content = option == "--ris-content-reference";
    const bool style_grid = option == "--grid-style-reference";
    const auto record = (content || style_grid) ? document.object() : document.object().value("reference").toObject();
    const bool resized = option == "--saved-cursor-reference";
    const bool margin_case = option == "--duplicate-margin-reference";
    const auto case_id = document.object().value("case_id").toString();
    const bool ris_resize = resized && case_id.startsWith(QStringLiteral("ris-return-"));
    const auto axis_case = case_id.section('-', -1);
    const bool height_case = axis_case == QStringLiteral("short") || axis_case == QStringLiteral("tall");
    if (style_grid)
        require(record.value("case") == QStringLiteral("grid-style-switch"), "wrong grid style reference");
    else if (content)
        require(record.value("case") == QStringLiteral("ris-content-pages"), "wrong content reference");
    else if (resized)
        require(case_id == (ris_resize ? QStringLiteral("ris-return-") : QStringLiteral("saved-return-")) + axis_case &&
                    (height_case || axis_case == QStringLiteral("narrow") || axis_case == QStringLiteral("wide")),
                "wrong saved cursor reference file");
    else if (margin_case)
        require(document.object().value("case_id").toString() == QStringLiteral("alternate-duplicate-margin"),
                "wrong duplicate-margin reference file");
    else
        require(document.object().value("schema").toString() == QStringLiteral("termforge-original-alternate-ris-followup-summary-v1"),
                "wrong RIS reference file");
    const auto phases = record.value("phases").toArray();
    require(!phases.isEmpty(), "empty cursor trace");
    const auto grid = resized ? phases.at(0).toObject().value("frozen_grid").toArray() : record.value("grid").toArray();
    require(grid.size() == 2 && grid[0].toInt() == 91 && grid[1].toInt() == (resized ? 20 : 25) &&
            phases.size() == (content ? 8 : ris_resize ? 9 : resized ? 6 : 14),
            "invalid cursor reference geometry or phase count");
    std::ofstream sources(directory / "sources.hex");
    for (int index = 0; index < phases.size(); ++index) {
        const auto phase = phases[index].toObject();
        const auto source = phase.value("source_hex").toString().toLatin1();
        require(phase.value("phase").toInt(-1) == index && phase.value("source_hex").isString() &&
                (resized || !source.isEmpty()) &&
                QByteArray::fromHex(source).toHex() == source, "invalid cursor phase input");
        sources << source.toStdString() << '\n';
    }
    sources.close();
    require(bool(sources), "could not write cursor inputs");

    SessionModel model;
    std::unique_ptr<termforge::qt::TerminalWidget> terminal;
    GridStyleComparison comparison;
    if (style_grid) {
        using termforge::qt::TerminalWidget;
        TerminalWidget::setHistoryScrollbarEnabledForTest(false);
        terminal = std::make_unique<TerminalWidget>(model);
        const int margin = TerminalWidget::content_margin();
        terminal->resize(2 * margin + 91 * terminal->cell_width(), 3 * margin + 26 * terminal->cell_height());
        terminal->show();
    }
    model.enable_transport_capture();
    require(model.resize(91, grid[1].toInt()) &&
            model.start(exe.wstring(), style_grid ? L"--style-grid-child" : content ? L"--content-child" : resized ? L"--saved-cursor-child" : L"--cursor-child", directory.wstring()),
            "could not start the cursor trace session");
    QElapsedTimer lifecycle;
    lifecycle.start();
    int differences = 0;
    if (resized || content || style_grid) {
        require(model.uses_host_resize_maps(), "saved cursor test requires the product resize path");
        const auto wait = [&](auto ready, const char* failure) {
            while (!ready() && !model.finished() && model.error().isEmpty() &&
                   lifecycle.elapsed() < static_cast<qint64>(product_finish_timeout_ms)) QTest::qWait(3);
            require(ready(), failure);
        };
        for (int index = 0; index < phases.size(); ++index) {
            const auto phase = phases[index].toObject();
            const auto size = (content || style_grid) ? grid : phase.value("frozen_grid").toArray();
            require(size.size() == 2, "missing saved cursor grid");
            const int width = size[0].toInt(), height = size[1].toInt();
            require((content || style_grid) ? width == 91 && height == 25 : height_case ? width == 91 && (height == 14 || height == 20)
                                : height == 20 && (width == 61 || width == 91), "invalid saved cursor grid");
            require(model.resize(width, height), "saved cursor resize failed");
            wait([&] {
                const auto state = model.resize_state();
                return !state.pending && state.transport_columns == width && state.transport_rows == height &&
                       model.screen().width() == width && model.screen().height() == height;
            }, "saved cursor resize did not complete");
            write_binary(directory / ("release-" + std::to_string(index)), "");
            wait([&] { return std::filesystem::exists(directory / ("done-" + std::to_string(index))); },
                 "saved cursor child did not receive the phase reply");
            if (style_grid) {
                differences += comparison.check(index, phase, model, *terminal,
                    read_binary(directory / ("cells-" + std::to_string(index))));
                continue;
            }
            if (content) {
                const auto native = read_binary(directory / ("cells-" + std::to_string(index)));
                require(native.size() == 100, "incomplete native content strip");
                const auto collect = [](const auto& lines) {
                    QJsonObject rows;
                    int row = 0;
                    for (const auto& line : lines) {
                        ++row;
                        std::string word;
                        for (int col = 8; col < 12; ++col)
                            word += line[col].text.empty() ? " " : line[col].text;
                        if (word != "    ") rows.insert(QString::number(row), QString::fromStdString(word));
                    }
                    return rows;
                };
                QJsonObject native_rows;
                for (int row = 0; row < 25; ++row) {
                    const auto word = native.substr(4 * row, 4);
                    if (word != "    ") native_rows.insert(QString::number(row + 1), QString::fromStdString(word));
                }
                QJsonObject observed{{"phase",index},{"native",native_rows},
                    {"visible",collect(model.screen().visible_lines())},{"history",collect(model.screen().history_lines())},
                    {"history_rows",static_cast<int>(model.screen().scrollback_lines())},
                    {"alternate",model.screen().active_buffer() == termforge::ScreenBuffer::alternate}};
                std::cerr << "RIS content " << QJsonDocument(observed).toJson(QJsonDocument::Compact).toStdString() << '\n';
                const auto final = phases.last().toObject();
                const auto pages = final.value("pages").toArray();
                const int history_rows = final.value("max").toInt(-1);
                const auto top = pages.first().toObject().value("nonblank_rows").toObject();
                QJsonObject expected_history;
                for (auto it = top.begin(); it != top.end(); ++it)
                    if (it.key().toInt() <= history_rows) expected_history.insert(it.key(), it.value());
                const bool alternate = phase.value("alternate").toBool();
                auto expected = phase.value("pages").toArray().last().toObject().value("nonblank_rows").toObject();
                if (index == 2) {
                    // The original paints the active alternate marker with a different signature.
                    require(expected.size() == 1 && expected.begin().value() == QStringLiteral("?"),
                            "missing occupied alternate marker cell");
                    expected.begin().value() = QStringLiteral("ALTT");
                } else if (index == 6 && phase.value("source_hex") == QStringLiteral("1b5b3f3130343968")) {
                    // A fresh alternate page contains none of the restored primary's text.
                    expected = {};
                } else if (index >= 4 && !alternate) {
                    // Confirmed #334 policy: new output after RIS remains visible.
                    expected.insert(QStringLiteral("8"), QStringLiteral("POST"));
                }
                require(observed.value("alternate").toBool() == alternate &&
                        observed.value("visible").toObject() == expected && native_rows == expected,
                        "post-RIS primary/alternate text differs from the content contract");
                if (index >= 3 && !alternate)
                    require(model.screen().scrollback_lines() == static_cast<size_t>(history_rows) &&
                            observed.value("history").toObject() == expected_history, "archived alternate rows differ");
                continue;
            }
            // WindTerm's document API also exposes the hidden primary text;
            // compare cells only when the source has made the primary visible.
            const int restore = ris_resize ? 2 : (axis_case == QStringLiteral("narrow") || axis_case == QStringLiteral("short")) ? 3 : 4;
            const bool primary = index == 0 || index >= restore;
            if ((model.screen().active_buffer() == termforge::ScreenBuffer::primary) != primary) ++differences;
            if (!primary) continue;
            const auto markers = phase.value("markers").toArray();
            std::string expected_native(width * height, ' ');
            int found = 0;
            for (const auto& line : model.screen().visible_lines())
                for (int column = 0; column < width; ++column)
                    if (line[column].text == "X" || line[column].text == "W") ++found;
            if (found != markers.size()) ++differences;
            for (const auto& value : markers) {
                const auto marker = value.toObject();
                const int row = marker.value("document_line").toInt(-1) - (height_case ? phase.value("scroll").toInt() : 0);
                const int col = marker.value("column").toInt(-1);
                require(row >= 0 && row < height && col >= 0 && col < width, "reference marker is outside the primary grid");
                if (height_case)
                    require(marker.value("rect").toObject().value("y").toInt(-1) == row * 18,
                            "reference scroll offset and measured cell rectangle disagree");
                const auto label = marker.value("label").toString();
                require(label == QStringLiteral("W") || label == QStringLiteral("X"), "invalid saved cursor marker");
                expected_native[row * width + col] = label.at(0).toLatin1();
                if (model.screen().visible_lines()[row][col].text != marker.value("label").toString().toStdString()) {
                    ++differences;
                    std::cerr << "saved cursor marker differs at phase " << index << " cell " << row << ',' << col << '\n';
                }
            }
            const auto native = read_binary(directory / ("cells-" + std::to_string(index)));
            if (native != expected_native) {
                ++differences;
                std::cerr << "native marker grid differs at phase " << index << '\n';
                for (size_t cell = 0; cell < native.size(); ++cell)
                    if (native[cell] != ' ') std::cerr << native[cell] << " at " << cell / width << ',' << cell % width << '\n';
            }
        }
    }
    while (!model.finished() && lifecycle.elapsed() < static_cast<qint64>(product_finish_timeout_ms))
        QTest::qWait(5);
    require(model.finished() && model.error().isEmpty() && model.natural_exit() && model.output_eof() &&
            model.cleanup_verified() && model.active_processes_after() == 0, "cursor trace session lifecycle failed");
    if (content) {
        // Browse the completed session, so measuring the widget cannot resize the child.
        termforge::qt::TerminalWidget terminal(model);
        terminal.resize(1200, 750);
        terminal.show();
        terminal.refresh_session();
        terminal.grab();
        auto* bar = terminal.history_scrollbar_for_test();
        const auto final = phases.last().toObject();
        require(bar->maximum() == final.value("max").toInt(-1), "history scrollbar range differs");
        for (const auto& page : final.value("pages").toArray()) {
            const auto reference_page = page.toObject();
            bar->setValue(reference_page.value("value").toInt(-1));
            terminal.grab();
            auto rows = reference_page.value("nonblank_rows").toObject();
            const int post_row = bar->maximum() - bar->value() + 8;
            if (post_row <= 25) rows.insert(QString::number(post_row), QStringLiteral("POST"));
            const auto& snapshot = terminal.painted_page();
            require(snapshot.has_value(), "scrolling did not produce a painted page");
            for (int r = 0; r < 25; ++r) {
                auto line = terminal.painted_row_offset() + static_cast<size_t>(r);
                std::string word;
                if (line < snapshot->lines.size())
                    for (const auto& cell : snapshot->lines[line]) word += cell.text;
                word.resize((std::max)(word.size(), size_t{12}), ' ');
                require(word.substr(8,4) == rows.value(QString::number(r+1)).toString(QStringLiteral("    ")).toStdString(),
                        "scrolling the Qt widget did not paint the expected text");
            }
        }
    }
    std::cerr << "cursor trace transport_hex=" << hex(model.transport_capture())
              << " child_exit=" << model.exit_code() << '\n';
    std::ifstream replies(directory / "replies.hex", std::ios::binary);
    for (int index = 0; index < phases.size(); ++index) {
        const auto cursor = phases[index].toObject().value("cursor_reply").toArray();
        require(cursor.size() == 2, "reference cursor missing");
        const auto expected = hex("\x1b[" + std::to_string(cursor[0].toInt()) + ";" +
                                  std::to_string(cursor[1].toInt()) + "R");
        std::string actual;
        require(bool(std::getline(replies, actual)), "cursor trace child result missing a phase");
        std::cerr << "cursor trace phase=" << index << " expected=" << expected << " child=" << actual << '\n';
        if (actual != expected) ++differences;
    }
    require(replies.peek() == std::char_traits<char>::eof() && model.exit_code() == 0,
            "cursor trace child did not finish the fixed trajectory");
    std::cout << "{\"scenario\":\"" << (style_grid ? "grid-style-switch" : content ? "ris-content-return" : resized ? case_id.toStdString() :
              margin_case ? "alternate-duplicate-margin" : "alternate-ris-cursor")
              << "\",\"phases\":" << phases.size() << (content ? ",\"cursor_reply_differences\":" : ",\"differences\":")
              << differences << ",\"cleanup_verified\":true}\n";
    return differences ? 1 : 0;
}

void prepare_mouse_grid(termforge::qt::TerminalWidget& terminal) {
    const int margin = terminal.content_margin();
    const int width = terminal.cell_width(), height = terminal.cell_height();
    terminal.resize(2 * margin + 91 * width, 3 * margin + 26 * height);
    terminal.show();
    terminal.refresh_session();
    terminal.grab();
    require(terminal.painted_page() && terminal.painted_row_offset() == 0 &&
            terminal.painted_page()->mapping.columns() == 91, "Unicode drag reference grid unavailable");
}

void mouse_click(termforge::qt::TerminalWidget& terminal, QEvent::Type type, QPointF point, quint64 timestamp) {
    QMouseEvent press(type, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    press.setTimestamp(timestamp);
    release.setTimestamp(timestamp + 1);
    QApplication::sendEvent(&terminal, &press);
    QApplication::sendEvent(&terminal, &release);
}

void require_hosted_clipboard() {
    require(qgetenv("GITHUB_ACTIONS") == "true" && qgetenv("RUNNER_ENVIRONMENT") == "github-hosted" &&
            QGuiApplication::platformName() == "windows", "system clipboard requires native hosted Windows");
}

void check_native_shortcut_copy(termforge::qt::TerminalWidget& terminal, const QString& expected) {
    const DWORD before = GetClipboardSequenceNumber();
    QTest::keyClick(&terminal, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    require(terminal.last_copy().status == termforge::qt::ClipboardWrite::Status::ok,
            "live clipboard shortcut did not report a successful write");
    termforge::qt::SystemClipboardReader reader;
    const auto actual = reader.read(terminal.winId());
    require(GetClipboardSequenceNumber() != before && actual.status == termforge::qt::ClipboardRead::Status::ok &&
            actual.text == expected.toStdU16String(), "system clipboard differs from the complete selected input");
}

#include "attribute_comparison.hpp"
#include "clear_screen_comparison.hpp"
#include "retained_emoji_comparison.hpp"
#include "find_grid_comparison.hpp"
#include "font_zoom_comparison.hpp"
#include "find_navigation_comparison.hpp"
#include "isolated_mark_comparison.hpp"
#include "wide_edit_comparison.hpp"

void compare_unicode_mouse(SessionModel& model, const QJsonObject& record) {
    termforge::qt::TerminalWidget terminal(model);
    prepare_mouse_grid(terminal);
    const int margin = terminal.content_margin();
    const int width = terminal.cell_width(), height = terminal.cell_height();
    if (record.contains("emoji_cluster_cells")) {
        const auto groups = record.value("emoji_cluster_cells").toArray();
        const auto samples = record.value("samples").toArray();
        require(groups.size() == 4 && samples.size() == 12, "incomplete emoji cell expectations");
        quint64 time = 100;
        for (int group = 0; group < 4; ++group) {
            const auto cells = groups[group].toArray();
            for (int variant = 0; variant < 3; ++variant) {
                const int row = 2 + group * 3 + variant;
                const auto sample = samples.at(row - 2).toObject();
                require(sample.value("row").toInt() == row + 1 && !cells.isEmpty() &&
                        sample.value("cursor_column").toInt() == 6 + cells.size(),
                        "emoji hit map disagrees with the recorded cursor");
                for (int i = 0; i < cells.size(); ++i) {
                    const QPointF point(margin + (5 + i) * width + 1, margin + row * height + height / 2);
                    time += static_cast<quint64>(QApplication::doubleClickInterval()) + 100;
                    mouse_click(terminal, QEvent::MouseButtonPress, point, time);
                    mouse_click(terminal, QEvent::MouseButtonDblClick, point, time + 5);
                    const auto copy = terminal.copy_selection();
                    require(copy.status == termforge::SelectionCopyStatus::ok &&
                            copy.text == cells[i].toString().toUtf8().toStdString(),
                            "double click split an emoji or included its neighbour");
                }
            }
        }
        return;
    }
    const auto reference = record.value("mouse_selection").toObject();
    const auto cases = reference.value("cases").toArray();
    require(cases.size() == 38, "Unicode mouse selection reference incomplete");
    for (const auto entry : cases) {
        const auto drag = entry.toObject();
        const int row = drag.value("row").toInt() - 1;
        const int y = margin + row * height + height / 2;
        const auto point = [&](const char* column, const char* offset) {
            return QPointF(margin + drag.value(column).toInt() * width +
                drag.value(offset).toInt(reference.value("default_x_offset_px").toInt()), y);
        };
        const auto from = point("from_column", "from_offset"), to = point("to_column", "to_offset");
        QMouseEvent press(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&terminal, &press);
        QApplication::sendEvent(&terminal, &move);
        QApplication::sendEvent(&terminal, &release);

        const auto expected = drag.value("selected").toString().toUtf8().toStdString();
        const int anchor = drag.value("anchor_byte").toInt(-1), caret = drag.value("caret_byte").toInt(-1);
        require(anchor >= 0 && caret >= 0, "reference drag lacks a byte position");
        const auto copied = terminal.copy_selection();
        const auto spans = terminal.selection_spans();
        bool matches = copied.text == expected;
        if (anchor == caret) {
            matches = matches && copied.status == termforge::SelectionCopyStatus::empty && spans.empty();
        } else {
            const auto line = termforge::project_line(model.screen().visible_lines().at(row));
            matches = matches && copied.status == termforge::SelectionCopyStatus::ok && spans.size() == 1 &&
                spans.front().row == static_cast<size_t>(row);
            if (matches) {
                const auto& highlight = spans.front();
                const auto begin = static_cast<size_t>((std::min)(anchor, caret));
                const auto end = static_cast<size_t>((std::max)(anchor, caret));
                matches = std::any_of(line.spans.begin(), line.spans.end(), [&](const auto& glyph) {
                    return glyph.column_begin == highlight.column_begin && glyph.byte_begin == begin;
                }) && std::any_of(line.spans.begin(), line.spans.end(), [&](const auto& glyph) {
                    return glyph.column_end == highlight.column_end && glyph.byte_end == end;
                });
            }
        }
        if (!matches) {
            std::cerr << "Unicode drag row=" << row + 1 << " x=" << from.x() << "->" << to.x()
                      << " expected=" << hex(expected) << " copied=" << hex(copied.text) << '\n';
            throw std::runtime_error("Qt mouse selection differs from WindTerm");
        }
    }
    const auto clicks = record.value("multi_clicks").toArray();
    require(clicks.size() == 25, "Unicode multi-click reference incomplete");
    quint64 time = 100;
    const auto interval = static_cast<quint64>(QApplication::doubleClickInterval());
    for (const auto entry : clicks) {
        const auto result = entry.toObject();
        const int row = result.value("row").toInt() - 1;
        const int column = result.value("column").toInt();
        const QPointF point(margin + column * width + 1, margin + row * height + height / 2);
        mouse_click(terminal, QEvent::MouseButtonPress, point, time);
        mouse_click(terminal, QEvent::MouseButtonDblClick, point, time + 5);
        // The confirmed product choice selects the emoji under the pointer,
        // including all five source cells of the ZWJ sequence.
        const auto expected_emoji = row == 5 && column >= 5 && column < 7 ? "🙂" :
            row == 8 && column >= 5 && column < 10 ? "👩‍💻" :
            row == 11 && column == 5 ? "1️⃣" : "";
        if (*expected_emoji) {
            const auto word = terminal.copy_selection();
            require(word.status == termforge::SelectionCopyStatus::ok && word.text == expected_emoji,
                    "double click did not select exactly the emoji under the pointer");
        }
        mouse_click(terminal, QEvent::MouseButtonPress, point, time + 10);
        const auto copied = terminal.copy_selection();
        require(copied.status == termforge::SelectionCopyStatus::ok &&
                copied.text == result.value("line").toString().toUtf8().toStdString(),
                "triple click differs from the WindTerm physical row");
        time += interval + 100;
    }
    const QPointF origin(margin + width, margin + 2 * height + height / 2);
    mouse_click(terminal, QEvent::MouseButtonPress, origin, time);
    mouse_click(terminal, QEvent::MouseButtonDblClick, origin, time + 5);
    mouse_click(terminal, QEvent::MouseButtonPress, origin, time + interval + 10);
    require(!terminal.has_selection(), "late third click selected a row");
    time += 2 * interval + 100;
    mouse_click(terminal, QEvent::MouseButtonPress, origin, time);
    mouse_click(terminal, QEvent::MouseButtonDblClick, origin, time + 5);
    const int distant = QGuiApplication::styleHints()->mouseDoubleClickDistance() + 2 * width;
    mouse_click(terminal, QEvent::MouseButtonPress, origin + QPointF(distant, 0), time + 10);
    require(!terminal.has_selection(), "distant third click selected a row");
    for (int offset = 0; offset < width; ++offset) {
        mouse_click(terminal, QEvent::MouseButtonPress, origin + QPointF(offset, 0), time + interval + 20);
        require(!terminal.has_selection(), "stationary click selected part of the text");
    }
    constexpr std::array<std::string_view, 12> adjacent{
        "", "🙂", "🙂", "👩‍💻", "👩‍💻", "👩‍💻", "👩‍💻", "👩‍💻", "1️⃣", "🙂", "🙂", ""};
    require(termforge::project_line(model.screen().visible_lines().at(17)).text == adjacent_emoji_row,
            "adjacent emoji control text missing");
    const int y = margin + 17 * height + height / 2;
    for (size_t column = 0; column < adjacent.size(); ++column) {
        time += 2 * interval + 100;
        const QPointF point(margin + static_cast<int>(column) * width + 1, y);
        mouse_click(terminal, QEvent::MouseButtonPress, point, time);
        mouse_click(terminal, QEvent::MouseButtonDblClick, point, time + 5);
        const auto copied = terminal.copy_selection();
        if (adjacent[column].empty()) {
            require(copied.text.empty() || copied.text == (column == 0 ? "L" : "R"),
                    "clicking the adjacent letter captured an emoji");
        } else {
            require(copied.status == termforge::SelectionCopyStatus::ok && copied.text == adjacent[column],
                    "double click merged an adjacent emoji or letter");
        }
    }
    const termforge::TextDocument document(model.screen());
    require(document.meta(19).joins_next && !document.meta(21).joins_next,
            "real child's soft-wrap and hard-line emoji controls were not established");
    const auto double_click_text = [&](int row, int column) {
        time += 2 * interval + 100;
        const QPointF point(margin + column * width + 1, margin + row * height + height / 2);
        mouse_click(terminal, QEvent::MouseButtonPress, point, time);
        mouse_click(terminal, QEvent::MouseButtonDblClick, point, time + 5);
        return terminal.copy_selection().text;
    };
    for (int i = 0; i < 5; ++i)
        require(double_click_text(i < 2 ? 19 : 20, i < 2 ? 89 + i : i - 2) == "👩‍💻",
                "soft wrap split the selected emoji");
    require(double_click_text(21, 1) == "👩" && double_click_text(21, 2) == "👩" &&
            double_click_text(22, 0).empty() && double_click_text(22, 1) == "💻" &&
            double_click_text(22, 2) == "💻", "hard line joined independent emoji");
}

void compare_word_mouse(SessionModel& model, const QJsonObject& reference) {
    termforge::qt::TerminalWidget terminal(model);
    prepare_mouse_grid(terminal);
    quint64 time = 100;
    const auto check = [&](int row, int column, const std::string& expected) {
        const QPointF point(terminal.content_margin() + column * terminal.cell_width() + 1,
                            terminal.content_margin() + row * terminal.cell_height() + terminal.cell_height() / 2);
        time += static_cast<quint64>(QApplication::doubleClickInterval()) + 100;
        mouse_click(terminal, QEvent::MouseButtonPress, point, time);
        mouse_click(terminal, QEvent::MouseButtonDblClick, point, time + 5);
        const auto copied = terminal.copy_selection();
        if (copied.text != expected) {
            std::cerr << "word double click row=" << row + 1 << " column=" << column << " actual="
                      << hex(copied.text) << " expected=" << hex(expected) << '\n';
            throw std::runtime_error("word double click differs from WindTerm");
        }
    };
    const auto rows = reference.value("api_rows").toArray();
    int checked = 0;
    for (int row = 0; row < rows.size(); ++row) {
        const auto item = rows[row].toObject();
        const auto source = item.value("line_text").toString().toUtf8().toStdString();
        require(termforge::project_line(model.screen().visible_lines().at(row)).text == source,
                "word mouse source differs from WindTerm");
        for (const auto sample : item.value("positions").toArray()) {
            const auto values = sample.toArray();
            const int start = values[1].toInt(-1), end = values[2].toInt(-1);
            require(values.size() == 3 && start >= 0 && end >= start && static_cast<size_t>(end) <= source.size(),
                    "invalid word reference byte range");
            check(row, values[0].toInt(), source.substr(start, end - start));
            ++checked;
        }
    }
    const auto mouse = reference.value("samples").toArray();
    require(checked == 160 && mouse.size() == 36, "word mouse reference incomplete");
    for (const auto sample : mouse) {
        const auto hit = sample.toObject();
        const int row = (hit.value("row").toInt() - 3) / 3;
        check(row, hit.value("column").toInt(), hit.value("word_text").toString().toUtf8().toStdString());
    }
    const termforge::TextDocument document(model.screen());
    require(document.meta(14).joins_next && !document.meta(17).joins_next, "word wrap controls missing");
    check(14, 89, "continue"); check(15, 1, "continue");
    check(17, 1, "con"); check(18, 1, "tinue");
}

QJsonArray long_mark_samples(const QJsonObject& reference) {
    const auto cases = reference.value("long_mark_reference").toObject().value("cases").toArray();
    constexpr int counts[] = {64, 128, 256, 512, 1024, 4096};
    require(cases.size() == 6, "long combining-mark reference incomplete");
    QJsonArray samples;
    for (int i = 0; i < cases.size(); ++i) {
        const auto item = cases[i].toObject();
        const int row = i + 3;
        require(item.value("row").toInt() == row && item.value("mark_count").toInt() == counts[i],
                "invalid long combining-mark sample");
        const QByteArray text = "TF0" + QByteArray::number(row) + "|e" +
                                QByteArray("\xcc\x81").repeated(counts[i]) + "|Z";
        require(text.size() == item.value("line_utf8_bytes").toInt() &&
                QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex() ==
                    item.value("line_utf8_sha256").toString().toLatin1(),
                "reconstructed UTF-8 differs from WindTerm lineText");
        const QByteArray request = "\x1b[" + QByteArray::number(row) + ";1H" + text + "\x1b[6n";
        samples.append(QJsonObject{{"row", row}, {"line_text", QString::fromUtf8(text)},
                                   {"cursor_column", 7}, // Selection ends just before |Z.
                                   {"writes_hex", QJsonArray{QString::fromLatin1(request.toHex())}},
                                   {"replies_hex", QJsonArray{item.value("reply_hex")}}});
    }
    // Independent TermForge policy sample. The first extra mark after a full
    // source cell differs from its predecessors, so copy must preserve ordering.
    const QByteArray spilled = "TF09|e" + QByteArray("\xcc\x81").repeated(4096) + "\xcc\xa7|Z";
    const QByteArray request = "\x1b[9;1H" + spilled + "\x1b[6n";
    samples.append(QJsonObject{{"row", 9}, {"line_text", QString::fromUtf8(spilled)}, {"cursor_column", 8},
                               {"writes_hex", QJsonArray{QString::fromLatin1(request.toHex())}},
                               {"replies_hex", QJsonArray{"1b5b393b313052"}}}); // CSI 9;10 R
    return samples;
}

QString sample_text(const QJsonObject& sample) {
    // Supplementary selectors lose their high bits in WindTerm's lineText.
    // The fixture checks the lossless product string against the input bytes.
    return sample.value("product_text").toString(sample.value("line_text").toString());
}

void check_sample_copy(SessionModel& model, const QJsonArray& samples, bool system_clipboard) {
    termforge::qt::TerminalWidget terminal(model);
    prepare_mouse_grid(terminal);
    if (system_clipboard) {
        terminal.activateWindow();
        terminal.setFocus();
        require(QTest::qWaitFor([&] { return terminal.hasFocus(); }, child_reply_timeout_ms) && model.running(),
                "clipboard shortcut requires a focused, running session");
    }
    for (const auto entry : samples) {
        const auto sample = entry.toObject();
        const int row = sample.value("row").toInt() - 1;
        const int width = terminal.cell_width(), height = terminal.cell_height(), margin = terminal.content_margin();
        const QPoint from(margin + 5 * width + 1, margin + row * height + height / 2);
        const QPoint to(margin + (sample.value("cursor_column").toInt() - 1) * width + 1, from.y());
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(from), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(to), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&terminal, &press);
        QApplication::sendEvent(&terminal, &move);
        QApplication::sendEvent(&terminal, &release);
        const auto line = sample_text(sample);
        const auto expected = line.mid(5, line.size() - 7);
        const auto copy = terminal.copy_selection();
        require(copy.status == termforge::SelectionCopyStatus::ok && copy.text == expected.toUtf8().toStdString(),
                "drag-copy lost or changed the text between cursor boundaries");
        if (system_clipboard) check_native_shortcut_copy(terminal, expected);
    }
}

int compare_device_queries(const std::filesystem::path& exe, const std::filesystem::path& directory,
                           const std::filesystem::path& reference, std::string_view scenario, const char* frame = nullptr) {
    const auto root = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto record = frame ? root.value(frame).toObject() : root;
    const auto queries = record.value("queries").toObject();
    std::string sources, expected_lines, expected_input;
    std::vector<std::string> requests;
    const auto add = [&](const char* key, std::string source, std::string reply) {
        const auto phase = queries.value(key).toObject();
        requests.push_back(source + "\x1b[6n");
        require(phase.value("sent_hex").toString().toStdString() == hex(requests.back()) &&
                phase.value("received_hex").toString().toStdString() == hex(reply),
                "device query or expected response differs from the reference peer");
        sources += hex(source) + "\n";
        expected_lines += hex(reply) + "\n";
        expected_input += reply;
    };
    const bool unicode = scenario == "unicode-cells", words = scenario == "word-clicks";
    const bool native_glyphs = scenario == "native-glyphs";
    const bool system_copy = scenario == "hosted-long-mark-copy" || scenario == "hosted-unicode-text";
    const bool long_marks = scenario == "long-marks" || scenario == "hosted-long-mark-copy";
    const bool modifiers = scenario == "modifier-scalars";
    const bool text_samples = modifiers || scenario == "unicode-text" || scenario == "hosted-unicode-text";
    if (system_copy) require_hosted_clipboard();
    QJsonArray samples;
    if (modifiers) samples = modifier_scalar_samples(record);
    else if (long_marks) samples = long_mark_samples(record);
    else if (!words) samples = record.value("samples").toArray();
    if (words) {
        const auto rows = record.value("api_rows").toArray();
        require(rows.size() == 12, "word reference lines missing");
        for (int row = 0; row < rows.size(); ++row) {
            const auto text = rows[row].toObject().value("line_text").toString().toUtf8().toStdString();
            sources += hex("\x1b[" + std::to_string(row + 1) + ";1H" + text) + "\n";
        }
        sources += hex("\x1b[15;1H" + std::string(88, ' ') + "continue") + "\n";
        sources += hex("\x1b[18;1Hcon\r\ntinue") + "\n";
        sources += hex("\x1b[25;1H\x1b[6n") + "\n";
        expected_input = "\x1b[25;1R";
        expected_lines = hex(expected_input) + "\n";
    } else if (unicode || text_samples || native_glyphs || long_marks) {
        const int count = long_marks ? 7 : text_samples && record.contains("selection_source") ? 21 : 12;
        require(samples.size() == count, "incomplete Unicode reference");
        for (const auto entry : samples) {
            const auto row = entry.toObject();
            std::string request;
            for (const auto item : row.value("writes_hex").toArray()) {
                const auto literal = item.toString().toLatin1();
                const auto bytes = QByteArray::fromHex(literal);
                require(!bytes.isEmpty() && bytes.toHex() == literal, "invalid reference write");
                sources += literal.toStdString() + "\n";
                request += bytes.toStdString();
            }
            requests.push_back(request);
            for (const auto item : row.value("replies_hex").toArray()) {
                const auto literal = item.toString().toLatin1();
                const auto bytes = QByteArray::fromHex(literal);
                require(bytes.startsWith("\x1b[") && bytes.endsWith('R') && bytes.toHex() == literal,
                        "invalid reference cursor reply");
                expected_lines += literal.toStdString() + "\n";
                expected_input += bytes.toStdString();
            }
        }
        if (unicode) {
            const auto adjacent = std::string("\x1b[18;1H") + std::string(adjacent_emoji_row);
            sources += hex(adjacent) + "\n";
            requests.emplace_back(adjacent_emoji_row);
            const auto soft = std::string("\x1b[20;1H") + std::string(89, 'a') + "👩‍💻S";
            const std::string hard = "\x1b[22;1HH👩\r\n‍💻Q";
            sources += hex(soft) + "\n" + hex(hard) + "\n";
        }
    } else if (scenario == "default-colors") {
        const std::string fg = "\x1b]10;rgb:f8/f8/f2\x1b\\";
        const std::string bg = "\x1b]11;rgb:1c/1c/1c\x1b\\";
        add("foreground-ST", "\x1b[3;7H\x1b]10;?\x1b\\", fg + "\x1b[3;7R");
        add("background-ST", "\x1b[4;8H\x1b]11;?\x1b\\", bg + "\x1b[4;8R");
        add("foreground-BEL", "\x1b[5;9H\x1b]10;?\a", fg + "\x1b[5;9R");
        add("background-BEL", "\x1b[6;10H\x1b]11;?\a", bg + "\x1b[6;10R");
        add("styled", "\x1b[7;11H\x1b[31;44;7m\x1b]10;?\x1b\\\x1b]11;?\x1b\\", fg + bg + "\x1b[7;11R");
    } else if (scenario == "secondary-device-attributes") {
        add("DA2", "\x1b[3;7H\x1b[>c", "\x1b[>65;330;0c\x1b[3;7R");
        add("DA2-zero", "\x1b[4;8H\x1b[>0c", "\x1b[>65;330;0c\x1b[4;8R");
    } else {
        add("DSR5", "\x1b[5;9H\x1b[5n", "\x1b[0n\x1b[5;9R");
    }
    write_binary(directory / "sources.hex", sources);
    SessionModel model;
    model.enable_transport_capture();
    const bool native_positions = !system_copy && (unicode || text_samples || long_marks);
    const auto child = system_copy ? L"--live-copy-child" : native_positions ? L"--native-text-child" :
                       (words || native_glyphs) ? L"--query-writes-child" : L"--cursor-child";
    require(model.resize(91,25) && model.start(exe.wstring(), child, directory.wstring(), termforge::qt::tui_test::observe_input),
            "device-query child did not start");
    QElapsedTimer timer;
    timer.start();
    if (system_copy) {
        const auto ready = directory / "copy-ready";
        const auto last = samples.last().toObject();
        const int last_row = last.value("row").toInt() - 1;
        require(last_row >= 0 && last_row < 25, "sample copy row outside the screen");
        require(QTest::qWaitFor([&] {
            return model.finished() || (std::filesystem::exists(ready) &&
                termforge::project_line(model.screen().visible_lines().at(last_row)).text ==
                    sample_text(last).toUtf8().toStdString());
        }, product_finish_timeout_ms) && model.running(),
                "child did not reach the live clipboard check");
        check_sample_copy(model, samples, true);
        write_binary(directory / "copy-done", "");
    }
    while (!model.finished() && timer.elapsed() < static_cast<qint64>(product_finish_timeout_ms)) QTest::qWait(5);
    require(model.finished() && model.error().isEmpty() && model.natural_exit() && model.exit_code() == 0 &&
            model.output_eof() && model.cleanup_verified() && model.active_processes_after() == 0,
            "device-query child lifecycle failed");
    const auto output = model.transport_capture();
    size_t offset = 0;
    for (const auto& request : requests) {
        const auto position = output.find(request, offset);
        require(position != std::string::npos, "device query missing from transport");
        offset = position + request.size();
    }
    for (const auto entry : samples) {
        const auto sample = entry.toObject();
        const int row = sample.value("row").toInt() - 1;
        const auto expected = sample_text(sample).toUtf8().toStdString();
        const int end = sample.value("cursor_column").toInt() - 1;
        const termforge::TextDocument document(model.screen());
        require(row >= 0 && row < 25 && expected.size() >= 7 && end >= 5 && end < 91,
                "bad reference selection bounds");
        require(termforge::project_line(model.screen().visible_lines().at(row)).text == expected,
                "row text differs from the Unicode fixture");
        if (native_glyphs) continue;
        const auto begin = document.position(row, 5), limit = document.position(row, end);
        termforge::TextSelection selection;
        require(begin && limit && selection.set(document, {*begin, *limit}), "sample selection failed");
        const auto copy = selection.copy(document, expected.size());
        // Each line contains a five-byte ASCII label, the sample, then "|Z".
        require(copy.status == termforge::SelectionCopyStatus::ok && copy.text == expected.substr(5, expected.size() - 7),
                "selection at the reference cursor boundaries changed the sample text");
    }
    if (long_marks)
        require(model.screen().grapheme_overflows() == 1, "expected only the final row to spill");
    if ((long_marks || text_samples) && !system_copy) check_sample_copy(model, samples, false);
    if (unicode || (text_samples && !modifiers && record.contains("emoji_cluster_cells"))) compare_unicode_mouse(model, record);
    if (words) compare_word_mouse(model, record);
    QByteArray raster;
    if (native_glyphs) raster = QJsonDocument(compare_native_glyphs(model, samples, record.value("distinct_rgb_rows").toArray()))
                                    .toJson(QJsonDocument::Compact);
    const auto received = read_binary(directory / "replies.hex");
    require(received == expected_lines, "child received unexpected device replies");
    if (native_positions) {
        std::string suffixes;
        for (const auto entry : samples) {
            const auto row = entry.toObject();
            suffixes += std::to_string(row.value("row").toInt()) + ";" +
                        std::to_string(row.value("cursor_column").toInt()) + "\n";
        }
        const auto cursors = read_binary(directory / "native-cursor.hex");
        const auto observed = read_binary(directory / "native-suffixes");
        if (cursors != expected_lines || observed != suffixes) {
            std::cerr << "Expected suffixes:\n" << suffixes << "Win32 suffixes:\n" << observed
                      << "Expected cursor hex:\n" << expected_lines << "Win32 cursor hex:\n" << cursors;
            throw std::runtime_error("native Unicode cursor or suffix differs from the peer");
        }
    }
    const auto device_input = termforge::qt::tui_test::input_bytes();
    require(device_input == expected_input, "transport wrote unexpected device replies");
    std::cout << "{\"scenario\":\"" << scenario
              << "\",\"written_hex\":\"" << hex(device_input) << "\",\"received_hex\":\""
              << QString::fromStdString(received).remove('\n').toStdString() << "\"";
    if (long_marks) std::cout << ",\"retained_reference_rows\":6,\"grapheme_overflows\":" << model.screen().grapheme_overflows()
                             << ",\"system_clipboard\":" << (system_copy ? "true" : "false");
    if (native_positions) std::cout << ",\"native_suffixes\":" << samples.size()
                                    << ",\"native_cursors\":" << std::count(expected_lines.begin(), expected_lines.end(), '\n');
    if (text_samples) std::cout << ",\"text_samples\":" << samples.size()
                        << ",\"system_clipboard\":" << (system_copy ? "true" : "false");
    if (native_glyphs) std::cout << ",\"raster\":" << raster.toStdString();
    // A native raster record can span several CRT buffers. Report a write
    // failure here, while the supervisor's pipe is still the active stream.
    std::cout << ",\"cleanup_verified\":true}\n" << std::flush;
    require(std::cout.good(), "incomplete device-query observation");
    return 0;
}

void emit_raw(const char* name, const RawStage& stage) {
    std::cerr << "{\"schema\":\"termforge-qt-query-reply-raw-v1\",\"stage\":\"" << name
              << "\",\"backend\":\"" << stage.backend << "\",\"creation_flags\":" << stage.creation_flags
              << ",\"child_pid\":" << stage.child_pid << ",\"query_seen\":"
              << (stage.query_seen ? "true" : "false") << ",\"timed_out\":"
              << (stage.timed_out ? "true" : "false") << ",\"complete\":"
              << (stage.complete ? "true" : "false") << ",\"exit_code\":" << stage.exit_code
              << ",\"received_hex\":\"" << stage.received_hex << "\",\"transport_hex\":\""
              << stage.transport_hex << "\",\"cleanup_verified\":"
              << (stage.cleanup_verified ? "true" : "false") << ",\"presented_done\":null}\n";
}
}  // namespace

static int compare_native_mark_readback(const std::filesystem::path& exe, const std::filesystem::path& directory) {
    SessionModel model;
    require(model.resize(91, 60) && model.start(exe.wstring(), L"--native-mark-child", directory.wstring(),
                                                termforge::qt::tui_test::observe_input),
            "native mark readback child did not start");
    require(QTest::qWaitFor([&] { return model.finished(); }, product_finish_timeout_ms) &&
            model.natural_exit() && model.exit_code() == 0 && model.error().isEmpty() &&
            model.output_eof() && model.cleanup_verified() && model.active_processes_after() == 0,
            "native mark readback child lifecycle differs");
    std::string marking = "\xe7\x95\x8c";
    for (int i = 0; i < 4096; ++i) marking += "\xcc\x81";
    marking += "\xcc\xa7X";
    const auto& row = model.screen().visible_lines().front();
    require(termforge::project_line(row).text == marking && row[0].width == 2 && row[1].width == 0 &&
            row[2].grapheme_fragment && row[3].text == "X", "Qt changed the last wide marked row");

    const auto records = QByteArray::fromStdString(read_binary(directory / "mark-readback.tsv")).trimmed().split('\n');
    require(records.size() == 33, "native mark readback records incomplete");
    int index = 0, mismatches = 0;
    const auto delivered = QByteArray::fromStdString(termforge::qt::tui_test::input_bytes());
    qsizetype input_offset = 0;
    for (const auto marks : {1, 17, 4096, 4097}) {
        for (const bool wide : {false, true}) {
            for (const bool console_w : {false, true}) {
                for (const bool split : {false, true}) {
                    const auto fields = records.at(++index).trimmed().split('\t');
                    require(fields.size() == 11 && fields[0] == (console_w ? "WriteConsoleW" : "WriteFile") &&
                            fields[1] == (split ? "1" : "0") && fields[2] == (wide ? "U+754C" : "e") &&
                            fields[3] == QByteArray::number(marks), "native mark case identity differs");
                    const int suffix = (wide ? 2 : 1) + (marks == 4097 ? 1 : 0);
                    const auto position = "1;" + QByteArray::number(suffix + 2);
                    const auto reply = "\x1b[" + fields[4] + 'R';
                    const auto delivered_offset = delivered.indexOf(reply, input_offset);
                    require(delivered_offset >= 0, "child CPR absent from Qt's ordered input writes");
                    input_offset = delivered_offset + reply.size();
                    const auto cells = fields[8].split('|');
                    const auto chars = fields[9].split('|');
                    require(cells.size() == 5 && chars.size() == 5, "native mark single-cell records incomplete");
                    const auto glyph = wide ? QByteArray("754c") : QByteArray("65");
                    const auto bulk_cells = fields[6].split(',');
                    const auto bulk_chars = fields[7].split(',');
                    const bool base_matches = cells[0].startsWith(glyph + '/') &&
                        bulk_cells.first().startsWith(glyph + '/') && bulk_chars.first() == glyph;
                    const auto flags = [](QByteArray cell) { return cell.mid(cell.indexOf('/') + 1).toUInt(nullptr, 16); };
                    const bool width_matches = (flags(cells[0]) & 0x300) == (wide ? 0x100u : 0u) &&
                        (!wide || (cells[1].startsWith("754c/") && (flags(cells[1]) & 0x300) == 0x200u));
                    const bool matches = fields[4] == position && fields[5] == position &&
                        base_matches && width_matches && cells[suffix].startsWith("58/") && chars[suffix] == "58";
                    if (!matches) {
                        ++mismatches;
                        std::cerr << "native mark " << fields.mid(0, 10).join('\t').constData()
                                  << " expected-cursor=" << position.constData() << '\n';
                    }
                }
            }
        }
    }
    require(!mismatches, "native coordinates, base character or suffix differ from the Qt row");
    std::cout << "{\"schema\":\"termforge-native-mark-readback-v1\",\"cases\":32}\n";
    return 0;
}

#include "cell_edit_readback.hpp"

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const bool wide_child = argc == 3 && std::string_view(argv[1]) == "--wide-half-child";
    const bool vertical_child = argc == 3 && std::string_view(argv[1]) == "--vertical-mark-child";
    if (wide_child || vertical_child || (argc == 3 && std::string_view(argv[1]) == "--isolated-mark-child")) {
        try { return cell_readback_child(std::string_view(argv[2]) == "W", wide_child ? ReadbackGroup::wide :
                   vertical_child ? ReadbackGroup::vertical : ReadbackGroup::marks); }
        catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 2; }
    }
    if (argc == 2 && std::string_view(argv[1]) == "--dense-mark-child")
        return query_child("replies.hex", CursorTrace::gated_grid, false, true);
    if (argc == 2 && std::string_view(argv[1]) == "--native-mark-child") {
        try { return tf_mark_readback::child(); }
        catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 2; }
    }
    const bool wide_half = argc == 2 && std::string_view(argv[1]) == "--wide-half-readback";
    const bool isolated_readback = argc == 2 && std::string_view(argv[1]) == "--isolated-mark-readback";
    const bool native_marks = argc == 2 && std::string_view(argv[1]) == "--native-mark-readback";
    const bool dense_marks = argc == 2 && std::string_view(argv[1]) == "--dense-mark-reflow";
    const bool hosted_isolated = argc == 2 && std::string_view(argv[1]) == "--hosted-isolated-mark-copy";
    const bool isolated_marks = hosted_isolated || (argc == 2 && std::string_view(argv[1]) == "--isolated-mark-display");
    if (argc == 2 && std::string_view(argv[1]) == "--focus-child") return focus_receiver();
    if (argc == 3 && std::string_view(argv[1]) == "--focus-peer") return focus_peer(std::strtoul(argv[2], nullptr, 10));
    const bool focus = argc == 3 && std::string_view(argv[1]) == "--hosted-focus";
    if (argc == 2 && std::string_view(argv[1]) == "--cell-grid-child")
        return query_child("replies.hex", CursorTrace::cell_grid);
    const bool erase = argc == 3 && std::string_view(argv[1]) == "--erase-display-reference";
    const bool selective = argc == 3 && std::string_view(argv[1]) == "--selective-erase-reference";
    const bool local_clear = argc == 3 && std::string_view(argv[1]) == "--clear-reference";
    if (argc == 2 && std::string_view(argv[1]) == "--clear-child")
        return query_child("replies", CursorTrace::local_clear);
    const bool attributes = argc == 3 && std::string_view(argv[1]) == "--attribute-forms";
    const bool primary = argc == 3 && std::string_view(argv[1]) == "--primary-device-reference";
    const bool focus_query = argc == 3 && std::string_view(argv[1]) == "--focus-query-reference";
    if (argc == 3 && std::string_view(argv[1]) == "--query-child") {
        return query_child(std::filesystem::path(argv[2]));
    }
    if (argc == 2 && (std::string_view(argv[1]) == "--cursor-child" || std::string_view(argv[1]) == "--ris-child")) return query_child("replies.hex", CursorTrace::fixed_grid);
    if (argc == 2 && std::string_view(argv[1]) == "--attribute-child") return query_child("replies.hex", CursorTrace::attributes);
    if (argc == 2 && std::string_view(argv[1]) == "--native-text-child") return query_child("replies.hex", CursorTrace::native_text);
    if (argc == 2 && std::string_view(argv[1]) == "--query-writes-child") return query_child("replies.hex", CursorTrace::streamed_writes);
    if (argc == 2 && std::string_view(argv[1]) == "--live-copy-child") return query_child("replies.hex", CursorTrace::streamed_writes, true);
    if (argc == 2 && (std::string_view(argv[1]) == "--gated-grid-child" || std::string_view(argv[1]) == "--retained-emoji-child"))
        return query_child("replies.hex", CursorTrace::gated_grid);
    if (argc == 2 && std::string_view(argv[1]) == "--retained-history-child")
        return query_child("replies.hex", CursorTrace::gated_grid, true);
    if (argc == 2 && std::string_view(argv[1]) == "--saved-cursor-child") return query_child("replies.hex", CursorTrace::saved_resize);
    if (argc == 2 && std::string_view(argv[1]) == "--content-child") return query_child("replies.hex", CursorTrace::content);
    if (argc == 2 && std::string_view(argv[1]) == "--style-grid-child") return query_child("replies.hex", CursorTrace::style_grid);
    const bool style_grid = argc == 3 && std::string_view(argv[1]) == "--grid-style-reference";
    const bool ris = argc == 3 && std::string_view(argv[1]) == "--ris-reference";
    const bool margin = argc == 3 && std::string_view(argv[1]) == "--duplicate-margin-reference";
    const bool saved = argc == 3 && std::string_view(argv[1]) == "--saved-cursor-reference";
    const bool content = argc == 3 && std::string_view(argv[1]) == "--ris-content-reference";
    const bool status = argc == 3 && std::string_view(argv[1]) == "--device-status-reference";
    const bool secondary = argc == 3 && std::string_view(argv[1]) == "--secondary-device-reference";
    const bool unicode = argc == 3 && std::string_view(argv[1]) == "--unicode-cell-reference";
    const bool modifier_scalars = argc == 3 && std::string_view(argv[1]) == "--modifier-scalar-reference";
    const bool unicode_text = argc == 3 && std::string_view(argv[1]) == "--unicode-text-reference";
    const bool hosted_text = argc == 3 && std::string_view(argv[1]) == "--hosted-unicode-text";
    const bool native_glyphs = (argc == 3 || argc == 4) && std::string_view(argv[1]) == "--native-glyph-reference";
    const bool wide_edits = argc == 3 && std::string_view(argv[1]) == "--wide-edit-reference";
    const bool find_navigation = argc == 3 && std::string_view(argv[1]) == "--find-navigation-reference";
    const bool font_zoom = argc == 3 && std::string_view(argv[1]) == "--font-zoom-reference";
    const bool find_grid = argc == 3 && std::string_view(argv[1]) == "--find-grid-reference";
    const bool hosted_retained_find = argc == 3 && std::string_view(argv[1]) == "--hosted-retained-find";
    const bool retained_find = hosted_retained_find || (argc == 3 && std::string_view(argv[1]) == "--retained-find-reference");
    const bool hosted_retained_marks = argc == 3 && std::string_view(argv[1]) == "--hosted-retained-marks";
    const bool retained_marks = hosted_retained_marks || (argc == 3 && std::string_view(argv[1]) == "--retained-marks-reference");
    const bool hosted_retained_emoji = argc == 3 && std::string_view(argv[1]) == "--hosted-retained-emoji";
    const bool retained_emoji = hosted_retained_emoji || (argc == 3 && std::string_view(argv[1]) == "--retained-emoji-reference");
    const bool long_marks = argc == 3 && std::string_view(argv[1]) == "--long-mark-reference";
    const bool hosted_marks = argc == 3 && std::string_view(argv[1]) == "--hosted-long-mark-copy";
    const bool words = argc == 3 && std::string_view(argv[1]) == "--word-click-reference";
    const bool colors = argc == 3 && std::string_view(argv[1]) == "--default-colors-reference";
    if (argc != 1 && !wide_half && !isolated_readback && !isolated_marks && !dense_marks && !native_marks && !primary && !erase && !selective && !local_clear && !attributes && !focus_query && !focus && !words && !unicode && !modifier_scalars && !unicode_text && !hosted_text && !long_marks && !hosted_marks && !native_glyphs && !wide_edits && !font_zoom && !find_grid && !find_navigation && !retained_emoji && !retained_find && !retained_marks && !colors && !secondary && !status && !ris && !margin && !saved && !content && !style_grid) {
        std::cerr << "usage: qt_query_reply_test [--wide-half-readback|--isolated-mark-display|--hosted-isolated-mark-copy|--isolated-mark-readback|--native-mark-readback|--dense-mark-reflow|--long-mark-reference FILE|--hosted-long-mark-copy FILE|--word-click-reference FILE|--primary-device-reference FILE|--attribute-forms FILE|--erase-display-reference FILE|--selective-erase-reference FILE|--clear-reference FILE|--focus-query-reference FILE|--hosted-focus FILE|--unicode-cell-reference FILE|--modifier-scalar-reference FILE|--unicode-text-reference FILE|--hosted-unicode-text FILE|--native-glyph-reference FILE|--wide-edit-reference FILE|--font-zoom-reference FILE|--find-grid-reference FILE|--find-navigation-reference FILE|--retained-emoji-reference FILE|--hosted-retained-emoji FILE|--retained-marks-reference FILE|--hosted-retained-marks FILE|--retained-find-reference FILE|--hosted-retained-find FILE|--default-colors-reference FILE|--secondary-device-reference FILE|--device-status-reference FILE|--ris-reference FILE|--duplicate-margin-reference FILE|--saved-cursor-reference FILE|--ris-content-reference FILE|--grid-style-reference FILE]\n";
        return 2;
    }
    char gate[3]{};
    DWORD count = 0;
    BOOL owned = FALSE;
    if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), gate, sizeof(gate), &count, nullptr) || count != 3 ||
        std::string_view(gate, count) != "GO\n" || !IsProcessInJob(GetCurrentProcess(), nullptr, &owned) ||
        !owned)
        return 2;
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    try {
        QTemporaryDir workspace;
        require(workspace.isValid(), "query reply workspace unavailable");
        wchar_t executable[32768]{};
        const DWORD length = GetModuleFileNameW(nullptr, executable, 32768);
        require(length && length < 32768, "query reply test executable path unavailable");
        const std::filesystem::path exe(executable);
        const std::filesystem::path directory(workspace.path().toStdWString());
        if (wide_half) {
            const auto count = compare_cell_readback(exe, directory, ReadbackGroup::wide);
            std::cout << "{\"schema\":\"termforge-wide-half-v1\",\"cases\":" << count << "}\n";
            return 0;
        }
        if (isolated_readback) {
            const auto count = compare_cell_readback(exe, directory / "isolated", ReadbackGroup::marks);
            const auto vertical = compare_cell_readback(exe, directory / "vertical", ReadbackGroup::vertical);
            std::cout << "{\"schema\":\"termforge-isolated-mark-readback-v1\",\"cases\":" << count
                      << ",\"vertical_cases\":" << vertical << "}\n";
            return 0;
        }
        if (native_marks) return compare_native_mark_readback(exe, directory);
        if (dense_marks) return compare_dense_mark_reflow(exe, directory);
        if (isolated_marks) return compare_isolated_mark_display(exe, directory, hosted_isolated);

        if (erase || selective) return compare_erase(exe, directory, argv[2], selective);
        if (local_clear) return compare_clear_screen(exe, directory, argv[2]);
        if (attributes) return compare_attribute_forms(exe, directory, argv[2]);
        if (primary) return compare_primary_queries(exe, directory, argv[2]);
        if (focus_query) return compare_focus_queries(exe, directory, argv[2]);
        if (focus) return compare_focus(exe, directory, argv[2]);
        if (long_marks || hosted_marks) return compare_device_queries(exe, directory, argv[2],
                                                                  hosted_marks ? "hosted-long-mark-copy" : "long-marks");
        if (modifier_scalars) return compare_device_queries(exe, directory, argv[2], "modifier-scalars");
        if (unicode) return compare_device_queries(exe, directory, argv[2], "unicode-cells");
        if (unicode_text || hosted_text)
            return compare_device_queries(exe, directory, argv[2], hosted_text ? "hosted-unicode-text" : "unicode-text");
        if (native_glyphs) return compare_device_queries(exe, directory, argv[2], "native-glyphs",
                                                         argc == 4 ? argv[3] : nullptr);
        if (wide_edits) return compare_wide_edits(exe, directory, argv[2]);
        if (font_zoom) return compare_font_zoom(exe, directory, argv[2]);
        if (find_grid) return compare_find_grid(exe, directory, argv[2]);
        if (find_navigation) return compare_find_navigation(exe, directory, argv[2]);
        if (retained_emoji || retained_marks || retained_find) {
            const auto scenario = retained_find ? RetainedCase::literal :
                                  retained_marks ? RetainedCase::marks : RetainedCase::emoji;
            return compare_retained_rows(exe, directory, argv[2], scenario,
                                         hosted_retained_marks || hosted_retained_emoji || hosted_retained_find);
        }
        if (words) return compare_device_queries(exe, directory, argv[2], "word-clicks");
        if (colors) return compare_device_queries(exe, directory, argv[2], "default-colors");
        if (secondary) return compare_device_queries(exe, directory, argv[2], "secondary-device-attributes");
        if (status) return compare_device_queries(exe, directory, argv[2], "device-status");
        if (ris || margin || saved || content || style_grid) return compare_cursor_trace(exe, directory, argv[2], argv[1]);

        const auto silent = run_raw(exe, directory, directory / "raw-silent.bin", std::nullopt);
        emit_raw("raw-silent", silent);
        require(!silent.complete && silent.received_hex.empty(),
                "fixed ConPTY answered the child's DSR itself instead of leaving it to the host");
        require(silent.exit_code == 42 && silent.timed_out,
                "silent-host control child did not observe its bounded timeout");
        require(silent.cleanup_verified, "silent-host control did not verify cleanup");

        const auto distinct = run_raw(exe, directory, directory / "raw-distinct.bin",
                                      std::string(distinct_reply));
        emit_raw("raw-distinct", distinct);
        require(distinct.complete && distinct.received_hex == hex(distinct_reply),
                "host-written diagnostic bytes did not reach the real child unchanged");
        require(distinct.exit_code == 0, "distinct-reply control child did not complete");

        const auto product = run_product(exe, directory, directory / "product.bin");
        require(product.complete, "product child did not complete its bounded reply wait");
        require(product.exit_code == 0, "product child exited before receiving its reply");
        require(product.received_hex == product.expected_hex,
                "product path did not deliver the literal ESC[1;3R contract reply to the real child");
        std::cout << "{\"schema\":\"termforge-qt-query-reply-v1\",\"scenario\":"
                     "\"dsr-6n-fixed-primary\",\"source_hex\":\""
                  << hex(query_source) << "\",\"contract_reply_hex\":\"" << hex(contract_reply)
                  << "\",\"raw_silent\":{\"received_hex\":\"" << silent.received_hex
                  << "\",\"timed_out\":true,\"exit_code\":" << silent.exit_code
                  << "},\"raw_distinct\":{\"received_hex\":\"" << distinct.received_hex
                  << "\",\"exit_code\":" << distinct.exit_code << "},\"product\":{\"received_hex\":\""
                  << product.received_hex << "\",\"core_cursor\":[" << product.core_row << ','
                  << product.core_column << "],\"query_offset\":" << product.query_offset
                  << ",\"child_pid\":" << product.child_pid << ",\"exit_code\":" << product.exit_code
                  << ",\"cleanup_verified\":true},\"child_count\":3,\"presented_done\":null}\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
