// Hosted-only system CF_UNICODETEXT verification for the formal Qt copy entry.
// Locally this executable returns a bounded skip without touching the user CF.
#include "tui_test_support.hpp"
#include "hosted_key_input.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "selection_fixture.hpp"
#include "paste_fixture.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QMessageBox>
#include <QPushButton>
#include <QFontMetricsF>
#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QProcess>
#include <QTest>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

using termforge::qt::ClipboardWrite;
using termforge::qt::SessionModel;
using termforge::qt::TerminalWidget;
using termforge::qt::test::selection_child;
using termforge::qt::test::paste_child;
using termforge::qt::test::PasteFixture;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
bool hosted() {
    return qEnvironmentVariable("GITHUB_ACTIONS") == "true" &&
           qEnvironmentVariable("RUNNER_ENVIRONMENT") == "github-hosted";
}
#ifdef Q_OS_WIN
std::u16string read_cf(HWND owner) {
    if (!OpenClipboard(owner)) throw std::runtime_error("independent OpenClipboard failed");
    struct Close { ~Close() { CloseClipboard(); } } close;
    HANDLE memory = GetClipboardData(CF_UNICODETEXT);
    if (!memory) throw std::runtime_error("independent CF_UNICODETEXT unavailable");
    const auto* text = static_cast<const char16_t*>(GlobalLock(memory));
    if (!text) throw std::runtime_error("independent GlobalLock failed");
    const size_t units = GlobalSize(memory) / sizeof(char16_t);
    const auto* end = std::find(text, text + units, u'\0');
    const bool terminated = end != text + units;
    std::u16string result(text, end);
    GlobalUnlock(memory);
    require(terminated, "CF_UNICODETEXT has no terminating UTF-16 NUL");
    return result;
}
void write_cf(HWND owner, const std::u16string& text) {
    if (!OpenClipboard(owner)) throw std::runtime_error("sentinel OpenClipboard failed");
    struct Close { ~Close() { CloseClipboard(); } } close;
    require(EmptyClipboard() != FALSE, "sentinel EmptyClipboard failed");
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(char16_t));
    require(memory != nullptr, "sentinel GlobalAlloc failed");
    auto* destination = static_cast<char16_t*>(GlobalLock(memory));
    require(destination != nullptr, "sentinel GlobalLock failed");
    std::copy(text.begin(), text.end(), destination);
    destination[text.size()] = 0;
    GlobalUnlock(memory);
    require(SetClipboardData(CF_UNICODETEXT, memory) != nullptr, "sentinel SetClipboardData failed");
}
int clipboard_holder(const std::string& ready, const std::string& release) {
    WNDCLASSW cls{}; cls.lpfnWndProc = DefWindowProcW; cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"TermForgeClipboardHolder";
    RegisterClassW(&cls);
    HWND window = CreateWindowExW(0, cls.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);
    if (!window) return 3;
    if (!OpenClipboard(window)) return 4;
    EmptyClipboard();
    const std::u16string sentinel = u"TF-CLIPBOARD-HOLD-SENTINEL";
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (sentinel.size() + 1) * sizeof(char16_t));
    if (!memory) return 5;
    auto* destination = static_cast<char16_t*>(GlobalLock(memory));
    if (!destination) return 6;
    std::copy(sentinel.begin(), sentinel.end(), destination); destination[sentinel.size()] = 0; GlobalUnlock(memory);
    if (!SetClipboardData(CF_UNICODETEXT, memory)) return 7;
    std::ofstream(ready).put('1');
    for (int i = 0; i < 300; ++i) {
        if (std::ifstream(release).good()) break;
        Sleep(20);
    }
    CloseClipboard();
    DestroyWindow(window);
    return 0;
}
#endif
HWND create_native_owner() {
    WNDCLASSW cls{}; cls.lpfnWndProc = DefWindowProcW; cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"TermForgeQtClipboardOwner";
    RegisterClassW(&cls);
    HWND window = CreateWindowExW(0, cls.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 1, 1,
                                  nullptr, nullptr, nullptr, nullptr);
    require(window != nullptr, "native clipboard owner window unavailable");
    return window;
}
std::vector<std::string> page_rows(TerminalWidget& terminal) {
    terminal.grab();
    std::vector<std::string> rows;
    const auto& page = terminal.painted_page();
    if (!page) return rows;
    for (const auto& line : page->lines) {
        std::string text;
        for (const auto& cell : line) text += cell.text;
        while (!text.empty() && text.back() == ' ') text.pop_back();
        rows.push_back(std::move(text));
    }
    return rows;
}
bool screen_has_text(const termforge::Screen& screen, std::string_view text) {
    for (size_t row = 0; row < screen.visible_lines().size(); ++row)
        if (termforge::project_line(screen.visible_lines()[row]).text.find(text) != std::string::npos) return true;
    for (size_t row = 0; row < screen.history_lines().size(); ++row)
        if (termforge::project_line(screen.history_lines()[row]).text.find(text) != std::string::npos) return true;
    return false;
}
int find_row(TerminalWidget& terminal, std::string_view text) {
    const auto rows = page_rows(terminal);
    for (size_t row = 0; row < rows.size(); ++row)
        if (rows[row].find(text) != std::string::npos) return static_cast<int>(row);
    return -1;
}
QPoint point(TerminalWidget& terminal, int row, int column) {
    return {TerminalWidget::content_margin() + column * terminal.cell_width() + terminal.cell_width() / 2,
            TerminalWidget::content_margin() + row * terminal.cell_height() + terminal.cell_height() / 2};
}
void drag(TerminalWidget& terminal, QPoint from, QPoint to) {
    QMouseEvent press(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&terminal, &press);
    QMouseEvent move(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&terminal, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&terminal, &release);
    QTest::qWait(10);
}
void send_wheel(TerminalWidget& terminal, int delta) {
    QWheelEvent event(QPointF(20, 20), QPointF(20, 20), QPoint(), QPoint(0, delta),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&terminal, &event);
    QTest::qWait(10);
}
template<class Predicate>
void await(Predicate predicate, const SessionModel& model, QElapsedTimer& lifecycle, const char* message) {
    QElapsedTimer phase; phase.start();
    while (!predicate() && phase.elapsed() < 8000 && lifecycle.elapsed() < 30000) {
        QTest::qWait(10);
        if (!model.error().isEmpty()) throw std::runtime_error(model.error().toStdString());
        if (model.finished() && !predicate()) throw std::runtime_error(std::string("child ended before: ") + message);
    }
    require(predicate(), message);
}
void menu_paste(TerminalWidget& terminal) {
    QTimer::singleShot(0, [] {
        auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        require(popup != nullptr, "Paste context menu missing");
        const auto actions = popup->actions();
        const auto paste = std::find_if(actions.begin(), actions.end(), [](const QAction* action) {
            return action->text() == QStringLiteral("Paste");
        });
        require(paste != actions.end(), "Paste action missing");
        QTest::mouseClick(popup, Qt::LeftButton, Qt::NoModifier, popup->actionGeometry(*paste).center());
    });
    QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(20, 20), terminal.mapToGlobal(QPoint(20, 20)));
    QApplication::sendEvent(&terminal, &event);
}
// Hosted dialog driver: select the button by its QMessageBox role first (the
// product assigns explicit roles), falling back to the label only as a
// diagnostic. Every decision is logged so a rejected dialog can be attributed
// to the fixture instead of being silently treated as a user cancellation.
void click_paste_dialog(const char* label, QMessageBox::ButtonRole role) {
    auto polls = std::make_shared<int>(0);
    auto* timer = new QTimer(qApp);
    timer->setInterval(20);
    QObject::connect(timer, &QTimer::timeout, [timer, label, role, polls] {
        ++*polls;
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        const char* found = "activeModal";
        if (!box) {
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (auto* candidate = qobject_cast<QMessageBox*>(widget)) { box = candidate; break; }
            }
            found = "topLevelScan";
        }
        if (!box) {
            if (*polls >= 250) {
                std::fprintf(stderr, "dialog_helper: no QMessageBox after %d polls\n", *polls);
                timer->stop();
            }
            return;
        }
        timer->stop();
        std::fprintf(stderr, "dialog_helper: box=%s buttons=%d\n", found, static_cast<int>(box->buttons().size()));
        for (auto* button : box->buttons())
            std::fprintf(stderr, "dialog_helper: button='%s' role=%d\n",
                         button->text().toUtf8().constData(), static_cast<int>(box->buttonRole(button)));
        QAbstractButton* chosen = nullptr;
        const char* matched = "";
        for (auto* button : box->buttons())
            if (box->buttonRole(button) == role) { chosen = button; matched = "role"; break; }
        if (!chosen)
            for (auto* button : box->buttons())
                if (button->text() == QString::fromLatin1(label)) { chosen = button; matched = "text"; break; }
        if (!chosen) {
            std::fprintf(stderr, "dialog_helper: no match label='%s' role=%d; rejecting\n", label,
                         static_cast<int>(role));
            box->reject();
            return;
        }
        std::fprintf(stderr, "dialog_helper: click '%s' via %s\n", chosen->text().toUtf8().constData(), matched);
        QTest::mouseClick(chosen, Qt::LeftButton);
        std::fprintf(stderr, "dialog_helper: click sent\n");
    });
    timer->start();
}
std::string read_input_file(const QString& path) {
    QFile file(path); require(file.open(QIODevice::ReadOnly), "paste input file unavailable");
    return file.readAll().toStdString();
}
void check_bracketed_paste(SessionModel& model, TerminalWidget& terminal, HWND hwnd,
                           const QString& input_path, const QString& reference, QElapsedTimer& lifecycle) {
    namespace trace = termforge::qt::tui_test;
    const auto record = QJsonDocument::fromJson(QByteArray::fromStdString(read_input_file(reference))).object();
    const auto peer = QByteArray::fromHex(record.value("received_hex").toString().toLatin1());
    const auto phases = peer.split('|');
    require(phases.size() == 7 && phases.back().isEmpty(), "incomplete original paste reference");
    auto paste = [&] {
        terminal.setFocus();
        QTest::keyClick(&terminal, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    };
    std::string expected;
    for (int phase = 0; phase < 6; ++phase) {
        const bool enabled = phase == 2 || phase == 3;
        await([&] { return model.bracketed_paste() == enabled; }, model, lifecycle, "child mode transition missing");
        write_cf(hwnd, phase % 2 == 0 ? u"TF-PASTE" : u"A\r\nB\n中END");
        if (phase == 3) {
            click_paste_dialog("Cancel", QMessageBox::RejectRole);
            paste();
            await([&] { return terminal.paste_notice() == "Paste cancelled"; }, model, lifecycle, "paste cancel failed");
            require(read_input_file(input_path) == expected && trace::input_bytes() == expected, "cancel sent bytes");
        }
        if (phase % 2) click_paste_dialog("Paste", QMessageBox::AcceptRole);
        paste();
        expected += phases[phase].toStdString();
        await([&] { return terminal.paste_notice() == "Pasted" && read_input_file(input_path) == expected; },
              model, lifecycle, "clipboard bytes differ from original peer");
        QTest::keyClicks(&terminal, "|");
        expected += '|';
    }
    await([&] { return model.bracketed_paste() && read_input_file(input_path) == expected; },
          model, lifecycle, "final delimiter or mode missing");
    require(trace::input_bytes() == expected, "transport writes differ from original peer");
    const auto received_hex = QByteArray::fromStdString(read_input_file(input_path)).toHex();

    // Cross two writer chunk boundaries, including a UTF-8 scalar near the first.
    const std::u16string long_text = std::u16string(1017, u'x') + u"中" + std::u16string(1100, u'y');
    write_cf(hwnd, long_text);
    paste();
    expected += "\x1b[200~" + std::string(1017, 'x') + "中" + std::string(1100, 'y') + "\x1b[201~";
    await([&] { return terminal.paste_notice() == "Pasted" && read_input_file(input_path) == expected; },
          model, lifecycle, "multi-chunk paste frame differs");
    require(trace::input_bytes() == expected, "multi-chunk transport write differs");
    require(model.send(std::string(1, '\x03')), "paste child quit rejected");
    await([&] { return model.finished(); }, model, lifecycle, "paste child did not exit");
    require(model.natural_exit() && model.exit_code() == 37 && model.output_eof() &&
            model.cleanup_verified() && model.active_processes_after() == 0, "paste child cleanup differs");
    std::cout << "{\"scenario\":\"bracketed-paste\",\"child_received_hex\":\"" << received_hex.constData()
              << "\",\"cf_verified\":true,\"transport_matches\":true,\"multichunk_verified\":true}\n";
}

void check_shortcuts(SessionModel& model, TerminalWidget& terminal, HWND hwnd, const QString& input_path,
                     const QString& reference, QElapsedTimer& lifecycle, bool shell) {
    namespace trace = termforge::qt::tui_test;
    const auto record = QJsonDocument::fromJson(QByteArray::fromStdString(read_input_file(reference))).object();
    const auto rows = record.value("rows").toArray();
    require(QGuiApplication::platformName() == "windows" && IsWindow(hwnd), "native terminal handle missing");
    require(record.value("matching_sessions").toInt() == 2 && rows.size() == 6, "incomplete shortcut reference");
    require(record.value("transport").toString().startsWith(shell ? "Local Shell." : "Owned Telnet."),
            "wrong shortcut profile");
    const struct { const char* id; Qt::Key key; Qt::KeyboardModifiers mods; int vk; int scan; } chords[] = {
        {"ctrl-v", Qt::Key_V, Qt::ControlModifier, 'V', 0x2f},
        {"shift-insert", Qt::Key_Insert, Qt::ShiftModifier, VK_INSERT, 0x152},
        {"ctrl-shift-v", Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier, 'V', 0x2f},
        {"ctrl-insert", Qt::Key_Insert, Qt::ControlModifier, VK_INSERT, 0x152},
        {"shift-delete", Qt::Key_Delete, Qt::ShiftModifier, VK_DELETE, 0x153},
        {"ctrl-shift-c", Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier, 'C', 0x2e}
    };
    await([&] { return find_row(terminal, "TF-VT-END") >= 0; }, model, lifecycle, "copy text missing");
    const std::string source = shell ? "BETA 中文 e\xcc\x81" : "TF-UNICODE:中文 e\xcc\x81";
    const int line = find_row(terminal, source);
    require(line >= 0, "shortcut source row missing");
    if (shell) {
        terminal.activateWindow();
        SetForegroundWindow(hwnd);
        terminal.setFocus();
        await([&] { return GetForegroundWindow() == hwnd && GetFocus() == hwnd && terminal.hasFocus(); },
              model, lifecycle, "keyboard shortcut target is not foreground");
    }
    std::string expected;
    for (int i = 0; i < rows.size(); ++i) {
        const auto item = rows.at(i).toObject();
        const auto& chord = chords[i];
        require(item.value("id").toString() == chord.id, "shortcut order changed");
        if (i >= 3) {
            drag(terminal, point(terminal, line, 0), point(terminal, line + 1, 0));
        }
        write_cf(hwnd, item.value("seed").toString().toStdU16String());
        require(terminal.hasFocus(), "shortcut target lost focus");
        if (shell) {
            termforge::qt::hosted_test::send_key(terminal, {{"id", chord.id}, {"qt_key", int(chord.key)},
                {"qt_modifiers", static_cast<int>(chord.mods.toInt())}, {"native_vk", chord.vk}, {"native_scan", chord.scan}});
        } else {
            QTest::keyClick(&terminal, chord.key, chord.mods);
        }
        expected += QByteArray::fromHex(item.value("received_hex").toString().toLatin1()).toStdString();
        if (i == 1 || i == 2) {
            await([&] { return terminal.paste_notice() == "Pasted" && read_input_file(input_path) == expected; },
                  model, lifecycle, "shortcut paste was not received");
        }
        require(read_cf(hwnd) == item.value("clipboard").toString().toStdU16String(),
                std::string(chord.id) + " clipboard differs from WindTerm");
        if (i >= 3) {
            require(terminal.last_copy().status == ClipboardWrite::Status::ok &&
                    find_row(terminal, source) == line, "shortcut altered the source");
        }
        QTest::keyClicks(&terminal, "|");
        expected += '|';
        await([&] { return read_input_file(input_path) == expected; }, model, lifecycle, "shortcut input differs");
        require(trace::input_bytes() == expected, std::string(chord.id) + " transport differs from WindTerm");
    }
    require(expected == "\x16|TF-INSERT|TF-SHIFT||||", "unexpected reference input");
    require(model.send(std::string(1, '\x03')), "shortcut child quit rejected");
    await([&] { return model.finished(); }, model, lifecycle, "shortcut child did not exit");
    require(model.natural_exit() && model.exit_code() == 37 && model.output_eof() && model.error().isEmpty() &&
            model.cleanup_verified() && model.active_processes_after() == 0 && read_input_file(input_path) == expected,
            "shortcut child input or cleanup differs");
    std::cout << "{\"scenario\":\"" << (shell ? "shell-shortcuts" : "terminal-shortcuts")
              << "\",\"native_input\":" << (shell ? "true" : "false") << ",\"child_received_hex\":\""
              << QByteArray::fromStdString(expected).toHex().constData()
              << "\",\"chords\":6,\"cf_verified\":true,\"transport_matches\":true,\"cleanup_verified\":true}\n";
}

void hosted_windows_paste(PasteFixture fixture, const QString& reference = {}) {
#ifdef Q_OS_WIN
    QElapsedTimer lifecycle; lifecycle.start();
    QTemporaryDir workspace;
    require(workspace.isValid(), "paste workspace unavailable");
    wchar_t executable[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, 32768);
    require(length && length < 32768, "paste executable unavailable");
    const QString input_path = workspace.path() + "/paste-input.bin";
    const bool shell = fixture == PasteFixture::shell_shortcuts;
    SessionModel model; QWidget window; TerminalWidget terminal(model, shell ? nullptr : &window);
    QWidget* top = terminal.window();
    top->resize(1200, 900); top->show(); terminal.setFocus();
    const std::wstring child = shell ? L"--shell-shortcut-child" : fixture == PasteFixture::shortcuts ? L"--shortcut-child" :
                               fixture == PasteFixture::bracketed ? L"--bracketed-paste-child" : L"--paste-child";
    require(model.start(executable, child + L" \"" + input_path.toStdWString() + L"\"",
                        workspace.path().toStdWString(), reference.isEmpty() ? nullptr : termforge::qt::tui_test::observe_input),
            "paste child did not start");
    await([&] { return termforge::project_line(model.screen().visible_lines()[0]).text.find("PASTE_READY") != std::string::npos; },
          model, lifecycle, "paste child prompt missing");
    require(terminal.hasFocus(), "paste terminal lost focus");
    const HWND hwnd = reinterpret_cast<HWND>(terminal.winId());
    require(hwnd != nullptr, "Windows QPA widget has no native HWND");
    if (shell || fixture == PasteFixture::shortcuts) {
        check_shortcuts(model, terminal, hwnd, input_path, reference, lifecycle, shell);
        return;
    }
    if (fixture == PasteFixture::bracketed) {
        check_bracketed_paste(model, terminal, hwnd, input_path, reference, lifecycle);
        return;
    }
    auto wait_notice = [&](const QString& text) {
        QElapsedTimer phase; phase.start();
        while (terminal.paste_notice() != text && phase.elapsed() < 5000) QTest::qWait(10);
        require(terminal.paste_notice() == text, "paste notice differs: " + terminal.paste_notice().toStdString());
    };
    auto wait_file = [&](const std::string& expected) {
        QElapsedTimer phase; phase.start();
        while (read_input_file(input_path) != expected && phase.elapsed() < 5000) QTest::qWait(10);
        require(read_input_file(input_path) == expected, "paste child bytes differ");
    };

    // Keyboard single-line, immediate.
    write_cf(hwnd, u"PST-中文 e\u0301");
    QTest::keyClick(&terminal, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    wait_file("PST-中文 e\xcc\x81");
    wait_notice(QStringLiteral("Pasted"));

    // Actual Paste menu, single line.
    write_cf(hwnd, u"PST-MENU");
    menu_paste(terminal);
    wait_file("PST-中文 e\xcc\x81PST-MENU");
    wait_notice(QStringLiteral("Pasted"));

    // Shift+Insert single line.
    write_cf(hwnd, u"PST-INSERT");
    QTest::keyClick(&terminal, Qt::Key_Insert, Qt::ShiftModifier);
    wait_file("PST-中文 e\xcc\x81PST-MENUPST-INSERT");
    wait_notice(QStringLiteral("Pasted"));

    // Multiline cancel/confirm runs only in the opt-in single hosted recovery
    // workflow (TERMFORGE_QT_HOSTED_MULTILINE=1); the default CI lane keeps the
    // historical single-line scope and the local fake-reader coverage.
    const std::string baseline = read_input_file(input_path);
    const bool multiline = qgetenv("TERMFORGE_QT_HOSTED_MULTILINE") == "1";
    if (multiline) {
        // Real Ctrl+Shift+V entry; the real dialog must reject and send nothing.
        write_cf(hwnd, u"L1\r\nL2");
        click_paste_dialog("Cancel", QMessageBox::RejectRole);
        QTest::keyClick(&terminal, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        wait_notice(QStringLiteral("Paste cancelled"));
        require(read_input_file(input_path) == baseline, "cancelled multiline paste sent bytes");
        // Real Paste menu entry; the real dialog accept must transfer CRLF
        // normalized to CR exactly once into the independent child.
        write_cf(hwnd, u"L1\r\nL2");
        click_paste_dialog("Paste", QMessageBox::AcceptRole);
        menu_paste(terminal);
        wait_file(baseline + "L1\rL2");
        wait_notice(QStringLiteral("Pasted"));
    }

    // A real owner-held clipboard fails cleanly; after release an explicit
    // second action succeeds with the intended CF text.
    const QString ready = workspace.path() + "/paste-hold-ready";
    const QString release = workspace.path() + "/paste-hold-release";
    write_cf(hwnd, u"PST-OWN");
    QProcess holder;
    holder.start(QString::fromWCharArray(executable), {"--clipboard-holder", ready, release});
    require(holder.waitForStarted(5000), "paste clipboard holder did not start");
    for (int i = 0; i < 100 && !QFile::exists(ready); ++i) QTest::qWait(20);
    require(QFile::exists(ready), "paste clipboard holder did not acquire CF");
    QTest::keyClick(&terminal, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    wait_notice(QStringLiteral("Paste failed: OpenClipboard: 5"));
    {
        QFile release_file(release);
        require(release_file.open(QIODevice::WriteOnly), "paste release file unavailable");
        release_file.write("release"); release_file.close();
    }
    require(holder.waitForFinished(5000), "paste clipboard holder did not release");
    write_cf(hwnd, u"PST-OWN");
    QTest::keyClick(&terminal, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    wait_file(baseline + (multiline ? "L1\rL2" : "") + "PST-OWN");

    require(model.send(std::string(1, '\x03')), "paste child quit rejected");
    await([&] { return model.finished(); }, model, lifecycle, "paste child did not exit");
    require(model.exit_code() == 37 && model.cleanup_verified(), "paste child cleanup was not verified");
    std::cout << "{\"schema\":\"termforge-qt-clipboard-paste-v1\",\"status\":\"passed\","
                 "\"keyboard_cf\":true,\"menu_cf\":true,\"shift_insert_cf\":true,"
                 "\"multiline_cancel\":" << (multiline ? "true" : "false")
              << ",\"multiline_confirm\":" << (multiline ? "true" : "false")
              << ",\"multiline_scope\":\"" << (multiline ? "hosted-real-cf" : "local-fake-reader-only") << "\","
                 "\"occupied_failure\":true,\"release_success\":true,"
                 "\"qpa\":\"windows\",\"product_default_owner_verified\":true}\n";
#else
    throw std::runtime_error("hosted Windows paste requires Windows");
#endif
}
void menu_copy(TerminalWidget& terminal) {
    QTimer::singleShot(0, [] {
        auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        require(popup != nullptr, "Copy context menu missing");
        const auto actions = popup->actions();
        require(!actions.empty() && actions.front()->text() == QStringLiteral("Copy"), "Copy action missing");
        QTest::mouseClick(popup, Qt::LeftButton, Qt::NoModifier, popup->actionGeometry(actions.front()).center());
    });
    QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(20, 20), terminal.mapToGlobal(QPoint(20, 20)));
    QApplication::sendEvent(&terminal, &event);
}

} // namespace

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#ifdef Q_OS_WIN
    if (argc == 4 && std::string_view(argv[1]) == "--clipboard-holder") return clipboard_holder(argv[2], argv[3]);
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--selection-child") {
        try { return selection_child(); } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 3; }
    }
    const std::string_view argument = argc == 3 ? std::string_view(argv[1]) : std::string_view{};
    if (argument == "--paste-child" || argument == "--bracketed-paste-child" ||
        argument == "--shortcut-child" || argument == "--shell-shortcut-child") {
        const auto fixture = argument == "--shell-shortcut-child" ? PasteFixture::shell_shortcuts :
                             argument == "--shortcut-child" ? PasteFixture::shortcuts :
                             argument == "--bracketed-paste-child" ? PasteFixture::bracketed : PasteFixture::plain;
        try { return paste_child(QString::fromLocal8Bit(argv[2]).toStdWString(), fixture); }
        catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 3; }
    }
    const std::string_view mode = argc == 2 ? std::string_view(argv[1]) : std::string_view{};
    const bool injected_owner = mode == "--hosted-copy";
    const bool windows_qpa = mode == "--hosted-windows-copy";
    const bool windows_paste = mode == "--hosted-windows-paste";
    const bool bracketed = argument == "--hosted-bracketed-paste";
    const bool shortcuts = argument == "--hosted-shortcuts" || argument == "--hosted-shell-shortcuts";
    if (!injected_owner && !windows_qpa && !windows_paste && !bracketed && !shortcuts) {
        std::cerr << "usage: qt_clipboard_system_test --hosted-copy|--hosted-windows-copy|--hosted-windows-paste|--hosted-bracketed-paste FILE|--hosted-shortcuts FILE|--hosted-shell-shortcuts FILE|--selection-child|--paste-child <file>|--clipboard-holder <ready> <release>\n";
        return 2;
    }
    if (!hosted()) {
        std::cout << "{\"schema\":\"termforge-qt-clipboard-system-v1\",\"status\":\"skipped\","
                     "\"reason\":\"not a disposable GitHub-hosted runner\",\"cf_verified\":false}\n";
        return 0;
    }
    char gate[3]{}; DWORD count = 0; BOOL owned = FALSE;
    if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), gate, sizeof(gate), &count, nullptr) ||
        count != sizeof(gate) || std::string_view(gate, count) != "GO\n" ||
        !IsProcessInJob(GetCurrentProcess(), nullptr, &owned) || !owned) {
        std::cerr << "hosted clipboard test requires its owned supervisor\n"; return 2;
    }
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    try {
        if (windows_paste || bracketed || shortcuts) {
            const auto fixture = argument == "--hosted-shell-shortcuts" ? PasteFixture::shell_shortcuts :
                                 shortcuts ? PasteFixture::shortcuts :
                                 bracketed ? PasteFixture::bracketed : PasteFixture::plain;
            hosted_windows_paste(fixture, windows_paste ? QString{} : QString::fromLocal8Bit(argv[2]));
            return 0;
        }
        QElapsedTimer lifecycle; lifecycle.start();
        QTemporaryDir workspace;
        require(workspace.isValid(), "workspace unavailable");
        wchar_t executable[32768]{};
        const DWORD length = GetModuleFileNameW(nullptr, executable, 32768);
        require(length && length < 32768, "executable path unavailable");
        SessionModel model; QWidget window; TerminalWidget terminal(model, &window);
        window.resize(1200, 900); window.show(); terminal.setFocus();
        require(model.start(executable, L"--selection-child", workspace.path().toStdWString()), "child did not start");
        await([&] { return find_row(terminal, "SEL>") >= 0; }, model, lifecycle, "child body missing");
        // The offscreen test needs an injected native owner because QWidget::winId
        // is not a Win32 HWND there. The Windows-QPA mode deliberately leaves the
        // default product writer and the widget's real native handle untouched.
        HWND hwnd = nullptr;
        if (injected_owner) {
            hwnd = create_native_owner();
            terminal.setClipboardWriterForTest(
                std::make_unique<termforge::qt::SystemClipboardWriter>(terminal, reinterpret_cast<quintptr>(hwnd)));
        } else {
            hwnd = reinterpret_cast<HWND>(terminal.winId());
            require(QGuiApplication::platformName() == QStringLiteral("windows") && IsWindow(hwnd),
                    "Windows QPA did not provide a native widget HWND");
        }
        // This CI runner may not expose a usable system clipboard at all. Record
        // that environment boundary explicitly instead of turning it into a
        // product copy failure or touching a personal clipboard.
        if (!OpenClipboard(hwnd)) {
            const DWORD error = GetLastError();
            require(model.send(std::string(1, 'q')), "quit rejected after clipboard preflight");
            await([&] { return model.finished(); }, model, lifecycle, "child did not exit after clipboard preflight");
            std::cout << "{\"schema\":\"termforge-qt-clipboard-system-v1\",\"status\":\"blocked\","
                         "\"reason\":\"OpenClipboard:" << error << "\",\"cf_verified\":false,"
                         "\"qpa\":\"" << (windows_qpa ? "windows" : "offscreen") << "\","
                         "\"offscreen_only\":" << (windows_qpa ? "false" : "true") << ","
                         "\"clipboard_owner\":\"" << (injected_owner ? "injected-hidden-win32-window" : "product-widget-native-hwnd") << "\"}\n";
            return 0;
        }
        CloseClipboard();

        // Locate the fixed Unicode/trailing-space hard line in history.
        int row = -1;
        for (int attempt = 0; attempt < 40 && (row = find_row(terminal, "COPY_UNICODE")) < 0; ++attempt)
            send_wheel(terminal, 120);
        require(row >= 0, "Unicode line not reachable through public history browsing");
        drag(terminal, point(terminal, row, 0), point(terminal, row + 1, 0));
        const std::u16string expected = QString::fromUtf8(
            "COPY_UNICODE:\xe4\xb8\xad\xe6\x96\x87 e\xcc\x81  \r\n").toStdU16String();

        // Keyboard entry.
        write_cf(hwnd, u"TF-COPY-SENTINEL");
        QTest::keyClick(&terminal, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        require(read_cf(hwnd) == expected, "Ctrl+Shift+C CF bytes differ");
        const auto kb_result = terminal.last_copy();
        require(kb_result.status == ClipboardWrite::Status::ok, "keyboard copy did not report success");
        write_cf(hwnd, u"TF-COPY-SENTINEL");
        QTest::keyClick(&terminal, Qt::Key_Insert, Qt::ControlModifier);
        require(read_cf(hwnd) == expected, "Ctrl+Insert history CF bytes differ");
        write_cf(hwnd, u"TF-COPY-SENTINEL");
        QTest::keyClick(&terminal, Qt::Key_Delete, Qt::ShiftModifier);
        require(read_cf(hwnd) == expected, "Shift+Delete history CF bytes differ");

        // Actual context-menu entry.
        write_cf(hwnd, u"TF-COPY-SENTINEL");
        menu_copy(terminal);
        require(read_cf(hwnd) == expected, "Copy menu CF bytes differ");

        // Empty selection must not overwrite the sentinel.
        QTest::mouseClick(&terminal, Qt::LeftButton, Qt::NoModifier, point(terminal, 0, 0));
        write_cf(hwnd, u"TF-COPY-SENTINEL");
        const auto empty = terminal.copy_to_clipboard();
        require(empty.status == ClipboardWrite::Status::empty && read_cf(hwnd) == u"TF-COPY-SENTINEL",
                "empty selection overwrote CF or reported success");
        QTest::keyClick(&terminal, Qt::Key_Insert, Qt::ControlModifier);
        QTest::keyClick(&terminal, Qt::Key_Delete, Qt::ShiftModifier);
        require(terminal.last_copy().status == ClipboardWrite::Status::empty && read_cf(hwnd) == u"TF-COPY-SENTINEL",
                "empty shortcut overwrote CF");

        // A dedicated holder process keeps a real CF owner; one retry is not unlimited.
        const QString ready = workspace.path() + "/hold-ready";
        const QString release = workspace.path() + "/hold-release";
        QProcess holder;
        holder.start(QString::fromWCharArray(executable), {"--clipboard-holder", ready, release});
        require(holder.waitForStarted(5000), "clipboard holder did not start");
        for (int i = 0; i < 100 && !QFile::exists(ready); ++i) QTest::qWait(20);
        require(QFile::exists(ready), "clipboard holder did not acquire CF");
        // Re-establish a selection before the occupied-copy attempt.
        for (int attempt = 0; attempt < 40 && (row = find_row(terminal, "COPY_UNICODE")) < 0; ++attempt)
            send_wheel(terminal, 120);
        require(row >= 0, "Unicode line not reachable after empty-selection test");
        drag(terminal, point(terminal, row, 0), point(terminal, row + 1, 0));
        const auto occupied = terminal.copy_to_clipboard();
        require(occupied.status == ClipboardWrite::Status::failure,
                "occupied CF did not produce an explicit failure");
        require(terminal.has_selection(), "occupied copy cleared the selection");
        { QFile release_file(release); require(release_file.open(QIODevice::WriteOnly), "release file unavailable"); release_file.write("release"); release_file.close(); }
        require(holder.waitForFinished(5000), "clipboard holder did not release");
        require(terminal.copy_to_clipboard().status == ClipboardWrite::Status::ok,
                "copy after explicit release did not succeed");
        require(read_cf(hwnd) == expected, "copy after release CF bytes differ");

        // Real eviction invalidates instead of writing a neighbouring range.
        write_cf(hwnd, u"TF-COPY-SENTINEL");
        require(model.send(std::string(1, 'a')), "eviction command rejected");
        await([&] { return screen_has_text(model.screen(), "SEL_EVICT"); },
              model, lifecycle, "eviction did not complete");
        const auto invalid = terminal.copy_to_clipboard();
        require(invalid.status == ClipboardWrite::Status::invalidated || invalid.status == ClipboardWrite::Status::empty,
                "evicted selection was not reported invalid");
        require(read_cf(hwnd) == u"TF-COPY-SENTINEL", "evicted selection overwrote CF");

        if (windows_qpa) {
            QTest::keyClick(&terminal, Qt::Key_End, Qt::ControlModifier | Qt::ShiftModifier);
            require(model.send(std::string(1, 'e')), "emoji fixture command rejected");
            const std::string marker = "TF06|\xf0\x9f\x99\x82|Z";
            int emoji_row = -1;
            await([&] {
                const int row_in_page = find_row(terminal, marker);
                emoji_row = row_in_page - static_cast<int>(terminal.painted_row_offset());
                return emoji_row >= 0;
            }, model, lifecycle, "emoji marker not visible");
            auto* native_window = terminal.windowHandle();
            require(native_window != nullptr, "emoji double click requires the terminal's native window");
            const std::u16string expected_emoji{0xd83d, 0xde42};
            const auto copy_half = [&](int column) {
                // Use the left edge of Z so clearing is independent of midpoint rounding.
                QPoint clear = point(terminal, emoji_row, 8);
                clear.rx() += 1 - terminal.cell_width() / 2;
                QTest::mouseClick(native_window, Qt::LeftButton, Qt::NoModifier, clear);
                require(!terminal.has_selection(), "single click did not clear the previous selection");
                write_cf(hwnd, u"TF-EMOJI-COPY-SENTINEL");
                QTest::mouseDClick(native_window, Qt::LeftButton, Qt::NoModifier, point(terminal, emoji_row, column));
                QTest::keyClick(&terminal, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
                return read_cf(hwnd) == expected_emoji;
            };
            const bool left = copy_half(5);
            const bool right = copy_half(6);
            require(left && right, std::string("wide emoji double-click CF_UNICODETEXT mismatch: left=")
                    + (left ? "exact" : "different") + ", right=" + (right ? "exact" : "different"));
        }

        require(model.send(std::string(1, 'q')), "quit rejected");
        await([&] { return model.finished(); }, model, lifecycle, "child did not exit");
        require(model.exit_code() == 37 && model.cleanup_verified(), "child cleanup was not verified");
        if (injected_owner) DestroyWindow(hwnd);
        std::cout << "{\"schema\":\"termforge-qt-clipboard-system-v1\",\"status\":\"passed\","
                     "\"keyboard_cf\":true,\"menu_cf\":true,\"empty_sentinel\":true,"
                     "\"occupied_failure\":true,\"release_success\":true,\"eviction_invalid\":true,"
                     "\"emoji_double_click_both_halves_cf\":" << (windows_qpa ? "true" : "null") << ","
                     "\"cf_verified\":true,\"qpa\":\"" << (windows_qpa ? "windows" : "offscreen") << "\","
                     "\"offscreen_only\":" << (windows_qpa ? "false" : "true") << ","
                     "\"clipboard_owner\":\"" << (injected_owner ? "injected-hidden-win32-window" : "product-widget-native-hwnd") << "\","
                     "\"product_default_owner_verified\":" << (windows_qpa ? "true" : "false") << "}\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Qt clipboard system: " << error.what() << '\n';
        return 1;
    }
}
