#include "tui_test_support.hpp"
#include "vim_capability_probe.hpp"
#include "vim_resize_probe.hpp"
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>

namespace {
using namespace termforge::qt;
using namespace termforge::qt::tui_test;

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

// The first five replies have fixed request positions. For the startup CPR the
// host must return the position in the actual output from that Vim process.
void check_edit_input(const std::string& bytes, const std::string& transport,
                      std::string_view expected_keys = "iTF_CANDIDATE_TUI") {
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
    require(next == expected.size() && keys == expected_keys, "incomplete Vim replies or edit input");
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

    const auto resize = records.value("mapped_resize_exchanges").toObject();
    const auto edit = resize.value("edit_output").toString().toStdString();
    const auto quit = resize.value("quit_output").toString().toStdString();
    const auto keys = resize.value("edit_input").toString().toStdString();
    const auto save = resize.value("quit_input").toString().toStdString();
    using namespace vim_resize_probe;
    require(edit_matches(edit, keys) && quit_matches(quit, save), "recorded resize exchanges differ");
    require(!edit_matches(edit, "\x1b[1;14RUI") && !edit_matches(edit, "\x1b[1;14RTTUI") &&
            !edit_matches(edit, "T\x1b[1;14RUI") && !edit_matches(edit, "\x1b[1;13RTUI") &&
            !edit_matches(edit + "\x1b[6n", keys) && !edit_matches("", keys),
            "resize probe accepted incorrect input or a missing or repeated request");
    require(!quit_matches(quit, "\x1b:wq\r") && !quit_matches(quit, "\x1b:wq\r\x1b[3;10R") &&
            !quit_matches(quit, save + "T") && !quit_matches(quit.substr(0, quit.size() - 4), save) &&
            !quit_matches(quit + "\x1b[6n", save), "quit probe accepted an unmatched cursor report");
}

class ObservedSystemClipboard final : public ClipboardReader {
    SystemClipboardReader reader_;
public:
    ClipboardRead read(quintptr owner) override {
        std::cerr << "Vim hosted paste checkpoint=system-read-started\n";
        auto result = reader_.read(owner);
        std::cerr << "Vim hosted paste checkpoint=system-read-returned expected_text="
                  << (result.status == ClipboardRead::Status::ok && result.text == u"\u4e2d-Z") << '\n';
        return result;
    }
};

// The first three characters were typed after the resize. Selecting them
// with the wide character proves that a stale copy of the paste cannot pass.
void copy_resized_edit(TerminalWidget& window) {
    constexpr int prefix = 13; // TF_CANDIDATE_
    const auto margin = window.content_margin();
    const auto width = window.cell_width();
    const QPointF first(margin + prefix * width + 1, margin + window.cell_height() / 2);
    const QPointF last(margin + (prefix + 7) * width - 1, first.y());
    QMouseEvent press(QEvent::MouseButtonPress, first, window.mapToGlobal(first),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, last, window.mapToGlobal(last),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, last, window.mapToGlobal(last),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &press);
    QApplication::sendEvent(&window, &move);
    QApplication::sendEvent(&window, &release);
    require(window.has_selection(), "resized Vim text was not selected");
    const auto before = GetClipboardSequenceNumber();
    QTest::keyClick(&window, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    const auto read = SystemClipboardReader().read(window.winId());
    require(window.last_copy().status == ClipboardWrite::Status::ok && GetClipboardSequenceNumber() != before &&
            read.status == ClipboardRead::Status::ok && read.text == u"TUI\u4e2d-Z",
            "resized Vim selection did not reach the Windows clipboard");
}

// Hold the window fixed. A changed font must reach Vim before the next
// edit, and that first key must survive each independent MSYS resize.
void zoom_edit(SessionModel& model, TerminalWidget& window, const QString& resized) {
    const auto original = window.size();
    const int margin = window.content_margin();
    std::string text = "TF_CANDID";
    QTest::keyClicks(&window, QString::fromStdString(text));
    wait(model, [&] { return editor_grid(model, 80, 24, text, true); }, "initial zoom edit differs");
    auto received = input_bytes();
    check_edit_input(received, model.transport_capture(), "i" + text);
    const struct { Qt::Key key; int points; char first; } steps[] = {
        {Qt::Key_Minus, 10, 'A'}, {Qt::Key_Equal, 11, 'T'}, {Qt::Key_Equal, 12, 'E'}, {Qt::Key_Minus, 11, '_'}
    };
    for (const auto& step : steps) {
        const auto offset = model.transport_consumed();
        const int old_columns = model.screen().width(), old_rows = model.screen().height();
        QTest::keyClick(&window, step.key, Qt::ControlModifier);
        const int columns = (original.width() - 2 * margin) / window.cell_width();
        const int rows = (original.height() - 3 * margin) / window.cell_height() - 1;
        require(window.font().pointSize() == step.points && window.size() == original &&
                (columns != old_columns || rows != old_rows), "font step did not change the Vim grid");
        const auto dimensions = QByteArray::number(columns) + 'x' + QByteArray::number(rows);
        std::cerr << "Vim zoom " << step.points << "pt " << dimensions.constData() << '\n';
        wait(model, [&] { return contents(resized) == dimensions && editor_grid(model, columns, rows, text, true); },
             "Vim font resize or redraw incomplete");
        check_painted(model, window);
        received += "\x1b[1;" + std::to_string(text.size() + 1) + 'R';
        require(vim_resize_probe::mapped_query(model.transport_capture(offset)) && input_bytes() == received,
                "unexpected Vim query, CPR or leaked zoom chord");
        QTest::keyClicks(&window, QString(1, QLatin1Char(step.first)));
        text += step.first;
        received += step.first;
        wait(model, [&] { return editor_grid(model, columns, rows, text, true); }, "Vim lost a first key after zoom");
        require(input_bytes() == received, "Vim received unexpected input after zoom");
    }
}

enum class Scenario { fixed, paste, resize_edit, resize_paste, zoom_edit };

QJsonObject scenario(const QString& source, Scenario scenario) {
    const bool combined = scenario == Scenario::resize_paste;
    const bool clipboard_paste = scenario == Scenario::paste || combined;
    const bool zooming = scenario == Scenario::zoom_edit;
    const bool live_resize = scenario == Scenario::resize_edit || combined || zooming;
    QElapsedTimer scenario_clock;
    scenario_clock.start();
    const auto checkpoint = [clipboard_paste, &scenario_clock](const char* phase) {
        if (clipboard_paste) std::cerr << "Vim hosted paste checkpoint=" << phase
                                      << " elapsed_ms=" << scenario_clock.elapsed() << '\n';
    };
    if (clipboard_paste) {
        require(qgetenv("GITHUB_ACTIONS") == "true" && qgetenv("RUNNER_ENVIRONMENT") == "github-hosted" &&
                QGuiApplication::platformName() == "windows", "system clipboard test requires hosted Windows QPA");
    }
    QTemporaryDir workspace;
    require(workspace.isValid(), "Vim workspace unavailable");
    stage_vim(source, QDir(workspace.path()));
    // Autocommands only observe Vim state. All buffer edits and the save/quit
    // command enter through the widget, using the original MSYS DLL.
    QByteArray observation;
    if (clipboard_paste) observation += "set encoding=utf-8 fileencoding=utf-8\n";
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
                        workspace.path().toStdWString(), observe_input), "could not start Vim shell");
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
    const auto resized = workspace.filePath("resized");
    if (zooming) zoom_edit(model, window, resized);
    else QTest::keyClicks(&window, "TF_CANDIDATE_");
    wait(model, [&] { return editor_grid(model, 80, 24, "TF_CANDIDATE_", true); }, "initial edit differs");
    const auto resize_offset = model.transport_consumed();
    const auto prefix = live_resize ? input_bytes() : std::string{};
    if (live_resize) {
        if (!zooming) {
            check_edit_input(prefix, model.transport_capture(), "iTF_CANDIDATE_");
            require(!QFile::exists(resized), "unexpected VimResized before resize");
        }
        resize(window, 60, 12);
        try {
            wait(model, [&] { return contents(resized) == "60x12" &&
                editor_grid(model, 60, 12, "TF_CANDIDATE_", true); }, "Vim resize or redraw incomplete");
        } catch (...) {
            const auto state = model.resize_state();
            std::cerr << "pre-key resize: pending=" << state.pending << " grid=" << state.transport_columns
                      << "x" << state.transport_rows << " VimResized="
                      << (QFile::exists(resized) ? contents(resized).constData() : "missing")
                      << " status=" << row_text(model.screen().visible_lines().back()) << '\n';
            throw;
        }
        check_painted(model, window);
    }
    QTest::keyClicks(&window, "TUI");
    wait(model, [&] { return editor_grid(model, live_resize ? 60 : 80, live_resize ? 12 : 24,
                                        "TF_CANDIDATE_TUI", true); },
         live_resize ? "post-resize edit differs" : "fixed-size edit differs");
    check_painted(model, window);
    auto edited_input = input_bytes();
    if (live_resize) {
        require(edited_input.compare(0, prefix.size(), prefix) == 0 &&
                vim_resize_probe::edit_matches(model.transport_capture(resize_offset),
                                               std::string_view(edited_input).substr(prefix.size())),
                "Vim resize request, reply or first keys differ");
    } else {
        check_edit_input(edited_input, model.transport_capture());
    }
    checkpoint("edit-and-replies-verified");
    QByteArray expected_file("TF_CANDIDATE_TUI");
    if (clipboard_paste) {
        require(model.bracketed_paste(), "Vim did not enable bracketed paste");
        window.setClipboardReaderForTest(std::make_unique<ObservedSystemClipboard>());
        const auto result = SystemClipboardWriter(window).write(u"\u4e2d-Z");
        require(result.status == ClipboardWrite::Status::ok && IsClipboardFormatAvailable(CF_UNICODETEXT),
                "could not publish the controlled Unicode clipboard");
        checkpoint("clipboard-published");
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
        QTest::keyClick(&window, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        checkpoint("shortcut-dispatched");
        expected_file += "\xe4\xb8\xad-Z";
        QString last_notice;
        wait(model, [&] {
            const auto notice = window.paste_notice();
            if (notice != last_notice) {
                std::cerr << "Vim hosted paste notice=" << notice.toStdString()
                          << " elapsed_ms=" << scenario_clock.elapsed() << '\n';
                last_notice = notice;
            }
            return unexpected_dialog || (notice == "Pasted" &&
                editor_grid(model, live_resize ? 60 : 80, live_resize ? 12 : 24, expected_file.toStdString(), true));
        }, "Vim did not insert the Unicode paste");
        require(!unexpected_dialog, "single-line Vim paste unexpectedly opened a dialog");
        checkpoint("pasted-grid-verified");
        check_painted(model, window);
        edited_input += "\x1b[200~\xe4\xb8\xad-Z\x1b[201~";
        require(input_bytes() == edited_input, "Vim paste did not use one complete bracketed UTF-8 frame");
        checkpoint("paste-verified");
        if (combined) {
            copy_resized_edit(window);
            require(input_bytes() == edited_input, "local Vim selection or copy wrote input bytes");
            checkpoint("resized-copy-verified");
        }
    }
    expected_file += '\n';
    if (!live_resize) require(!QFile::exists(resized), "unexpected VimResized during fixed-size edit");
    const auto quit_offset = model.transport_consumed();
    QTest::keyClick(&window, Qt::Key_Escape);
    QTest::keyClicks(&window, ":wq");
    QTest::keyClick(&window, Qt::Key_Return);
    const auto has_line = [&](std::string_view text) {
        for (const auto& line : model.screen().visible_lines()) if (row_text(line) == text) return true;
        return false;
    };
    wait(model, [&] { return has_line("TF_VIM_EXIT_0") && has_line("TF_READY>") &&
        (!live_resize || input_bytes().size() >= edited_input.size() + vim_resize_probe::quit_input.size()); },
        "Vim did not return to cmd or complete the prompt reply");
    if (live_resize) {
        const auto quit = input_bytes();
        const auto size = model.resize_state();
        const auto& rows = model.screen().visible_lines();
        require(!size.pending && size.transport_columns == 60 && size.transport_rows == 12 &&
                model.screen().width() == 60 && rows.size() == 12 &&
                row_text(rows[0]) == "TF_VIM_PRIMARY" && row_text(rows[1]) == "TF_VIM_EXIT_0" &&
                row_text(rows[2]).empty() && row_text(rows[3]) == "TF_READY>",
                "restored cmd grid or prompt position differs after Vim resize");
        require(quit.compare(0, edited_input.size(), edited_input) == 0 &&
                vim_resize_probe::quit_matches(model.transport_capture(quit_offset),
                                               std::string_view(quit).substr(edited_input.size())),
                "Vim save, quit or restored prompt reply differs");
    } else {
        require(input_bytes() == edited_input + "\x1b:wq\r", "save and quit key bytes differ");
    }
    require(contents(workspace.filePath("editor.txt")) == expected_file, "saved Vim file differs");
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
    const auto name = combined ? "vim-live-resize-clipboard-roundtrip" :
                      zooming ? "vim-font-zoom-edit" :
                      live_resize ? "vim-edit-live-resize" :
                      clipboard_paste ? "vim-fixed-grid-clipboard-paste" : "vim-fixed-grid-edit";
    return {{"scenario",name},{"vim_enter","80x24"},
            {"edit_input_hex",QString::fromLatin1(QByteArray::fromStdString(edited_input).toHex())},{"file_bytes",expected_file.size()},{"saved_hex",QString::fromLatin1(expected_file.toHex())},{"shell_answer",750},{"cleanup_verified",true}};
}
}

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--probe-reference") {
            QCoreApplication app(argc, argv);
            check_recorded_probes(app.arguments().last());
            return 0;
        }
        if (!owned_job_ready()) return 2;
        QApplication app(argc, argv);
        const auto arguments = app.arguments();
        auto mode = Scenario::fixed;
        if (arguments.size() == 3 && arguments[1] == "--hosted-paste") mode = Scenario::paste;
        else if (arguments.size() == 3 && arguments[1] == "--hosted-resize-paste") mode = Scenario::resize_paste;
        else if (arguments.size() == 3 && arguments[1] == "--live-resize") mode = Scenario::resize_edit;
        else if (arguments.size() == 3 && arguments[1] == "--font-zoom") mode = Scenario::zoom_edit;
        else if (arguments.size() != 2) return 2;
        std::cout << QJsonDocument(scenario(arguments.last(), mode)).toJson(QJsonDocument::Compact).constData() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
