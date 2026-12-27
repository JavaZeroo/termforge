// Public Qt key events, fixed ConPTY, and an independent ReadConsoleW receiver.
#include "terminal_widget.hpp"
#include "session_tabs.hpp"
#include "hosted_key_input.hpp"
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QLineEdit>
#include <QMenu>
#include <QScopeGuard>
#include <QTabBar>
#include <QTest>
#include <QTimer>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <vector>

using termforge::qt::SessionModel;
using termforge::qt::TerminalWidget;

static void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
template<class Predicate>
static void await(Predicate predicate, const char* message) {
    QElapsedTimer timer; timer.start();
    while (!predicate() && timer.elapsed() < 5000) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QTest::qWait(5);
    }
    require(predicate(), message);
}
static bool has_text(const termforge::Screen& screen, std::string_view text) {
    for (const auto& row : screen.visible_lines()) {
        std::string line;
        for (const auto& cell : row) if (cell.width) line += cell.text;
        if (line.find(text) != std::string::npos) return true;
    }
    return false;
}
static bool text_event(QWidget& target, const QString& text) {
    QKeyEvent event(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, text);
    event.setAccepted(false);
    QApplication::sendEvent(&target, &event);
    return event.isAccepted();
}
static QByteArray received(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "receiver output is missing");
    return file.readAll();
}
static void finish(SessionModel& model) {
    // End the receiver protocol once all expected test actions have been sent.
    require(model.send(std::string(1, '\x04')), "receiver EOT was rejected");
    await([&] { return model.finished(); }, "receiver did not finish");
    require(model.natural_exit() && model.exit_code() == 0 && model.output_eof() &&
            model.cleanup_verified() && model.active_processes_after() == 0,
            "receiver did not exit naturally with verified Job cleanup");
}
static void focus(TerminalWidget& terminal) {
    terminal.show(); QApplication::setActiveWindow(terminal.window()); terminal.setFocus();
    QApplication::processEvents();
    require(terminal.hasFocus(), "key event target has no focus");
}
static QJsonObject unicode_text(const QString& receiver, const QString& directory) {
    const QString path = directory + QStringLiteral("/unicode.bin");
    SessionModel model;
    TerminalWidget terminal(model);
    focus(terminal);
    require(model.start(receiver.toStdWString(), (QStringLiteral("\"") + path + QLatin1Char('"')).toStdWString(),
                        directory.toStdWString()), "receiver could not start");
    await([&] { return has_text(model.screen(), "TF_KEY_READY"); }, "receiver did not become ready");
    text_event(terminal, QStringLiteral("L"));
    text_event(terminal, QString::fromUtf16(u"\u4e2d\u6587"));
    text_event(terminal, QString::fromUtf16(u"e\u0301\U0001f600"));
    text_event(terminal, QString(QChar(0xd83d)));
    text_event(terminal, QString(QChar(0xde00)));
    text_event(terminal, QString::fromUtf16(u"\U0001f469\u200d\U0001f4bb1\ufe0f\u20e3"));
    text_event(terminal, QString(QChar(0xdc00)));
    text_event(terminal, QString(QChar(0xd800)) + QLatin1Char('x'));
    text_event(terminal, QString(QChar(0xd800)) + QChar(0xd83d));
    text_event(terminal, QString(QChar(0xde00)));
    text_event(terminal, QString(QChar(0xd800)));
    QTest::keyClick(&terminal, Qt::Key_Return);
    text_event(terminal, QString(QChar(0xdc00)));
    text_event(terminal, QStringLiteral("R"));
    finish(model);
    const auto actual = received(path);
    // Literal UTF-8: Chinese, NFD, non-BMP whole/split, ZWJ/keycap, malformed,
    // and a pending half followed by Return and an orphan low surrogate.
    const auto expected = QByteArray::fromHex(
        "4ce4b8ade6968765cc81f09f9880f09f9880f09f91a9e2808df09f92bb31efb88fe283a3"
        "efbfbdefbfbd78efbfbdf09f9880efbfbd0defbfbd52");
    std::cerr << "unicode expected=" << expected.toHex().constData() << " actual="
              << actual.toHex().constData() << '\n';
    require(actual == expected, "Qt text did not reach the receiver as exact UTF-8");
    return {{"case", "unicode-text"}, {"received_hex", QString::fromLatin1(actual.toHex())},
            {"exit_code", static_cast<int>(model.exit_code())}, {"job_active", 0}};
}
static QJsonObject focus_and_packet_rejection(const QString& receiver, const QString& directory) {
    const QString path = directory + QStringLiteral("/focus-packet.bin");
    SessionModel model;
    TerminalWidget terminal(model);
    focus(terminal);
    require(model.start(receiver.toStdWString(), (QStringLiteral("\"") + path + QLatin1Char('"')).toStdWString(),
                        directory.toStdWString()), "focus receiver could not start");
    await([&] { return has_text(model.screen(), "TF_KEY_READY"); }, "focus receiver did not become ready");
    require(text_event(terminal, QStringLiteral("F")), "ASCII prefix was rejected");
    require(text_event(terminal, QString(QChar(0xd83d))), "pending high was rejected");
    QLineEdit other;
    other.show(); QApplication::setActiveWindow(&other); other.setFocus(); QApplication::processEvents();
    require(other.hasFocus() && !terminal.hasFocus(), "focus did not leave terminal");
    require(!text_event(terminal, QStringLiteral("LEAK")), "unfocused target accepted synthetic text");
    focus(terminal);
    require(text_event(terminal, QString(QChar(0xde00))), "orphan low after focus was rejected");
    require(text_event(terminal, QString(QChar(0xd83d))), "hide high was rejected");
    terminal.hide(); QApplication::processEvents();
    require(!text_event(terminal, QStringLiteral("HIDDEN")), "hidden target accepted text");
    focus(terminal);
    require(text_event(terminal, QString(QChar(0xde00))), "orphan low after hide was rejected");
    // Exactly 1024 encoded bytes are accepted as one packet.
    require(text_event(terminal, QString(1020, QLatin1Char('x')) + QString::fromUtf16(u"\U0001f600")),
            "exact packet limit was rejected");
    require(text_event(terminal, QString(QChar(0xd83d))), "overflow high was rejected");
    // The attempted completion plus 1021 ASCII bytes is 1025 bytes. On failure
    // the held high must survive, and none of that attempted packet may arrive.
    require(!text_event(terminal, QString(QChar(0xde00)) + QString(1021, QLatin1Char('z'))),
            "oversized packet was accepted");
    require(!model.error().isEmpty(), "input queue rejection has no visible model error");
    require(text_event(terminal, QString(QChar(0xde00))), "valid retry after packet rejection failed");
    require(text_event(terminal, QString(QChar(0))), "embedded NUL was rejected");
    require(text_event(terminal, QStringLiteral("R")), "ASCII suffix was rejected");
    finish(model);
    const auto expected = QByteArray::fromHex("46efbfbdefbfbd") + QByteArray(1020, 'x') +
        QByteArray::fromHex("f09f9880f09f98800052");
    const auto actual = received(path);
    require(actual == expected, "focus/reset or whole-packet rejection changed receiver bytes");
    require(!text_event(terminal, QString(QChar(0xd83d))), "finished target accepted pending high");
    return {{"case", "focus-hide-packet-rejection"}, {"received_bytes", actual.size()},
            {"received_sha256", QString::fromLatin1(QCryptographicHash::hash(actual, QCryptographicHash::Sha256).toHex())},
            {"exact_packet_bytes", 1024}, {"rejected_packet_bytes", 1025},
            {"exit_code", static_cast<int>(model.exit_code())}, {"job_active", 0}};
}
static QJsonObject normal_keys(const QString& receiver, const QString& directory) {
    const QString path = directory + QStringLiteral("/normal-keys.bin");
    SessionModel model;
    TerminalWidget terminal(model);
    focus(terminal);
    require(model.start(receiver.toStdWString(), (QStringLiteral("\"") + path + QLatin1Char('"')).toStdWString(),
                        directory.toStdWString()), "normal-key receiver could not start");
    await([&] { return has_text(model.screen(), "TF_KEY_READY"); }, "normal-key receiver did not become ready");
    // A prefix belongs only to the focused keyboard interaction. Neither
    // hiding a tab nor switching to the IME may consume the next text key.
    QTest::keyClick(&terminal, Qt::Key_T, Qt::ControlModifier);
    terminal.hide(); QApplication::processEvents(); focus(terminal);
    QTest::keyClicks(&terminal, QStringLiteral("A"));
    QTest::keyClick(&terminal, Qt::Key_T, Qt::ControlModifier);
    QInputMethodEvent composing(QStringLiteral("ni"), {});
    QApplication::sendEvent(&terminal, &composing);
    QInputMethodEvent cancelled;
    QApplication::sendEvent(&terminal, &cancelled);
    QTest::keyClicks(&terminal, QStringLiteral("b9"));
    for (int key : {Qt::Key_Return, Qt::Key_Tab, Qt::Key_Backspace}) QTest::keyClick(&terminal, static_cast<Qt::Key>(key));
    QTest::keyClick(&terminal, Qt::Key_C, Qt::ControlModifier);
    for (int key : {Qt::Key_Up, Qt::Key_Down, Qt::Key_Right, Qt::Key_Left})
        QTest::keyClick(&terminal, static_cast<Qt::Key>(key));
    QKeyEvent unsupported(QEvent::KeyPress, Qt::Key_D, Qt::ControlModifier | Qt::AltModifier, QString(QChar(4)));
    unsupported.setAccepted(false); QApplication::sendEvent(&terminal, &unsupported);
    require(!unsupported.isAccepted(), "Ctrl+Alt+D produced a Ctrl-only action");
    finish(model);
    const auto actual = received(path);
    require(actual == QByteArray::fromHex("4162390d097f031b5b411b5b421b5b431b5b44"),
            "existing normal-mode key bytes changed");
    return {{"case", "normal-keys"}, {"received_hex", QString::fromLatin1(actual.toHex())},
            {"exit_code", 0}, {"job_active", 0}};
}
static std::mutex cursor_trace_mutex;
static std::string cursor_writes;
static void trace_cursor_write(const void*, bool written, std::string_view bytes, bool accepted) {
    if (written && accepted) {
        std::lock_guard lock(cursor_trace_mutex);
        cursor_writes.append(bytes);
    }
}

static QJsonObject cursor_modes(const QString& receiver, const QString& directory, const QString& reference, bool control_letters = false) {
    const QString path = directory + QStringLiteral("/cursor-modes.bin");
    SessionModel model;
    TerminalWidget terminal(model);
    focus(terminal);
    const auto option = control_letters ? QStringLiteral("--control-letters") : QStringLiteral("--cursor-modes");
    const auto args = option + QStringLiteral(" \"") + path + QLatin1Char('"');
    require(model.start(receiver.toStdWString(), args.toStdWString(), directory.toStdWString(), trace_cursor_write),
            "cursor-mode receiver could not start");
    const struct { const char* marker; bool application; } stages[]{
        {"TF_CURSOR_DEFAULT", false}, {"TF_CURSOR_APP", true}, {"TF_CURSOR_RESET", false}
    };
    for (const auto& stage : stages) {
        await([&] { return has_text(model.screen(), stage.marker); }, "missing cursor-mode stage");
        require(model.application_cursor_keys() == stage.application, "cursor mode at child marker differs");
        if (control_letters) {
            for (const char key : std::string_view("ABCDEFGHIJKMNOPQRSUWXYZ")) {
                const QString text = stage.application ? QString() : QString(QChar(key - 'A' + 1));
                QKeyEvent press(QEvent::KeyPress, key, Qt::ControlModifier, text);
                QApplication::sendEvent(&terminal, &press);
                QTest::keyClicks(&terminal, QStringLiteral("."));
            }
        } else {
            for (auto key : {Qt::Key_Up, Qt::Key_Down, Qt::Key_Right, Qt::Key_Left, Qt::Key_Home, Qt::Key_End})
                QTest::keyClick(&terminal, key);
        }
        QTest::keyClicks(&terminal, QStringLiteral("|"));
    }
    finish(model);
    const QByteArray normal = QByteArray::fromHex("1b5b411b5b421b5b431b5b441b5b481b5b467c");
    const QByteArray application = QByteArray::fromHex("1b4f411b4f421b4f431b4f441b4f481b4f467c");
    const auto controls = QByteArray::fromHex(
        "012e022e032e042e052e062e072e082e092e0a2e0b2e0d2e0e2e0f2e102e112e122e132e152e172e182e192e1a2e7c");
    const auto expected = control_letters ? controls.repeated(3) : normal + application + normal;
    const auto actual = received(path);
    std::lock_guard lock(cursor_trace_mutex);
    const auto written = QByteArray::fromStdString(cursor_writes);
    std::cerr << "cursor modes written=" << written.toHex().constData()
              << " child=" << actual.toHex().constData() << '\n';
    require(written == expected + '\x04', "cursor-mode transport bytes differ");
    require(actual == expected, "cursor-mode child bytes differ");
    if (!reference.isEmpty()) {
        const auto original = QJsonDocument::fromJson(received(reference)).object();
        require(original.value("received_hex").toString() == QString::fromLatin1(actual.toHex()),
                "cursor-mode child bytes differ from the recorded WindTerm peer");
    }
    return {{"case", control_letters ? "control-letters" : "application-cursor-keys"}, {"received_hex", QString::fromLatin1(actual.toHex())},
            {"windterm_reference_checked", !reference.isEmpty()}, {"exit_code", 0}, {"job_active", 0}};
}

static QJsonObject navigation_keys(const QString& receiver, const QString& directory) {
    const QString path = directory + QStringLiteral("/navigation-keys.bin");
    SessionModel model;
    TerminalWidget terminal(model);
    focus(terminal);
    require(model.start(receiver.toStdWString(), (QStringLiteral("\"") + path + QLatin1Char('"')).toStdWString(),
                        directory.toStdWString()), "navigation receiver could not start");
    await([&] { return has_text(model.screen(), "TF_KEY_READY"); }, "navigation receiver did not become ready");
    for (int key : {Qt::Key_Home, Qt::Key_End, Qt::Key_Insert, Qt::Key_Delete, Qt::Key_PageUp, Qt::Key_PageDown})
        QTest::keyClick(&terminal, static_cast<Qt::Key>(key));
    // Qt can report a shifted Tab as either Tab or Backtab. Both must stay
    // on the focused session, including when other widgets can accept focus.
    for (const int key : {Qt::Key_Tab, Qt::Key_Backtab}) {
        QKeyEvent reverse(QEvent::KeyPress, key, Qt::ShiftModifier, QStringLiteral("\t"));
        reverse.setAccepted(false);
        QApplication::sendEvent(&terminal, &reverse);
        require(reverse.isAccepted() && terminal.hasFocus(), "Shift+Tab became focus traversal");
    }
    for (const int key : {Qt::Key_Home, Qt::Key_PageDown, Qt::Key_Insert, Qt::Key_Backspace, Qt::Key_F1}) {
        QKeyEvent mixed(QEvent::KeyPress, key, Qt::ControlModifier | Qt::AltModifier);
        mixed.setAccepted(false);
        QApplication::sendEvent(&terminal, &mixed);
        require(!mixed.isAccepted(), "an unobserved Ctrl+Alt chord leaked a single-modifier action");
    }
    // Disable the system reader for the local Shift+Insert check.
    terminal.setClipboardReaderForTest(nullptr);
    QKeyEvent paste_shortcut(QEvent::KeyPress, Qt::Key_Insert, Qt::ShiftModifier);
    paste_shortcut.setAccepted(false); QApplication::sendEvent(&terminal, &paste_shortcut);
    require(paste_shortcut.isAccepted(), "paste shortcut fell through as terminal input");
    // Navigation ends a pending UTF-16 unit without coupling the next character
    // to it. Verify at the independent receiver, not through the encoder itself.
    require(text_event(terminal, QString(QChar(0xd83d))), "navigation pending high was rejected");
    QTest::keyClick(&terminal, Qt::Key_Home);
    require(text_event(terminal, QString(QChar(0xde00))), "navigation orphan low was rejected");
    finish(model);
    const auto actual = received(path);
    const auto expected = QByteArray::fromHex(
        "1b5b481b5b461b5b327e1b5b337e1b5b357e1b5b367e1b5b5a1b5b5aefbfbd1b5b48efbfbd");
    std::cerr << "navigation expected=" << expected.toHex().constData() << " actual="
              << actual.toHex().constData() << '\n';
    require(actual == expected, "Qt navigation keys did not reach the receiver as exact bytes");
    return {{"case", "navigation-keys"}, {"received_hex", QString::fromLatin1(actual.toHex())},
            {"shift_insert_local", true}, {"backtab_kept_focus", true}, {"exit_code", 0}, {"job_active", 0}};
}

static void focus_keys(TerminalWidget& terminal, bool physical) {
    focus(terminal);
    if (physical) {
        require(qgetenv("GITHUB_ACTIONS") == "true" && qgetenv("RUNNER_ENVIRONMENT") == "github-hosted" &&
                QGuiApplication::platformName() == "windows", "native input requires a hosted Windows desktop");
        const auto hwnd = reinterpret_cast<HWND>(terminal.winId());
        terminal.activateWindow();
        SetForegroundWindow(hwnd);
        terminal.setFocus();
        await([&] { return GetForegroundWindow() == hwnd && GetFocus() == hwnd && terminal.hasFocus(); },
              "hosted Windows terminal did not acquire foreground keyboard focus");
    }
}

static void send_reference_key(TerminalWidget& terminal, const QJsonObject& sample, bool physical) {
    const auto key = sample.value("qt_key").toInt(-1), mods = sample.value("qt_modifiers").toInt(-1);
    require(key > 0 && mods >= 0 && sample.value("text").isString(), "missing reference key event");
    if (physical) {
        termforge::qt::hosted_test::send_key(terminal, sample);
    } else {
        QKeyEvent press(QEvent::KeyPress, key, Qt::KeyboardModifiers::fromInt(mods),
                        sample.value("native_scan").toInt(), sample.value("native_vk").toInt(),
                        sample.value("native_modifiers").toInt(), sample.value("text").toString());
        QApplication::sendEvent(&terminal, &press);
    }
}

static void keyboard_context_menu(TerminalWidget& terminal, bool physical) {
    // Observe the actual popup inside its nested event loop. A second,
    // native system-menu loop could otherwise hide a lost first command.
    QTimer watch;
    QElapsedTimer deadline;
    deadline.start();
    bool expected = false, escape_sent = false, unexpected_modal = false;
    std::exception_ptr error;
    const auto native_menu = [] {
        GUITHREADINFO info{};
        info.cbSize = sizeof(info);
        return !GetGUIThreadInfo(GetCurrentThreadId(), &info) ||
               (info.flags & (GUI_INMENUMODE | GUI_SYSTEMMENUMODE | GUI_POPUPMENUMODE));
    };
    QObject::connect(&watch, &QTimer::timeout, &terminal, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if ((physical && native_menu()) || deadline.elapsed() >= 3000) {
            unexpected_modal = true;
            if (menu) menu->close();
            if (physical) PostMessageW(reinterpret_cast<HWND>(terminal.winId()), WM_CANCELMODE, 0, 0);
            return;
        }
        if (!menu || !menu->isVisible() || escape_sent) return;
        const auto actions = menu->actions();
        expected = menu->parentWidget() == &terminal && actions.size() == 7 &&
            actions[0]->text() == "Copy" && !actions[0]->isEnabled() &&
            actions[1]->text() == "Paste" && actions[1]->isEnabled() &&
            actions[2]->isSeparator() && actions[3]->text() == "&Find...\tCtrl+Shift+F" && actions[3]->isEnabled() &&
            actions[4]->isSeparator() && actions[5]->text() == "Zoom In" && actions[5]->isEnabled() &&
            actions[6]->text() == "Zoom Out" && actions[6]->isEnabled();
        try {
            escape_sent = true;
            if (physical) termforge::qt::hosted_test::send_scan(terminal, Qt::NoModifier, 0x01, menu);
            else QTest::keyClick(menu, Qt::Key_Escape);
        } catch (...) {
            error = std::current_exception();
            menu->close();
        }
    });
    watch.start(50);
    if (physical) termforge::qt::hosted_test::send_scan(terminal, Qt::ShiftModifier, 0x44);
    else QTest::keyClick(&terminal, Qt::Key_F10, Qt::ShiftModifier);
    await([&] { return error || unexpected_modal ||
                    (escape_sent && !QApplication::activePopupWidget() && terminal.hasFocus()); },
          "Shift+F10 failed to open and return from the terminal menu");
    watch.stop();
    if (error) std::rethrow_exception(error);
    require(!unexpected_modal && (!physical || !native_menu()), "unexpected Windows menu or stalled Escape");
    require(expected && escape_sent, "unexpected keyboard menu or failed Escape");
}

enum class ScrollbarTiming { automatic, panel_open, panel_closed };

static QJsonObject shell_chords(const QString& receiver, const QString& directory, const QJsonObject& record,
                                const QJsonObject& sequence, bool physical,
                                ScrollbarTiming scrollbar = ScrollbarTiming::automatic) {
    const auto id = sequence.value("id").toString();
    const auto keys = sequence.value("keys").toArray();
    const auto events = record.value("events").toObject();
    const bool find = id == "find";
    const auto positions = sequence.value("anchor_offsets_before_and_after").toArray();
    require((id == "prefix" && keys.size() == 17) || (id == "empty" && keys.size() == 5) ||
            (find && keys.size() == 7 && positions.size() == 6), "incomplete shell chord sequence");
    const bool delayed_scrollbar = scrollbar != ScrollbarTiming::automatic;
    require(!delayed_scrollbar || (find && !physical), "invalid delayed scrollbar case");
    // Force the same resize that is normally triggered by the first line
    // of history, but hold it until the first match is selected.
    if (delayed_scrollbar) TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    const auto restore = qScopeGuard([&] {
        if (delayed_scrollbar) TerminalWidget::setHistoryScrollbarEnabledForTest(true);
    });
    const auto name = scrollbar == ScrollbarTiming::panel_open ? QStringLiteral("find-open-resize")
                    : delayed_scrollbar ? QStringLiteral("find-resize") : id;
    const QString path = directory + QLatin1Char('/') + name + QStringLiteral(".bin");
    size_t trace_start;
    { std::lock_guard lock(cursor_trace_mutex); trace_start = cursor_writes.size(); }
    SessionModel model;
    TerminalWidget terminal(model);
    focus_keys(terminal, physical);
    const auto args = QStringLiteral("--shell-chords \"") + path + QLatin1Char('"');
    require(model.start(receiver.toStdWString(), args.toStdWString(), directory.toStdWString(), trace_cursor_write),
            "shell chord receiver could not start");
    await([&] { return has_text(model.screen(), "TF_KEY_READY"); }, "shell chord fixture not ready");
    const auto show_scrollbar = [&] {
        const auto& screen = model.screen();
        const auto initial = screen.width();
        require(screen.retained_size() == 82 && model.uses_host_resize_maps(),
                "expected a complete history page before host resize");
        TerminalWidget::setHistoryScrollbarEnabledForTest(true);
        terminal.refresh_session();
        await([&] { return screen.width() < initial && !model.resize_state().pending; },
              "delayed history scrollbar did not shrink the grid");
    };
    for (int i = 0; i < keys.size(); ++i) {
        const auto key = keys.at(i).toString();
        if (id == "empty" && i == 3) keyboard_context_menu(terminal, physical);
        if (scrollbar == ScrollbarTiming::panel_closed && i == 1) {
            const auto original = terminal.selection_range_for_test();
            show_scrollbar();
            const auto current = terminal.selection_range_for_test();
            require(original && current && original->begin.line_id == current->begin.line_id &&
                    original->begin.column == current->begin.column && terminal.copy_selection().text == "needle",
                    "the scrollbar resize lost the selected hit before the next key");
        }
        if (find && !physical && i == 5) {
            // Start a further scan immediately before the first ordinary key.
            // A queued timer must not later reveal a stale hit over live input.
            terminal.set_find_timer_interval_for_test(10000);
            send_reference_key(terminal, events.value("alt3").toObject(), false);
            require(terminal.find_search_status_for_test() == termforge::SearchStatus::running,
                    "did not start pending navigation");
        }
        send_reference_key(terminal, events.value(key).toObject(), physical);
        if (find && !physical && i == 5)
            require(terminal.find_search_status_for_test() == termforge::SearchStatus::closed,
                    "typing did not stop pending navigation");
        if (find && !i) {
            // Follow the original key sequence. Its offsets include one LF
            // per 33-byte row. The terminal stores source ids and cells.
            QTest::keyClick(&terminal, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
            auto* query = terminal.findChild<QLineEdit*>(QStringLiteral("findQuery"));
            require(query && query->hasFocus(), "Find did not receive focus");
            await([&] { return !model.resize_state().pending; }, "Find grid did not settle");
            QTest::keyClicks(query, QStringLiteral("needle"));
            await([&] { return terminal.find_search_status_for_test() == termforge::SearchStatus::complete; },
                  "Find did not complete");
            require(terminal.find_match_count_for_test() == 80, "history fixture lost a match");
            require(terminal.find_current_index_for_test() == 79, "Find did not begin at the last record");
            QTest::keyClick(query, Qt::Key_Return);
            require(terminal.find_current_index_for_test() == 78 && terminal.find_current_range_for_test(),
                    "Find did not reach the reference position before Escape");
            if (scrollbar == ScrollbarTiming::panel_open) {
                const auto original = *terminal.find_current_range_for_test();
                show_scrollbar();
                await([&] { return terminal.find_search_status_for_test() == termforge::SearchStatus::complete; },
                      "Find did not finish auditing the resized grid");
                const auto current = terminal.find_current_range_for_test();
                const termforge::TextDocument document(model.screen());
                require(current && original.begin.line_id == current->begin.line_id &&
                        original.begin.column == current->begin.column && document.valid(current->begin) &&
                        document.valid(current->end) && terminal.find_current_index_for_test() == 78,
                        "the scrollbar resize left an expired or unrelated Find anchor");
                QTest::keyClick(query, Qt::Key_F3);
                require(terminal.find_current_index_for_test() == 79, "F3 stalled after the grid audit");
                QTest::keyClick(query, Qt::Key_F3, Qt::ShiftModifier);
                require(terminal.find_current_index_for_test() == 78, "reverse navigation lost the resized hit");
            }
            QTest::keyClick(query, Qt::Key_Escape);
            require(terminal.has_selection(), "closing Find lost the reference hit");
        }
        if (find && i < positions.size()) {
            await([&] { return terminal.find_search_status_for_test() == termforge::SearchStatus::closed; },
                  "closed Find did not finish navigation");
            const auto range = terminal.selection_range_for_test();
            const auto copy = terminal.copy_selection();
            if (!range || copy.text != "needle") {
                std::cerr << "Find phase=" << i << " selection=" << range.has_value()
                          << " copy_status=" << static_cast<int>(copy.status) << " size=" << copy.text.size()
                          << " grid=" << model.screen().width() << "x" << model.screen().height()
                          << " rows=" << model.screen().retained_size() << '\n';
                throw std::runtime_error("Find did not retain a copyable hit");
            }
            const auto row = termforge::TextDocument(model.screen()).index_of(range->begin.line_id);
            const auto expected = static_cast<size_t>(positions.at(i).toInt(-1));
            if (!row || *row * 34 + range->begin.column != expected) {
                std::cerr << "Find phase=" << i << " row=" << (row ? static_cast<int>(*row) : -1)
                          << " column=" << range->begin.column << " expected_offset=" << expected
                          << " grid=" << model.screen().width() << "x" << model.screen().height()
                          << " rows=" << model.screen().retained_size()
                          << " transport=" << model.transport_consumed() << '\n';
                throw std::runtime_error("closed Find position differs from the Shell reference");
            }
        }
        require(terminal.hasFocus() && !terminal.find_visible_for_test(), "shortcut redirected subsequent input");
    }
    if (find && !physical) {
        // The two requests must share the bounded scan and advance twice.
        terminal.set_find_timer_interval_for_test(10000);
        for (int n = 0; n < 2; ++n)
            send_reference_key(terminal, events.value("alt3").toObject(), false);
        for (int n = 0; n < 10 && terminal.find_search_status_for_test() == termforge::SearchStatus::running; ++n)
            terminal.step_find_once_for_test();
        const auto selected = terminal.selection_range_for_test();
        require(terminal.find_search_status_for_test() == termforge::SearchStatus::closed && selected &&
                selected->begin.column == 21 &&
                termforge::TextDocument(model.screen()).index_of(selected->begin.line_id) == 0,
                "fast repeated navigation lost a step");
        send_reference_key(terminal, events.value("back").toObject(), false);
        QTest::keyClick(&terminal, Qt::Key_End, Qt::ControlModifier | Qt::ShiftModifier);
        require(terminal.find_search_status_for_test() == termforge::SearchStatus::closed,
                "returning to the live page did not stop pending navigation");
        send_reference_key(terminal, events.value("back").toObject(), false);
        terminal.hide(); QApplication::processEvents();
        require(terminal.find_search_status_for_test() == termforge::SearchStatus::closed,
                "pending Find navigation survived a hidden tab");
    }
    finish(model);
    const auto expected = QByteArray::fromHex(sequence.value("received_hex").toString().toLatin1());
    const auto child = received(path);
    std::lock_guard lock(cursor_trace_mutex);
    require(QByteArray::fromStdString(cursor_writes.substr(trace_start)) == expected + '\x04' && child == expected,
            "Shell prefix or Find leaked to the child or swallowed the following key");
    return {{"case", name}, {"physical_windows_keys", physical}, {"received_hex", QString::fromLatin1(child.toHex())},
            {"shift_f10_and_escape", id == "empty"},
            {"exit_code", 0}, {"job_active", 0}};
}

static QJsonObject modified_keys(const QString& receiver, const QString& directory, const QJsonObject& record,
                                 const QString& filename, bool physical) {
    const auto cases = record.value("cases").toArray(), stages = record.value("stages").toArray();
    const bool default_only = stages.size() == 1;
    // The US punctuation profile also contains a literal period. A different
    // delimiter keeps a missing or wrongly routed period attributable to its key.
    const char fence = record.value("schema").toString() == QStringLiteral("termforge-r30-us-alt-oem-v1") ? '!' : '.';
    require(!cases.isEmpty() && (default_only || stages.size() == 3) &&
            stages.at(0).toObject().value("id").toString() == QStringLiteral("default"), "invalid modified-key reference");
    const QString path = directory + QLatin1Char('/') + filename;
    size_t trace_start;
    { std::lock_guard lock(cursor_trace_mutex); trace_start = cursor_writes.size(); }
    SessionModel model;
    TerminalWidget terminal(model);
    focus_keys(terminal, physical);
    const auto command = default_only ? QStringLiteral("--alt-profile") : QStringLiteral("--modified-keys");
    const auto args = command + QStringLiteral(" \"") + path + QLatin1Char('"');
    require(model.start(receiver.toStdWString(), args.toStdWString(), directory.toStdWString(), trace_cursor_write),
            "modified-key receiver could not start");
    constexpr const char* markers[]{"TF_CURSOR_DEFAULT", "TF_CURSOR_APP", "TF_CURSOR_RESET"};
    QByteArray expected;
    for (int stage = 0; stage < stages.size(); ++stage) {
        await([&] { return has_text(model.screen(), markers[stage]); }, "modified-key stage did not become ready");
        require(model.application_cursor_keys() == (stage == 1), "child DECCKM request did not reach Qt");
        const auto oracle = stages.at(stage).toObject().value("received_hex").toArray();
        require(oracle.size() == cases.size(), "missing modified-key observations");
        for (int i = 0; i < cases.size(); ++i) {
            const auto sample = cases.at(i).toObject();
            const int key = sample.value("qt_key").toInt(-1), mods = sample.value("qt_modifiers").toInt(-1);
            require(oracle.at(i).isString(), "missing peer bytes");
            send_reference_key(terminal, sample, physical);
            if (key == Qt::Key_F && Qt::KeyboardModifiers::fromInt(mods) == (Qt::ControlModifier | Qt::ShiftModifier)) {
                auto* query = terminal.findChild<QLineEdit*>(QStringLiteral("findQuery"));
                require(terminal.find_visible_for_test() && query && query->hasFocus(), "Find shortcut lost local focus");
                QTest::keyClick(query, Qt::Key_Escape);
                require(terminal.hasFocus() && !terminal.find_visible_for_test(), "Find did not return focus");
            }
            QTest::keyClicks(&terminal, QString(QLatin1Char(fence)));
            expected += QByteArray::fromHex(oracle.at(i).toString().toLatin1()) + fence;
        }
        QTest::keyClicks(&terminal, QStringLiteral("|"));
        expected += '|';
    }
    finish(model);
    const auto child = received(path);
    std::lock_guard lock(cursor_trace_mutex);
    const auto written = QByteArray::fromStdString(cursor_writes.substr(trace_start));
    std::cerr << "modified keys expected=" << expected.toHex().constData()
              << " written=" << written.toHex().constData() << " child=" << child.toHex().constData() << '\n';
    require(written == expected + '\x04' && child == expected,
            "modified-key bytes differ between the WindTerm peer, Qt writes and ReadConsoleW");
    return {{"case", "modified-keys"}, {"physical_windows_keys", physical}, {"stages", stages.size()}, {"keys_per_stage", cases.size()},
            {"received_hex", QString::fromLatin1(child.toHex())}, {"exit_code", 0}, {"job_active", 0}};
}
static QJsonObject tab_and_close_isolation(const QString& receiver, const QString& directory) {
    const auto argument = [&](const QString& name) {
        return (QStringLiteral("\"") + directory + QLatin1Char('/') + name + QLatin1Char('"')).toStdWString();
    };
    termforge::qt::SessionTabs window(receiver.toStdWString(), argument(QStringLiteral("tab-a.bin")), directory.toStdWString());
    window.show(); QApplication::setActiveWindow(&window); QApplication::processEvents();
    auto* first = window.current_session();
    require(first != nullptr, "first receiver tab is missing");
    await([&] { return has_text(first->model().screen(), "TF_KEY_READY"); }, "first receiver tab did not become ready");
    require(text_event(first->terminal(), QStringLiteral("A")), "first tab prefix was rejected");
    require(text_event(first->terminal(), QString(QChar(0xd83d))), "first tab pending high was rejected");
    auto* second = window.new_session(receiver.toStdWString(), argument(QStringLiteral("tab-b.bin")), directory.toStdWString());
    require(second && second != first, "second independent receiver tab is missing");
    await([&] { return has_text(second->model().screen(), "TF_KEY_READY"); }, "second receiver tab did not become ready");
    require(!text_event(first->terminal(), QStringLiteral("WRONG")), "hidden tab accepted text");
    require(text_event(second->terminal(), QString(QChar(0xde00)) + QLatin1Char('B')), "second tab low was rejected");
    require(text_event(second->terminal(), QString(QChar(0xd83d))), "second tab pending high was rejected");
    auto* bar = window.findChild<QTabBar*>();
    require(bar && bar->count() == 2, "receiver tab bar is missing");
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, bar->tabRect(0).center());
    QApplication::processEvents();
    require(first->terminal().hasFocus(), "tab switch lost receiver focus");
    require(text_event(first->terminal(), QString(QChar(0xde00)) + QLatin1Char('C')), "first tab low was rejected");
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, bar->tabRect(1).center());
    QApplication::processEvents();
    require(text_event(second->terminal(), QString(QChar(0xde00)) + QLatin1Char('D')), "second tab return low was rejected");
    finish(second->model());
    require(received(directory + QStringLiteral("/tab-b.bin")) == QByteArray::fromHex("efbfbd42efbfbd44"),
            "second tab received another target's pending surrogate or text");
    // Closing a third target with a pending half cannot commit into its peer.
    auto* closing = window.new_session(receiver.toStdWString(), argument(QStringLiteral("tab-close.bin")), directory.toStdWString());
    await([&] { return has_text(closing->model().screen(), "TF_KEY_READY"); }, "closing receiver tab did not become ready");
    require(text_event(closing->terminal(), QString(QChar(0xd83d))), "closing tab high was rejected");
    closing->terminal().close();
    require(!text_event(closing->terminal(), QString(QChar(0xde00))), "closed target accepted text");
    await([&] { return closing->model().finished(); }, "closed receiver did not finish");
    require(closing->model().cleanup_verified() && closing->model().active_processes_after() == 0 &&
            !closing->model().natural_exit(), "closed receiver cleanup was not verified cancellation");
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, bar->tabRect(0).center());
    QApplication::processEvents();
    require(text_event(first->terminal(), QString(QChar(0xde00)) + QLatin1Char('E')), "surviving receiver stopped accepting text");
    finish(first->model());
    const auto first_bytes = received(directory + QStringLiteral("/tab-a.bin"));
    require(first_bytes == QByteArray::fromHex("41efbfbd43efbfbd45"), "first receiver bytes leaked across tab boundaries");
    window.close();
    return {{"case", "tab-close-isolation"}, {"first_hex", QString::fromLatin1(first_bytes.toHex())},
            {"second_hex", "efbfbd42efbfbd44"}, {"natural_receivers", 2},
            {"cancelled_receiver", 1}, {"job_active", 0}};
}
static QJsonObject unavailable_targets(const QString& receiver, const QString& directory) {
    const QString path = directory + QStringLiteral("/late-start.bin");
    SessionModel model;
    TerminalWidget terminal(model);
    focus(terminal);
    require(!text_event(terminal, QString(QChar(0xd83d))) && !model.error().isEmpty(),
            "unstarted target accepted text or hid its rejection");
    require(model.start(receiver.toStdWString(), (QStringLiteral("\"") + path + QLatin1Char('"')).toStdWString(),
                        directory.toStdWString()), "late-start receiver could not start");
    await([&] { return has_text(model.screen(), "TF_KEY_READY"); }, "late-start receiver did not become ready");
    require(text_event(terminal, QString(QChar(0xde00)) + QLatin1Char('R')), "valid target failed after unavailable rejection");
    finish(model);
    require(received(path) == QByteArray::fromHex("efbfbd52"), "unavailable target polluted later encoder state");
    require(!text_event(terminal, QStringLiteral("AFTER")), "ended target accepted text");
    SessionModel failed;
    TerminalWidget error_terminal(failed);
    focus(error_terminal);
    require(!failed.start((directory + QStringLiteral("/missing-receiver.exe")).toStdWString(), L""),
            "missing receiver unexpectedly started");
    await([&] { return failed.finished(); }, "failed target cleanup did not finish");
    require(!text_event(error_terminal, QString(QChar(0xd83d))) && !failed.error().isEmpty() &&
            failed.cleanup_verified() && failed.active_processes_after() == 0,
            "failed target accepted text or lost its error/cleanup");
    return {{"case", "unavailable-targets"}, {"received_hex", "efbfbd52"},
            {"unstarted_rejected", true}, {"ended_rejected", true}, {"failed_rejected", true}, {"job_active", 0}};
}
int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    char gate[3]{}; DWORD count = 0; BOOL owned = FALSE;
    if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), gate, sizeof(gate), &count, nullptr) ||
        count != sizeof(gate) || std::string_view(gate, count) != "GO\n" ||
        !IsProcessInJob(GetCurrentProcess(), nullptr, &owned) || !owned) {
        std::cerr << "Qt Unicode test requires its owned Job supervisor\n"; return 2;
    }
    qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& message) {
        std::cerr << message.toStdString() << '\n' << std::flush;
    });
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    try {
        const auto args = app.arguments();
        QString reference;
        if (args.size() != 1) {
            require(args.size() == 3 && (args[1] == "--cursor-reference" || args[1] == "--control-reference" ||
                    args[1] == "--modified-key-reference" || args[1] == "--hosted-modified-keys") && !args[2].isEmpty(),
                    "expected a cursor, control-letter or modified-key reference file");
            reference = args[2];
        }
        const auto artifacts = qEnvironmentVariable("TERMFORGE_TEST_ARTIFACTS");
        if (!artifacts.isEmpty()) require(QDir().mkpath(artifacts), "artifact directory could not be created");
        QTemporaryDir workspace(artifacts.isEmpty() ? QString() : artifacts + QStringLiteral("/qt-unicode-XXXXXX"));
        require(workspace.isValid(), "owned receiver workspace could not be created");
        if (!artifacts.isEmpty()) workspace.setAutoRemove(false);
        const auto receiver = QCoreApplication::applicationDirPath() + QStringLiteral("/shell_input_client.exe");
        require(QFile::exists(receiver), "independent receiver is missing");
        const bool physical_keys = args.value(1) == "--hosted-modified-keys";
        if (args.value(1) == "--modified-key-reference" || physical_keys) {
            const auto record = QJsonDocument::fromJson(received(reference)).object();
            const auto extension = record.value("ascii_extension").toObject();
            const auto cases = record.value("cases").toArray();
            QJsonArray runs;
            const auto schema = record.value("schema").toString();
            if (schema == "termforge-r30-shell-chords-v1") {
                const auto sequences = record.value("sequences").toArray();
                require(sequences.size() == 3 && record.value("keyboard_layout").toString() == "00000409",
                        "incomplete Shell reference");
                for (const auto& sequence : sequences) {
                    runs.append(shell_chords(receiver, workspace.path(), record, sequence.toObject(), physical_keys));
                    if (!physical_keys && sequence.toObject().value("id") == "find") {
                        for (const auto timing : {ScrollbarTiming::panel_open, ScrollbarTiming::panel_closed})
                            runs.append(shell_chords(receiver, workspace.path(), record, sequence.toObject(), false, timing));
                    }
                }
            } else if (schema == "termforge-r30-function-keys-v1") {
                const auto groups = record.value("groups").toArray();
                require(groups.size() == 4 && record.value("keyboard_layout").toString() == "00000409",
                        "incomplete function-key observations");
                // Independent groups keep the existing per-stage receiver bound.
                const int counts[] = {12, 11, 12, 10};
                const Qt::KeyboardModifiers modifiers[] = {
                    Qt::NoModifier, Qt::ShiftModifier, Qt::ControlModifier, Qt::AltModifier
                };
                for (int i = 0; i < groups.size(); ++i) {
                    const auto group = groups.at(i).toObject();
                    const auto keys = group.value("cases").toArray();
                    const auto stages = group.value("stages").toArray();
                    require(keys.size() == counts[i] && stages.size() == 3, "missing function-key cases");
                    int previous = Qt::Key_F1 - 1;
                    for (const auto value : keys) {
                        const auto sample = value.toObject();
                        const int key = sample.value("qt_key").toInt();
                        require(key > previous && key <= Qt::Key_F12 &&
                                sample.value("qt_modifiers").toInt(-1) == static_cast<int>(modifiers[i].toInt()) &&
                                sample.value("native_vk").toInt() == VK_F1 + (key - Qt::Key_F1) &&
                                !(i == 1 && key == Qt::Key_F10) &&
                                !(i == 3 && (key == Qt::Key_F3 || key == Qt::Key_F4)),
                                "unexpected, duplicate or reserved function key");
                        previous = key;
                    }
                    for (const auto stage : stages)
                        require(stage.toObject().value("matching_sessions").toInt() == 2,
                                "missing independent function-key session");
                    runs.append(modified_keys(receiver, workspace.path(), group,
                                              QStringLiteral("function-%1.bin").arg(i), physical_keys));
                }
            } else if (schema == "termforge-r30-edit-keys-v1") {
                const auto stages = record.value("stages").toArray();
                require(cases.size() == 24 && stages.size() == 3 &&
                        record.value("keyboard_layout").toString() == "00000409",
                        "incomplete editing-key observations");
                for (const auto item : stages) {
                    const auto groups = item.toObject().value("groups").toArray();
                    require(groups.size() == 2 && groups.at(0).toObject().value("matching_sessions").toInt() == 2 &&
                            groups.at(1).toObject().value("matching_sessions").toInt() == 2,
                            "missing independent editing-key sessions");
                }
                runs.append(modified_keys(receiver, workspace.path(), record, QStringLiteral("edit-keys.bin"), physical_keys));
            } else if (extension.isEmpty()) {
                require(((schema == "termforge-r30-us-alt-alphanumeric-v1" && cases.size() == 36) ||
                         (schema == "termforge-r30-us-alt-oem-v1" && cases.size() == 11)) &&
                        record.value("stages").toArray().size() == 1,
                        "incomplete default Alt profile");
                runs.append(modified_keys(receiver, workspace.path(), record, QStringLiteral("alt-profile.bin"), physical_keys));
            } else {
                require(cases.size() == 22 && extension.value("cases").toArray().size() == 6 &&
                        record.value("stages").toArray().size() == 3 && extension.value("stages").toArray().size() == 3,
                        "incomplete three-mode modified-key observation set");
                runs.append(modified_keys(receiver, workspace.path(), record, QStringLiteral("modified-keys.bin"), physical_keys));
                runs.append(modified_keys(receiver, workspace.path(), extension, QStringLiteral("alt-text.bin"), physical_keys));
            }
            std::cout << QJsonDocument(runs).toJson(QJsonDocument::Compact).constData() << '\n';
            return 0;
        }
        if (args.value(1) == "--control-reference") {
            const auto result = cursor_modes(receiver, workspace.path(), reference, true);
            std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
            return 0;
        }
        QJsonArray cases{unicode_text(receiver, workspace.path()), focus_and_packet_rejection(receiver, workspace.path()),
                         normal_keys(receiver, workspace.path()), navigation_keys(receiver, workspace.path()),
                         cursor_modes(receiver, workspace.path(), reference),
                         tab_and_close_isolation(receiver, workspace.path()),
                         unavailable_targets(receiver, workspace.path())};
        const QJsonObject result{{"schema", "termforge-qt-unicode-input-v1"}, {"cases", cases},
                                 {"ime", false}, {"presented_done", QJsonValue()}};
        QFile saved(workspace.path() + QStringLiteral("/sample.json"));
        require(saved.open(QIODevice::WriteOnly) && saved.write(QJsonDocument(result).toJson()) > 0,
                "receiver sample could not be retained");
        std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Qt Unicode input: " << error.what() << '\n'; return 1;
    }
}
