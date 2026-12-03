#include "vim_paste_trace.hpp"
#include "tui_test_support.hpp"
#include "vim_capability_probe.hpp"
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTextLayout>
#include <QElapsedTimer>
#include <QGlyphRun>
#include <QRawFont>

namespace {
using namespace termforge::qt;
using namespace termforge::qt::tui_test;

class PasteApplication final : public QApplication {
public:
    using QApplication::QApplication;
    bool notify(QObject* target, QEvent* event) override {
        if (!vim_paste_trace::armed.load() || GetCurrentThreadId() != vim_paste_trace::gui_thread.load())
            return QApplication::notify(target, event);
        const auto start = GetTickCount64();
        const int event_type = event->type();
        const auto previous_event = vim_paste_trace::current_event.exchange(event_type);
        const auto* receiver = target->metaObject()->className();
        const auto* previous_receiver = vim_paste_trace::current_receiver.exchange(receiver);
        const bool key_event = (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease ||
             event->type() == QEvent::ShortcutOverride);
        if (key_event) std::fprintf(stderr, "paste-key enter type=%d key=%d\n", event->type(),
                                    static_cast<QKeyEvent*>(event)->key());
        const bool result = QApplication::notify(target, event);
        vim_paste_trace::current_event.store(previous_event);
        vim_paste_trace::current_receiver.store(previous_receiver);
        const auto elapsed = GetTickCount64() - start;
        if (elapsed > 150) std::fprintf(stderr, "paste-slow-notify elapsed=%llu event=%d target=%s\n",
                                        elapsed, event_type, receiver);
        if (key_event) std::fprintf(stderr, "paste-key leave type=%d\n", event->type());
        return result;
    }
};
void input_trace(const void* sender, bool delivered, std::string_view bytes, bool accepted) {
    observe_input(sender, delivered, bytes, accepted);
    if (vim_paste_trace::armed.load() && delivered) {
        std::fprintf(stderr, "paste-pipe tick=%llu accepted=%d data=%s\n", GetTickCount64(), accepted,
                     QByteArray(bytes.data(), bytes.size()).toHex().constData());
    }
}

void stage_vim(const QString& source, const QDir& workspace) {
    const struct { const char* name; const char* sha256; } files[] = {
        {"usr/bin/vim.exe", "2e0fda63a89171adfc46c9417d5105cc39ed778cc69a890b83a4eabc34e7646a"},
        {"usr/bin/msys-2.0.dll", "3096d2ba9be20e90be1399edd391bac65d84bc387f5a419b502c9b326081930f"},
        {"usr/bin/msys-ncursesw6.dll", "73ff8bc8b1f515e57b185e57d25d9ad29067057ff0819a8e588677c65ca61629"},
        {"usr/bin/msys-intl-8.dll", "23d30f4bcbc0a258cf5ecfe29e707f9b05d51c32d5b16a910f1012b889136c12"},
        {"usr/bin/msys-iconv-2.dll", "9cbf5613b946be7bad403ac0d7277efbd514a35faa644c6a0d6e7f6cc0b40780"},
        {"usr/share/terminfo/78/xterm-256color", "7f27e57e318f32605466c781de06fba0ff27f212667140cde50ff65498123f84"}
    };
    require(workspace.mkpath("usr/bin") && workspace.mkpath("usr/share/terminfo/78"), "could not create Vim fixture directories");
    for (const auto& entry : files) {
        const auto target = workspace.filePath(entry.name);
        require(QFile::copy(QDir(source).filePath(entry.name), target), "frozen Vim fixture unavailable");
        QFile file(target);
        QCryptographicHash sha(QCryptographicHash::Sha256);
        require(file.open(QIODevice::ReadOnly) && sha.addData(&file) && sha.result().toHex() == entry.sha256,
                "frozen Vim or MSYS binary identity differs");
    }
}

QByteArray contents(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool editor_grid(SessionModel& model, int columns, int rows, const std::string& text, bool inserting) {
    const auto& screen = model.screen();
    const auto size = model.resize_state();
    if (size.pending || size.transport_columns != columns || size.transport_rows != rows ||
        screen.active_buffer() != termforge::ScreenBuffer::alternate ||
        screen.width() != columns || screen.height() != rows) return false;
    const auto& lines = screen.visible_lines();
    if (row_text(lines.front()) != text) return false;
    for (int r = 1; r < rows - 1; ++r) {
        if (row_text(lines[r]) != "~") return false;
    }
    const auto status = row_text(lines.back());
    return inserting ? status.find("-- INSERT --") == 0 : status.find("[New]") != std::string::npos;
}

void check_painted(SessionModel& model, TerminalWidget& window) {
    const auto image = window.grab().toImage();
    const auto& page = window.painted_page();
    const auto offset = window.painted_row_offset();
    const auto& rows = model.screen().visible_lines();
    require(!image.isNull() && page && offset + rows.size() <= page->lines.size(), "missing painted Vim viewport");
    for (size_t i = 0; i < rows.size(); ++i)
        require(row_text(page->lines[offset + i]) == row_text(rows[i]), "painted Vim row differs");
}

// The first five replies have fixed request positions. For the final CPR the
// host must return the position in the actual output from that Vim process.
void check_edit_input(const std::string& bytes, const std::string& transport) {
    std::string capability_reply;
    try {
        capability_reply = vim_capability_reply(transport);
    } catch (const std::exception& error) {
        std::cerr << error.what() << " transport_hex=" << QByteArray::fromStdString(transport).toHex().constData() << '\n';
        throw;
    }
    const std::vector<std::string> expected{
        "\x1b[2;2R", "\x1b[3;1R", "\x1b[1;1R", "\x1b[>65;330;0c", "\x1b[1;1R", capability_reply
    };
    std::string keys;
    size_t next = 0;
    for (size_t i = 0; i < bytes.size();) {
        if (bytes[i] == '\x1b') {
            if (next == expected.size() || bytes.compare(i, expected[next].size(), expected[next]) != 0) {
                std::cerr << "Vim reply index=" << next << " offset=" << i
                          << " input_hex=" << QByteArray::fromStdString(bytes).toHex().constData()
                          << " transport_hex=" << QByteArray::fromStdString(transport).toHex().constData() << '\n';
                throw std::runtime_error("unexpected reply during the Vim edit");
            }
            i += expected[next++].size();
        } else {
            keys += bytes[i++];
        }
    }
    require(next == expected.size() && keys == "iTF_CANDIDATE_TUI", "incomplete Vim replies or edit input");
}

void check_recorded_probe(const QJsonObject& record) {
    const auto decoded = [&](const char* key) {
        const auto hex = record.value(key).toString().toLatin1();
        const auto data = QByteArray::fromHex(hex);
        require(!hex.isEmpty() && data.toHex() == hex, "invalid recorded Vim probe bytes");
        return data.toStdString();
    };
    const auto output = decoded("last_two_cpr_and_intervening_output_hex");
    const auto input = decoded("checked_outbound_input_hex");
    const auto actual = decoded("actual_reply_hex");
    const auto offset = record.value("final_reply_byte_offset").toInt(-1);
    require(offset >= 0 && static_cast<size_t>(offset) <= input.size() &&
            input.compare(offset, actual.size(), actual) == 0 && vim_capability_reply(output) == actual,
            "recorded cursor and the last query disagree");
    check_edit_input(input, output);
}

void check_recorded_probes(const QString& path) {
    const auto records = QJsonDocument::fromJson(contents(path)).object();
    const auto hosted = records.value("fixed_grid_recurrence").toObject();
    const auto local = records.value("fixed_grid_local_capture").toObject();
    require(hosted.value("old_expected_hex") == local.value("actual_reply_hex") &&
            hosted.value("actual_reply_hex") != local.value("actual_reply_hex"),
            "Vim probe references must exercise both observed cursor positions");
    check_recorded_probe(hosted);
    check_recorded_probe(local);
}

class ObservedSystemClipboard final : public ClipboardReader {
    SystemClipboardReader reader_;
public:
    ClipboardRead read(quintptr owner) override {
        vim_paste_trace::reader_thread.store(GetCurrentThreadId());
        std::cerr << "Vim hosted paste checkpoint=system-read-started\n";
        auto result = reader_.read(owner);
        std::cerr << "Vim hosted paste checkpoint=system-read-returned expected_text="
                  << (result.status == ClipboardRead::Status::ok && result.text == u"\u4e2d-Z") << '\n';
        return result;
    }
};

int readconsole_child() {
    BOOL owned = FALSE;
    if (!IsProcessInJob(GetCurrentProcess(), nullptr, &owned) || !owned) return 3;
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0, count = 0;
    if (!SetConsoleMode(input, ENABLE_VIRTUAL_TERMINAL_INPUT) || !GetConsoleMode(output, &mode) ||
        !SetConsoleMode(output, mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) return 4;
    constexpr char ready[] = "\x1b[?2004hTF_READCONSOLE_READY\r\n";
    if (!WriteFile(output, ready, sizeof(ready) - 1, &count, nullptr) || count != sizeof(ready) - 1) return 5;
    std::wstring units;
    do {
        wchar_t unit = 0;
        if (!ReadConsoleW(input, &unit, 1, &count, nullptr) || count != 1 || units.size() > 128) return 6;
        if (unit == 4) break;
        units += unit;
    } while (true);
    write_file(QStringLiteral("received.utf8"), QString::fromStdWString(units).toUtf8());
    return 0;
}

QJsonObject readconsole_control() {
    require(qgetenv("GITHUB_ACTIONS") == "true" && qgetenv("RUNNER_ENVIRONMENT") == "github-hosted" &&
            QGuiApplication::platformName() == "windows", "clipboard control requires hosted Windows");
    QTemporaryDir workspace;
    require(workspace.isValid(), "missing workspace");
    SessionModel model;
    TerminalWidget window(model);
    resize(window, 80, 24);
    window.show(); QApplication::setActiveWindow(&window); window.setFocus(); QApplication::processEvents();
    require(model.start(QCoreApplication::applicationFilePath().toStdWString(), L"--readconsole-child",
                        workspace.path().toStdWString(), input_trace), "ReadConsoleW child did not start");
    wait(model, [&] { return model.bracketed_paste() &&
        row_text(model.screen().visible_lines()[0]) == "TF_READCONSOLE_READY"; }, "reader not ready");
    window.setClipboardReaderForTest(std::make_unique<ObservedSystemClipboard>());
    require(SystemClipboardWriter(window).write(u"\u4e2d-Z").status == ClipboardWrite::Status::ok,
            "could not publish control text");
    vim_paste_trace::SlowWait slow_wait;
    QTest::keyClick(&window, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    wait(model, [&] { return window.paste_notice() == "Pasted"; }, "ReadConsoleW control did not paste");
    require(model.send(std::string(1, 4)), "child EOT was rejected");
    wait(model, [&] { return model.finished(); }, "control child did not exit");
    const auto expected = QByteArray::fromHex("1b5b3230307ee4b8ad2d5a1b5b3230317e");
    const auto received = contents(workspace.filePath("received.utf8"));
    require(received == expected && QByteArray::fromStdString(input_bytes()) == expected + '\x04' &&
            model.natural_exit() && model.exit_code() == 0 && model.cleanup_verified() &&
            !model.active_processes_after(), "ReadConsoleW paste did not match the transport");
    return {{"scenario", "ReadConsoleW-paste-control"}, {"received_utf8", QString::fromLatin1(received.toHex())}};
}

QJsonObject scenario(const QString& source, bool clipboard_paste) {
    const auto checkpoint = [clipboard_paste](const char* phase) {
        if (clipboard_paste) std::cerr << "Vim hosted paste checkpoint=" << phase << '\n';
    };
    if (clipboard_paste) {
        require(qgetenv("GITHUB_ACTIONS") == "true" && qgetenv("RUNNER_ENVIRONMENT") == "github-hosted" &&
                QGuiApplication::platformName() == "windows", "system clipboard test requires hosted Windows QPA");
    }
    QTemporaryDir workspace;
    require(workspace.isValid(), "Vim workspace unavailable");
    stage_vim(source, QDir(workspace.path()));
    // Autocommands only observe Vim state. All buffer edits and the save/quit
    // command enter through the widget, using the original MSYS DLL at a fixed 80x24.
    QByteArray observation;
    if (clipboard_paste) {
        observation += "set encoding=utf-8 fileencoding=utf-8\n";
        if (std::getenv("TERMFORGE_VIM_PASTE_TRACE"))
            observation += "autocmd TextChangedI * if getline(1) ==# 'TF_CANDIDATE_TUI\xe4\xb8\xad-Z' "
                "| call writefile(['observed'], 'paste-in-vim', 'b') | endif\n";
    }
    write_file(workspace.filePath("observe.vim"), observation +
        "autocmd VimEnter * call writefile([printf('%dx%d', &columns, &lines)], 'entered', 'b')\n"
        "autocmd InsertEnter * call writefile(['INSERT'], 'inserted', 'b')\n"
        "autocmd VimResized * call writefile([printf('%dx%d', &columns, &lines)], 'resized', 'b')\n");
    write_file(workspace.filePath("run.cmd"),
        "@echo off\r\nprompt TF_READY$G\r\necho TF_VIM_PRIMARY\r\n"
        "set \"PATH=%CD%\\usr\\bin;%SystemRoot%\\System32\"\r\nset TERM=xterm-256color\r\nset TERMINFO=/usr/share/terminfo\r\nset LC_ALL=" +
        QByteArray(clipboard_paste ? "C.UTF-8" : "C") + "\r\n"
        "usr\\bin\\vim.exe -Nu NONE -n -i NONE --cmd \"source observe.vim\" editor.txt\r\n"
        "echo TF_VIM_EXIT_%errorlevel%\r\n");
    wchar_t sys[MAX_PATH]{};
    const auto count = GetSystemDirectoryW(sys, MAX_PATH);
    require(count && count < MAX_PATH, "system directory unavailable");
    SessionModel model;
    model.enable_transport_capture();
    TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    TerminalWidget window(model);
    resize(window, 80, 24);
    window.show();
    window.setFocus();
    QApplication::processEvents();
    require(model.start((QString::fromWCharArray(sys) + "\\cmd.exe").toStdWString(), L"/d /q /k run.cmd",
                        workspace.path().toStdWString(), input_trace), "could not start Vim shell");
    require(model.uses_host_resize_maps(), "Vim requires the fixed-source ConPTY product path");
    checkpoint("shell-started");
    wait(model, [&] { return contents(workspace.filePath("entered")) == "80x24" &&
        editor_grid(model, 80, 24, "", false); }, "80x24 Vim entry differs");
    check_painted(model, window);
    require(model.application_cursor_keys(), "Vim application cursor mode missing");
    checkpoint("editor-ready");
    QTest::keyClicks(&window, "i");
    wait(model, [&] { return contents(workspace.filePath("inserted")) == "INSERT" &&
        editor_grid(model, 80, 24, "", true); }, "Vim did not enter insert mode");
    QTest::keyClicks(&window, "TF_CANDIDATE_");
    wait(model, [&] { return editor_grid(model, 80, 24, "TF_CANDIDATE_", true); }, "initial edit differs");
    QTest::keyClicks(&window, "TUI");
    wait(model, [&] { return editor_grid(model, 80, 24, "TF_CANDIDATE_TUI", true); }, "fixed-size edit differs");
    check_painted(model, window);
    auto edited_input = input_bytes();
    check_edit_input(edited_input, model.transport_capture());
    checkpoint("edit-and-replies-verified");
    QByteArray expected_file("TF_CANDIDATE_TUI");
    if (clipboard_paste) {
        require(model.bracketed_paste(), "Vim did not enable bracketed paste");
        window.setClipboardReaderForTest(std::make_unique<ObservedSystemClipboard>());
        const auto preparation = qgetenv("TERMFORGE_VIM_GLYPH_CONTROL");
        if (!preparation.isEmpty()) {
            require(preparation == "ascii" || preparation == "han", "unknown diagnostic draw control");
            const auto text = preparation == "ascii" ? std::string_view("A") : std::string_view("\xe4\xb8\xad");
            QImage surface(window.cell_width() * 2, window.cell_height(), QImage::Format_ARGB32_Premultiplied);
            surface.fill(Qt::black);
            // Keep one window font, paint device and glyph throughout this
            // diagnostic so text shaping and rasterization can be timed separately.
            QElapsedTimer timer;
            timer.start();
            qint64 previous = 0;
            const auto phase = [&](const char* name) {
                const auto elapsed = timer.nsecsElapsed() / 1000;
                std::fprintf(stderr, "glyph-phase input=%s phase=%s us=%lld total_us=%lld\n",
                             preparation.constData(), name, static_cast<long long>(elapsed - previous),
                             static_cast<long long>(elapsed));
                previous = elapsed;
            };
            const auto label = QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
            QTextLayout layout(label, window.font(), &surface);
            phase("construct-layout");
            layout.beginLayout();
            phase("begin-layout");
            auto line = layout.createLine();
            require(line.isValid(), "missing diagnostic glyph line");
            phase("create-line");
            line.setLineWidth(surface.width());
            phase("set-line-width");
            layout.endLayout();
            phase("end-layout");
            const auto runs = layout.glyphRuns();
            require(runs.size() == 1 && runs.front().glyphIndexes().size() == 1,
                    "expected exactly one glyph run for the diagnostic control");
            const auto glyph = runs.front().glyphIndexes().front();
            const auto font = runs.front().rawFont();
            require(font.isValid() && glyph != 0, "missing diagnostic glyph");
            phase("get-glyph-run");
            const auto alpha = font.alphaMapForGlyph(glyph);
            require(!alpha.isNull(), "missing diagnostic raster");
            phase("raster-glyph");
            std::fprintf(stderr, "glyph-control input=%s family=%s glyph=%u width=%d height=%d\n",
                         preparation.constData(), font.familyName().toUtf8().constData(), glyph,
                         alpha.width(), alpha.height());
            QPainter painter(&surface);
            painter.setFont(window.font());
            painter.setPen(Qt::white);
            const auto started = GetTickCount64();
            paint_cell_text(painter, surface.rect(), text);
            std::fprintf(stderr, "offscreen-draw-control kind=%s elapsed=%llu\n", preparation.constData(),
                         GetTickCount64() - started);
        }
        const auto result = SystemClipboardWriter(window).write(u"\u4e2d-Z");
        require(result.status == ClipboardWrite::Status::ok && IsClipboardFormatAvailable(CF_UNICODETEXT),
                "could not publish the controlled Unicode clipboard");
        checkpoint("clipboard-published");
        vim_paste_trace::SlowWait slow_wait(workspace.filePath("paste-in-vim").toStdWString());
        TERMFORGE_VIM_PASTE_PHASE("published-with-owned-window");
        QTimer modal_check;
        bool unexpected_dialog = false;
        QObject::connect(&modal_check, &QTimer::timeout, &window, [&] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                unexpected_dialog = true;
                checkpoint("unexpected-dialog");
                dialog->reject();
            }
        });
        modal_check.start(100);
        TERMFORGE_VIM_PASTE_PHASE("qtest-start");
        QTest::keyClick(&window, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        TERMFORGE_VIM_PASTE_PHASE("qtest-returned");
        checkpoint("shortcut-dispatched");
        expected_file += "\xe4\xb8\xad-Z";
        QString last_notice;
        wait(model, [&] {
            const auto notice = window.paste_notice();
            if (notice != last_notice) {
                std::cerr << "Vim hosted paste notice=" << notice.toStdString() << '\n';
                last_notice = notice;
            }
            return unexpected_dialog || (notice == "Pasted" &&
                editor_grid(model, 80, 24, expected_file.toStdString(), true));
        }, "Vim did not insert the Unicode paste");
        require(!unexpected_dialog, "single-line Vim paste unexpectedly opened a dialog");
        TERMFORGE_VIM_PASTE_PHASE("ui-verified-edited-grid");
        checkpoint("pasted-grid-verified");
        check_painted(model, window);
        edited_input += "\x1b[200~\xe4\xb8\xad-Z\x1b[201~";
        require(input_bytes() == edited_input, "Vim paste did not use one complete bracketed UTF-8 frame");
        checkpoint("paste-verified");
        QTextLayout sample(QString::fromUtf8("\xe4\xb8\xad"), window.font(), &window);
        sample.beginLayout(); auto line = sample.createLine();
        if (line.isValid()) line.setLineWidth(window.cell_width() * 2);
        sample.endLayout();
        for (const auto& run : sample.glyphRuns()) {
            const auto glyphs = run.glyphIndexes();
            std::fprintf(stderr, "post-paste-layout request=%s resolved=%s glyphs=%lld first=%u\n",
                         window.font().family().toUtf8().constData(), run.rawFont().familyName().toUtf8().constData(),
                         static_cast<long long>(glyphs.size()), glyphs.isEmpty() ? 0 : glyphs.front());
        }
    }
    expected_file += '\n';
    require(!QFile::exists(workspace.filePath("resized")), "unexpected VimResized during fixed-size edit");
    QTest::keyClick(&window, Qt::Key_Escape);
    QTest::keyClicks(&window, ":wq");
    QTest::keyClick(&window, Qt::Key_Return);
    const auto has_line = [&](std::string_view text) {
        for (const auto& line : model.screen().visible_lines()) if (row_text(line) == text) return true;
        return false;
    };
    wait(model, [&] { return has_line("TF_VIM_EXIT_0") && has_line("TF_READY>"); }, "Vim did not return to cmd");
    require(input_bytes() == edited_input + "\x1b:wq\r", "save and quit key bytes differ");
    require(contents(workspace.filePath("editor.txt")) == expected_file, "saved Vim file differs");
    if (clipboard_paste) std::fprintf(stderr, "Vim TextChangedI saw complete synthetic line=%d\n",
                                      contents(workspace.filePath("paste-in-vim")) == "observed");
    checkpoint("saved-and-returned");
    require(model.screen().active_buffer() == termforge::ScreenBuffer::primary && !model.application_cursor_keys() &&
            has_line("TF_VIM_PRIMARY"), "original primary screen or cursor mode did not return");
    const auto clean = [](const auto& lines) {
        for (const auto& line : lines) {
            const auto text = row_text(line);
            if (text == "~" || text.find("TF_CANDIDATE_") != std::string::npos ||
                text.find("-- INSERT --") != std::string::npos) return false;
        }
        return true;
    };
    require(clean(model.screen().visible_lines()) && clean(model.screen().history_lines()), "Vim leaked into shell history");
    if (clipboard_paste) require(!model.bracketed_paste(), "Vim did not restore the shell paste mode");
    check_painted(model, window);
    const auto transport = model.transport_capture();
    const auto enter = transport.find("\x1b[?1049h");
    require(enter != std::string::npos && transport.find("\x1b[?1049l", enter) != std::string::npos, "missing 1049 pair");
    QTest::keyClicks(&window, "set /a 731+19");
    QTest::keyClick(&window, Qt::Key_Return);
    wait(model, [&] { return has_line("750"); }, "restored shell did not execute the next command");
    QTest::keyClicks(&window, "exit 0");
    QTest::keyClick(&window, Qt::Key_Return);
    wait(model, [&] { return model.finished(); }, "Vim shell did not exit");
    require(model.error().isEmpty() && model.natural_exit() && model.exit_code() == 0 && model.output_eof() &&
            model.cleanup_verified() && model.active_processes_after() == 0, "incomplete Vim shell lifecycle");
    return {{"scenario",clipboard_paste ? "vim-fixed-grid-clipboard-paste" : "vim-fixed-grid-edit"},{"vim_enter","80x24"},
            {"edit_input_hex",QString::fromLatin1(QByteArray::fromStdString(edited_input).toHex())},{"file_bytes",expected_file.size()},{"saved_hex",QString::fromLatin1(expected_file.toHex())},{"shell_answer",750},{"cleanup_verified",true}};
}
}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--readconsole-child") return readconsole_child();
        if (argc == 3 && std::string_view(argv[1]) == "--probe-reference") {
            QCoreApplication app(argc, argv);
            check_recorded_probes(app.arguments().last());
            return 0;
        }
        if (!owned_job_ready()) return 2;
        PasteApplication app(argc, argv);
        const auto arguments = app.arguments();
        if (arguments.size() == 2 && arguments[1] == "--hosted-paste-readconsole") {
            std::cout << QJsonDocument(readconsole_control()).toJson(QJsonDocument::Compact).constData() << '\n';
            return 0;
        }
        const bool paste = arguments.size() == 3 && arguments[1] == "--hosted-paste";
        if (arguments.size() != 2 && !paste) return 2;
        std::cout << QJsonDocument(scenario(arguments.last(), paste)).toJson(QJsonDocument::Compact).constData() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
