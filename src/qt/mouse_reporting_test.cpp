#include "tui_test_support.hpp"
#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <fstream>

namespace {
using namespace termforge::qt;
using namespace termforge::qt::tui_test;

enum class ReadPath { wide, bytes, records };
enum class LateInput { none, hover, key };

// Only the GUI thread submits input. Keep the rejected packet separate from
// the trace of bytes actually written by the worker.
std::string rejected_input;
void observe_mouse(const void* owner, bool delivered, std::string_view bytes, bool accepted) {
    if (!delivered && !accepted) rejected_input.append(bytes);
    observe_input(owner, delivered, bytes, accepted);
}

int receive(bool native, ReadPath path = ReadPath::wide) {
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!SetConsoleCP(CP_UTF8) ||
        !SetConsoleMode(input, native ? ENABLE_MOUSE_INPUT | ENABLE_EXTENDED_FLAGS : ENABLE_VIRTUAL_TERMINAL_INPUT) ||
        !SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) return 2;
    std::ifstream requests("sources.hex");
    std::ofstream capture("received.txt", std::ios::binary);
    std::ofstream grids("grids.txt", std::ios::binary);
    if (!requests || !capture || !grids) return 3;
    for (std::string source; std::getline(requests, source);) {
        const auto bytes = QByteArray::fromHex(QByteArray::fromStdString(source));
        DWORD n{};
        if (!WriteFile(output, bytes.constData(), static_cast<DWORD>(bytes.size()), &n, nullptr) ||
            n != static_cast<DWORD>(bytes.size())) return 4;
        QByteArray row;
        for (size_t i = 0; i < 256; ++i) {
            if (native) {
                INPUT_RECORD rec{};
                if (!ReadConsoleInputW(input, &rec, 1, &n) || n != 1) return 5;
                if (rec.EventType == MOUSE_EVENT) {
                    const auto m = rec.Event.MouseEvent;
                    row += QByteArray::number(m.dwMousePosition.X) + ',' + QByteArray::number(m.dwMousePosition.Y) + ',' +
                           QByteArray::number(static_cast<qulonglong>(m.dwButtonState)) + ',' +
                           QByteArray::number(static_cast<qulonglong>(m.dwEventFlags)) + '/';
                }
                if (rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown && rec.Event.KeyEvent.uChar.UnicodeChar == L'|') break;
            } else if (path == ReadPath::bytes) {
                char byte{};
                if (!ReadFile(input, &byte, 1, &n, nullptr) || n != 1) return 9;
                row += byte;
                if (byte == '|') break;
            } else if (path == ReadPath::records) {
                INPUT_RECORD event{};
                if (!ReadConsoleInputW(input, &event, 1, &n) || n != 1) return 10;
                if (event.EventType != KEY_EVENT || !event.Event.KeyEvent.bKeyDown) continue;
                const auto& key = event.Event.KeyEvent;
                if (key.uChar.UnicodeChar > 255 || key.dwControlKeyState != 0 || key.wRepeatCount != 1) return 11;
                row += static_cast<char>(key.uChar.UnicodeChar);
                if (key.uChar.UnicodeChar == L'|') break;
            } else {
                wchar_t key{};
                if (!ReadConsoleW(input, &key, 1, &n, nullptr) || n != 1 || key > 255) return 6;
                row += static_cast<char>(key);
                if (key == L'|') break;
            }
            if (i == 255) return 7;
        }
        capture << (native ? row : row.toHex()).toStdString() << std::endl;
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (!GetConsoleScreenBufferInfo(output, &info)) return 8;
        grids << info.dwSize.X << 'x' << info.dwSize.Y << '/' << info.srWindow.Right - info.srWindow.Left + 1
              << 'x' << info.srWindow.Bottom - info.srWindow.Top + 1 << std::endl;
        if (!capture || !grids) return 8;
    }
    return 0;
}

struct SampledMouse {
    QEvent::Type type;
    Qt::MouseButtons buttons;
    int column;
    int row;
};

class WindowMouseEvents : public QObject {
    TerminalWidget& terminal_;
public:
    std::vector<SampledMouse> samples;
    std::vector<std::pair<QPoint, int>> wheel_samples;
    explicit WindowMouseEvents(TerminalWidget& terminal) : terminal_(terminal) {}
    bool eventFilter(QObject*, QEvent* event) override {
        const auto type = event->type();
        if (event->spontaneous() && type == QEvent::Wheel) {
            const auto* wheel = static_cast<QWheelEvent*>(event);
            wheel_samples.emplace_back(wheel->position().toPoint(), wheel->angleDelta().y());
        }
        if (event->spontaneous() && (type == QEvent::MouseButtonPress || type == QEvent::MouseMove ||
                                     type == QEvent::MouseButtonRelease || type == QEvent::MouseButtonDblClick)) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            const auto local = mouse->position();
            if (type != QEvent::MouseMove || mouse->buttons().testFlag(Qt::LeftButton)) {
                samples.push_back({type, mouse->buttons(),
                    1 + (static_cast<int>(local.x()) - terminal_.content_margin()) / terminal_.cell_width(),
                    1 + (static_cast<int>(local.y()) - terminal_.content_margin()) / terminal_.cell_height()});
            }
        }
        return false;
    }
};

HWND activate_mouse_target(TerminalWidget& terminal) {
    require(qgetenv("GITHUB_ACTIONS") == "true" && qgetenv("RUNNER_ENVIRONMENT") == "github-hosted" &&
            QGuiApplication::platformName() == "windows", "requires disposable Windows QPA");
    terminal.activateWindow();
    terminal.setFocus();
    const auto owner = reinterpret_cast<HWND>(terminal.winId());
    SetForegroundWindow(owner);
    require(GetDpiForWindow(owner) == 96 && terminal.devicePixelRatioF() == 1.0, "expected the hosted 96-DPI display");
    return owner;
}

POINT screen_point(HWND owner, QPoint p) {
    POINT out{p.x(), p.y()};
    require(ClientToScreen(owner, &out), "native pointer coordinate unavailable");
    return out;
}

void physical_drag(TerminalWidget& terminal, const QPoint& start, const QPoint& end) {
    const auto owner = activate_mouse_target(terminal);
    const auto verify_owner = [&](POINT p) {
        return GetForegroundWindow() == owner && GetAncestor(WindowFromPoint(p), GA_ROOT) == owner;
    };
    const auto a = screen_point(owner, start), b = screen_point(owner, end);
    for (int i = 0; i < 50 && !verify_owner(a); ++i) QTest::qWait(10);
    require(verify_owner(a) && verify_owner(b) && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000), "pointer ownership or initial state differs");
    require(SetCursorPos(a.x, a.y), "could not position native pointer");
    QTest::qWait(60);
    WindowMouseEvents witness(terminal);
    terminal.installEventFilter(&witness);
    const auto button = [](DWORD action) {
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = action;
        require(SendInput(1, &input, sizeof(input)) == 1, "native mouse input failed");
    };
    auto release = qScopeGuard([&] {
        if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) {
            INPUT input{}; input.type = INPUT_MOUSE; input.mi.dwFlags = MOUSEEVENTF_LEFTUP; SendInput(1,&input,sizeof(input));
        }
        terminal.removeEventFilter(&witness);
    });
    button(MOUSEEVENTF_LEFTDOWN);
    QTest::qWait(60);
    require(verify_owner(b) && (GetAsyncKeyState(VK_LBUTTON) & 0x8000), "native press was not held");
    require(SetCursorPos(b.x,b.y), "native drag move failed");
    QTest::qWait(60);
    require(verify_owner(b) && (GetAsyncKeyState(VK_LBUTTON) & 0x8000), "native button lifted during movement");
    button(MOUSEEVENTF_LEFTUP);
    QTest::qWait(60);
    require(!(GetAsyncKeyState(VK_LBUTTON) & 0x8000) && witness.samples.size() == 3, "native release or Qt pointer sample count differs");
    const auto& v = witness.samples;
    require((v[0].type == QEvent::MouseButtonPress || v[0].type == QEvent::MouseButtonDblClick) &&
            v[1].type == QEvent::MouseMove && v[2].type == QEvent::MouseButtonRelease &&
            v[0].buttons == Qt::LeftButton && v[1].buttons == Qt::LeftButton && v[2].buttons == Qt::NoButton &&
            v[0].row == 3 && v[1].row == 3 && v[2].row == 3 &&
            v[0].column == 7 && v[1].column == 10 && v[2].column == 10, "Qt physical mouse identity differs");
}

void wheel_events(TerminalWidget& terminal, const QJsonArray& deltas, QPoint first, bool physical) {
    const auto owner = physical ? activate_mouse_target(terminal) : nullptr;
    WindowMouseEvents witness(terminal);
    terminal.installEventFilter(&witness);
    auto remove = qScopeGuard([&] { terminal.removeEventFilter(&witness); });
    for (qsizetype i = 0; i < deltas.size(); ++i) {
        const int delta = deltas[i].toInt();
        const QPoint point(first.x() + static_cast<int>(i) * terminal.cell_width(), first.y());
        if (physical) {
            const auto screen = screen_point(owner, point);
            require(QTest::qWaitFor([&] {
                return GetForegroundWindow() == owner && GetAncestor(WindowFromPoint(screen), GA_ROOT) == owner;
            }), "wheel target is not the foreground terminal");
            require(SetCursorPos(screen.x, screen.y), "failed to position the system wheel");
            INPUT input{};
            input.type = INPUT_MOUSE;
            input.mi.dwFlags = MOUSEEVENTF_WHEEL;
            input.mi.mouseData = static_cast<DWORD>(delta);
            const auto before = witness.wheel_samples.size();
            require(SendInput(1, &input, sizeof(input)) == 1 && QTest::qWaitFor([&] {
                return witness.wheel_samples.size() > before;
            }) && witness.wheel_samples.back() == std::make_pair(point, delta), "native wheel event differed");
        } else {
            QWheelEvent event(point, terminal.mapToGlobal(point), {}, QPoint(0, delta), Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(&terminal, &event);
        }
        QTest::keyClicks(&terminal, ".");
    }
    QTest::keyClicks(&terminal, "|");
}

QJsonObject sample(const QJsonArray& phases, bool native, bool physical, bool hover = false,
                   QSize grid = {91, 25}, QPoint end_cell = {10, 3}, QSize drag_resize = {}, bool pointer = true,
                   ReadPath path = ReadPath::wide, LateInput late = LateInput::none) {
    QTemporaryDir workspace;
    require(workspace.isValid(), "workspace unavailable");
    QByteArray sources;
    for (const auto phase : phases) sources += phase.toObject().value("sent_hex").toString().toLatin1() + '\n';
    write_file(workspace.filePath("sources.hex"), sources);
    const auto before = input_bytes().size();
    rejected_input.clear();
    SessionModel model;
    model.enable_transport_capture();
    TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    QWidget window;
    if (!physical) window.resize(1500, 900);
    TerminalWidget terminal(model, physical ? nullptr : &window);
    resize(terminal, grid.width(), grid.height());
    if (!physical) window.show();
    terminal.show();
    terminal.setFocus();
    QApplication::processEvents();
    require(model.screen().width() == grid.width() && model.screen().height() == grid.height(),
            "initial grid differs from the requested widget area");
    const auto receiver = native ? L"--native-child" : path == ReadPath::bytes ? L"--byte-child" :
                          path == ReadPath::records ? L"--record-child" : L"--vt-child";
    require(model.start(QCoreApplication::applicationFilePath().toStdWString(),
                        receiver, workspace.path().toStdWString(), observe_mouse),
            "could not start mouse receiver");
    require(model.uses_host_resize_maps(), "fixed source ConPTY required");
    const auto point = [&](int column, int row = 3) {
        return QPoint(terminal.content_margin() + (column - 1) * terminal.cell_width() + terminal.cell_width() / 2,
                      terminal.content_margin() + (row - 1) * terminal.cell_height() + terminal.cell_height() / 2);
    };
    QJsonArray selections;
    QJsonObject applied_resize;
    for (qsizetype i = 0; i < phases.size(); ++i) {
        const auto marker = "TF_STAGE_" + std::to_string(i) + "_MOUSE";
        wait(model, [&] { return row_text(model.screen().visible_lines()[2]) == marker &&
                                 model.screen().row == 11 && model.screen().column == 0; }, "missing phase or CUP");
        terminal.repaint();
        const auto deltas = phases.at(i).toObject()["wheel_deltas"].toArray();
        if (!deltas.isEmpty()) {
            wheel_events(terminal, deltas, point(7), physical);
        } else if (physical) {
            physical_drag(terminal, point(7), point(10));
            QTest::keyClicks(&terminal, "|");
        } else {
            const auto action = phases.at(i).toObject();
            const auto from = action["start"].toArray(), to = action["end"].toArray();
            const auto start = from.isEmpty() ? point(7) : point(from.at(0).toInt(), from.at(1).toInt());
            const auto end = to.isEmpty() ? point(end_cell.x(), end_cell.y()) : point(to.at(0).toInt(), to.at(1).toInt());
            const auto names = action["modifiers"].toString();
            Qt::KeyboardModifiers mods;
            if (names == "all" || names.contains("ctrl")) mods |= Qt::ControlModifier;
            if (names == "all" || names.contains("shift")) mods |= Qt::ShiftModifier;
            if (names == "all" || names.contains("alt")) mods |= Qt::AltModifier;
            if (pointer) QTest::mousePress(&terminal, Qt::LeftButton, mods, start);
            if (drag_resize.isValid()) {
                const auto before_resize = model.resize_state();
                resize(terminal, drag_resize.width(), drag_resize.height());
                const auto request = model.resize_state();
                require(request.requested_revision == before_resize.requested_revision + 1 &&
                        request.requested_columns == drag_resize.width() && request.requested_rows == drag_resize.height(),
                        "widget did not request the drag resize");
                // The fixed backend applies the grid and acknowledges this revision
                // when its ordered resize record arrives on the output stream.
                wait(model, [&] {
                    const auto actual = model.resize_state();
                    return !actual.pending && actual.transport_revision == request.requested_revision &&
                           actual.transport_columns == drag_resize.width() && actual.transport_rows == drag_resize.height() &&
                           model.screen().width() == drag_resize.width() && model.screen().height() == drag_resize.height();
                }, "native resize record did not commit the requested drag grid");
                const auto actual = model.resize_state();
                applied_resize = {{"requested", QJsonArray{request.requested_columns, request.requested_rows}},
                                  {"transport", QJsonArray{actual.transport_columns, actual.transport_rows}},
                                  {"parser", QJsonArray{int(model.screen().width()), int(model.screen().height())}},
                                  {"acknowledged_revision", static_cast<qint64>(actual.transport_revision)}};
            }
            if (pointer) {
                QMouseEvent move(QEvent::MouseMove, end, terminal.mapToGlobal(end), Qt::NoButton, Qt::LeftButton, mods);
                QApplication::sendEvent(&terminal, &move);
                QTest::mouseRelease(&terminal, Qt::LeftButton, mods, end);
            }
            if (hover) {
                QMouseEvent hover_event(QEvent::MouseMove, point(13), terminal.mapToGlobal(point(13)),
                                        Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(&terminal, &hover_event);
            }
            if (path == ReadPath::bytes)
                require(model.send(std::string("\xc3\xa9\xc3\xbf")), "ordinary UTF-8 after mouse input rejected");
            if (late == LateInput::none) QTest::keyClicks(&terminal, "|");
            else require(model.send(std::string("|")), "exit delimiter rejected");
        }
        selections.append(terminal.has_selection());
    }
    QString expected_error;
    if (late != LateInput::none) {
        // Let the real receiver exit, holding the GUI drain until after a
        // queued window event. No event processing is allowed in this wait.
        QElapsedTimer timer;
        timer.start();
        while (!model.input_state().stopping && timer.elapsed() < 4000) Sleep(1);
        require(model.input_state().stopping && model.running() && model.error().isEmpty() &&
                terminal.hasMouseTracking() && model.mouse_reporting().any_motion,
                "missing input-stop to GUI-drain interval");
        if (late == LateInput::hover) {
            QMouseEvent event(QEvent::MouseMove, point(13), terminal.mapToGlobal(point(13)),
                              Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(&terminal, &event);
            require(rejected_input == "\x1b[<35;13;3M", "late hover did not reach the stopped queue");
        } else {
            QKeyEvent key(QEvent::KeyPress, Qt::Key_K, Qt::NoModifier, QStringLiteral("k"));
            QApplication::sendEvent(&terminal, &key);
            expected_error = QStringLiteral("Terminal input queue is full or unavailable");
            require(rejected_input == "k" && model.error() == expected_error, "lost explicit input failure");
        }
        require(model.input_state().rejected == 1, "unexpected rejection count");
    }
    if (model.error() != expected_error)
        std::cerr << "rejected_hex=" << QByteArray::fromStdString(rejected_input).toHex().constData() << '\n';
    if (late == LateInput::key)
        require(QTest::qWaitFor([&] { return model.finished(); }, 4000), "negative control did not finish");
    else wait(model, [&] { return model.finished(); }, "mouse child did not finish");
    require(model.natural_exit() && model.exit_code() == 0 && model.output_eof() && model.cleanup_verified() &&
            model.error() == expected_error && model.active_processes_after() == 0, "incomplete mouse child lifecycle");
    QFile capture(workspace.filePath("received.txt"));
    require(capture.open(QIODevice::ReadOnly), "missing mouse capture");
    const auto rows = capture.readAll().trimmed().split('\n');
    require(rows.size() == phases.size(), "incomplete mouse observations");
    QFile grids(workspace.filePath("grids.txt"));
    require(grids.open(QIODevice::ReadOnly), "missing child grid observations");
    const auto child_grids = grids.readAll().trimmed().split('\n');
    require(child_grids.size() == phases.size(), "incomplete child grids");
    const QSize final_grid = drag_resize.isValid() ? drag_resize : grid;
    const auto extent = QByteArray::number(final_grid.width()) + 'x' + QByteArray::number(final_grid.height());
    for (const auto& child_grid : child_grids)
        require(child_grid == extent + '/' + extent, "child buffer or window grid differs from the Qt gesture grid");
    QJsonArray observations;
    for (const auto& row : rows) observations.append(QString::fromLatin1(row));
    return {{"child", observations}, {"selection_after", selections}, {"resize", applied_resize},
            {"rejected_hex", QString::fromLatin1(QByteArray::fromStdString(rejected_input).toHex())},
            {"input_error", !model.error().isEmpty()},
            {"child_grid", QString::fromLatin1(child_grids.back())},
            {"transport_hex", QString::fromLatin1(QByteArray::fromStdString(input_bytes().substr(before)).toHex())},
            {"output_hex", QString::fromLatin1(QByteArray::fromStdString(model.transport_capture()).toHex())}, {"clean_exit", true}};
}

QJsonObject stage(const QJsonObject& initial, const QByteArray& modes) {
    auto phase = initial;
    phase["sent_hex"] = QString::fromLatin1(modes.toHex()) + initial["sent_hex"].toString();
    return phase;
}

// Decode the expected octets directly from the reference. Do not use the product
// mouse encoder to construct the expected host-to-ConPTY stream.
QByteArray host_input(const QByteArray& input) {
    QByteArray out;
    for (qsizetype i = 0; i < input.size();) {
        if (input.mid(i, 3) == "\x1b[M") {
            require(i + 6 <= input.size(), "truncated legacy reference");
            out += "\x1b[>21574";
            for (qsizetype j = 3; j < 6; ++j)
                out += ';' + QByteArray::number(static_cast<unsigned char>(input.at(i + j)));
            out += 'M';
            i += 6;
        } else out += input.at(i++);
    }
    return out;
}

void expect_single(const QJsonObject& observation, const QByteArray& bytes, bool local_selection) {
    const auto hex = QString::fromLatin1(bytes.toHex());
    require(observation["child"].toArray() == QJsonArray{hex} &&
            observation["transport_hex"].toString() == QString::fromLatin1(host_input(bytes).toHex()),
            "wide-grid transport or VT byte sequence differs");
    require(observation["selection_after"].toArray() == QJsonArray{local_selection},
            "application mouse and local selection ownership differ");
}

QJsonObject compare_octets(const QJsonObject& reference) {
    int cases = 0;
    const auto compare = [&](const char* group, QSize grid, QSize larger, ReadPath path) {
        const auto stages = reference[group].toObject()["stages"].toArray();
        const std::string_view name(group);
        require(stages.size() == (name == "bounds" ? 12 : name == "grow" ? 1 : 8),
                "incomplete original mouse coordinate references");
        QJsonArray expected;
        QByteArray transport;
        for (qsizetype i = 0; i < stages.size(); ++i) {
            const auto phase = stages.at(i).toObject();
            auto bytes = QByteArray::fromHex(phase["received_hex"].toString().toLatin1());
            require(bytes.endsWith('|'), "missing gesture delimiter");
            if (name == "mods") {
                // Keep the observed modifier bits and preserve the actual
                // held button and release identity required by the SGR policy.
                constexpr int flags[] = {0, 4, 16, 0, 20, 16, 4, 20};
                const auto code = flags[i];
                const auto prefix = "\x1b[<" + QByteArray::number(code) + ";7;3M\x1b[<" +
                                    QByteArray::number(code + 32) + ";10;3";
                require(bytes == prefix + "m\x1b[<" + QByteArray::number(code + 3) + ";10;3m|",
                        "original SGR modifier bits differ");
                bytes = prefix + "M\x1b[<" + QByteArray::number(code) + ";10;3m|";
            } else if (phase["control"].toString() == "sgr") {
                require(bytes == "\x1b[<0;498;199M\x1b[<32;500;200m\x1b[<3;500;200m|", "original SGR edge differs");
                bytes = "\x1b[<0;498;199M\x1b[<32;500;200M\x1b[<0;500;200m|";
            }
            if (path == ReadPath::bytes)
                bytes.insert(bytes.size() - 1, "\xc3\xa9\xc3\xbf");
            expected.append(QString::fromLatin1(bytes.toHex()));
            transport += host_input(bytes);
        }
        if (larger.isValid()) transport += "\x1b[12;1R";
        const auto actual = sample(stages, false, false, false, grid, {}, larger, true, path);
        if (actual["child"].toArray() != expected ||
            actual["transport_hex"].toString() != QString::fromLatin1(transport.toHex())) {
            std::cerr << group << " mouse read path=" << static_cast<int>(path) << " expected="
                      << QJsonDocument(expected).toJson(QJsonDocument::Compact).constData() << " actual="
                      << QJsonDocument(actual).toJson(QJsonDocument::Compact).constData() << '\n';
            throw std::runtime_error("original mouse coordinates or surrounding bytes differ");
        }
        for (const auto selected : actual["selection_after"].toArray())
            require(!selected.toBool(), "application drag started a local selection");
        cases += static_cast<int>(stages.size());
    };
    for (const auto path : {ReadPath::wide, ReadPath::bytes, ReadPath::records}) {
        compare("bounds", {500, 200}, {}, path);
        compare("grow", {91, 25}, {134, 25}, path);
    }
    compare("oldmods", {134, 25}, {}, ReadPath::bytes);
    compare("mods", {134, 25}, {}, ReadPath::bytes);
    return {{"stages", cases}, {"legacy_max", 223}, {"high_row_and_column", true},
            {"post_mouse_utf8", true}, {"read_file", true}, {"console_w", true}, {"input_records", true}};
}

QJsonObject compare_wheel(const QJsonObject& reference, QJsonArray phases, bool physical) {
    const auto wheel = reference["vertical_wheel"].toObject();
    const auto deltas = wheel["angle_deltas"].toArray();
    const auto peer = wheel["peer_hex_by_stage"].toArray();
    require(deltas.size() == 8 && peer.size() == phases.size() && wheel["row"].toInt() == 3 &&
            wheel["first_column"].toInt() == 7, "invalid original wheel samples");
    QJsonArray expected;
    QString writes;
    for (qsizetype i = 0; i < phases.size(); ++i) {
        auto phase = phases.at(i).toObject();
        phase["wheel_deltas"] = deltas;
        phases[i] = phase;
        const auto bytes = peer.at(i).toString();
        expected.append(bytes);
        writes += QString::fromLatin1(host_input(QByteArray::fromHex(bytes.toLatin1())).toHex());
    }
    if (physical) {
        auto active = stage(phases.at(0).toObject(), "\x1b[?1000h\x1b[?1006h");
        const auto vt = sample(QJsonArray{active}, false, true);
        require(vt["child"].toArray() == QJsonArray{peer.at(2)} && vt["transport_hex"] == peer.at(2),
                "system wheel did not reach the VT receiver with the original bytes");
        const auto native = sample(QJsonArray{phases.at(0)}, true, true);
        const auto records = native["child"].toArray().at(0).toString().split('/', Qt::SkipEmptyParts);
        int count = 0;
        for (const auto& record : records) {
            const auto fields = record.split(',');
            require(fields.size() == 4, "incomplete Win32 mouse record");
            if (fields[3].toUInt() == MOUSE_MOVED && fields[2].toUInt() == 0) continue;
            require(count < deltas.size() && fields[3].toUInt() == MOUSE_WHEELED &&
                    fields[0].toInt() == 6 + count && fields[1].toInt() == 2 &&
                    LOWORD(fields[2].toUInt()) == 0 &&
                    static_cast<SHORT>(HIWORD(fields[2].toUInt())) * deltas.at(count).toInt() > 0,
                    "real Win32 wheel position, buttons or direction differs");
            ++count;
        }
        require(count == deltas.size(), "real Win32 wheel event count differs");
        return {{"system_wheel_vt",vt},{"system_wheel_win32",native}};
    } else {
        const auto vt = sample(phases, false, false);
        if (vt["child"].toArray() != expected || vt["transport_hex"].toString() != writes) {
            std::cerr << QJsonDocument(vt).toJson(QJsonDocument::Compact).constData() << '\n';
            throw std::runtime_error("live wheel mode or byte framing differs");
        }
        return vt;
    }
}
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--native-child") return receive(true);
    if (argc == 2 && std::string_view(argv[1]) == "--vt-child") return receive(false);
    if (argc == 2 && std::string_view(argv[1]) == "--byte-child") return receive(false, ReadPath::bytes);
    if (argc == 2 && std::string_view(argv[1]) == "--record-child") return receive(false, ReadPath::records);
    if (argc != 2 || !owned_job_ready()) return 2;
    QApplication app(argc, argv);
    try {
        QFile reference(app.arguments()[1]);
        require(reference.open(QIODevice::ReadOnly), "missing reference");
        const auto record = QJsonDocument::fromJson(reference.readAll()).object();
        if (record.contains("bounds")) {
            const auto result = compare_octets(record);
            std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
            return 0;
        }
        const auto phases = record["stages"].toArray();
        require(phases.size() == 7, "incomplete WindTerm reference");
        // Baseline press/release bytes come from the original peer. The user
        // selected SGR's left button identity and held-motion final for this drag.
        const QByteArray press("\x1b[<0;7;3M"), move("\x1b[<32;10;3M"), release("\x1b[<0;10;3m");
        const auto standard = QString::fromLatin1((press + move + release + '|').toHex());
        const bool physical = QGuiApplication::platformName() == "windows";
        auto wheel = compare_wheel(record, phases, physical);
        if (physical) {
            QJsonObject tracking = phases[0].toObject();
            tracking["sent_hex"] = QStringLiteral("1b5b3f31303032681b5b3f3130303668") + tracking["sent_hex"].toString();
            const auto vt = sample(QJsonArray{tracking}, false, true);
            const auto native = sample(QJsonArray{phases[0]}, true, true);
            require(vt["child"].toArray() == QJsonArray{standard} && vt["transport_hex"].toString() == standard,
                    "held system drag produced incorrect VT bytes");
            const auto records = native["child"].toArray().at(0).toString().split('/', Qt::SkipEmptyParts);
            const QStringList expected{QStringLiteral("6,2,1,0"),QStringLiteral("9,2,1,1"),QStringLiteral("9,2,0,0")};
            require(records.size() >= 3 && records.sliced(records.size()-3) == expected, "wrong Win32 button position or held state");
            for (const auto& prior : records.sliced(0,records.size()-3))
                require(prior.endsWith(",0,1"), "unexpected native record before press");
            require(native["transport_hex"].toString().endsWith(standard), "native receiver did not use the same SGR gesture");
            wheel.insert("system_vt",vt);
            wheel.insert("system_win32",native);
            wheel.insert("held_button",true);
            std::cout << QJsonDocument(wheel)
                         .toJson(QJsonDocument::Compact).constData() << '\n';
            return 0;
        }
        const auto result = sample(phases, false, false);
        const auto late_event = [&](LateInput late) {
            const auto check = sample(QJsonArray{phases.at(0)}, true, false, false, {91,25}, {10,3}, {},
                                      false, ReadPath::wide, late);
            require(check["child"].toArray() == QJsonArray{QString{}} && check["transport_hex"] == "7c",
                    "late input control changed child input");
            return check;
        };
        const auto late_hover = late_event(LateInput::hover);
        const auto late_key = late_event(LateInput::key);
        QJsonArray expected;
        QString all_writes;
        for (qsizetype i = 0; i < phases.size(); ++i) {
            auto bytes = phases[i].toObject()["received_hex"].toString();
            if (i == 2) bytes = QString::fromLatin1((press + release + '|').toHex());
            if (i == 3 || i == 4) bytes = standard;
            expected.append(bytes);
            all_writes += QString::fromLatin1(host_input(QByteArray::fromHex(bytes.toLatin1())).toHex());
        }
        require(result["child"].toArray() == expected && result["transport_hex"].toString() == all_writes,
                "mouse-mode transport or VT receiver differs from the accepted seven stages");
        auto hover_expected = expected;
        hover_expected[4] = QString::fromLatin1((press + move + release + "\x1b[<35;13;3M|").toHex());
        const auto hover = sample(phases, false, false, true);
        require(hover["child"].toArray() == hover_expected, "hover should only report a new cell in any-motion tracking");
        const auto initial = phases[0].toObject();
        // A legacy gesture can cross the high-bit boundary while held.
        const auto legacy = stage(initial, "\x1b[?1002h\x1b[?1006h\x1b[?1006l");
        const auto narrow = sample(QJsonArray{legacy}, false, false);
        expect_single(narrow, "\x1b[M '#\x1b[M@*#\x1b[M#*#|", false);
        const auto wide = sample(QJsonArray{legacy}, false, false, false, {134,25}, {100,3});
        const auto crossing = QByteArray::fromHex("1b5b4d2027231b5b4d4084231b5b4d2384237c");
        expect_single(wide, crossing, false);
        const auto grow = sample(QJsonArray{legacy}, false, false, false, {91,25}, {100,3}, {134,25});
        const auto no_pointer = sample(QJsonArray{legacy}, false, false, false, {91,25}, {100,3}, {134,25}, false);
        // After it consumes '|', the real child asks for its new console grid.
        // ConPTY queries the host cursor during that API call and consumes the
        // returned CPR itself. Both samples must account for every input byte.
        const auto verify_grow = [](const QJsonObject& resized, const QByteArray& keys) {
            if (resized["child"].toArray() != QJsonArray{QString::fromLatin1(keys.toHex())} ||
                resized["transport_hex"].toString() != QString::fromLatin1((host_input(keys) + "\x1b[12;1R").toHex()) ||
                resized["output_hex"].toString().count(QStringLiteral("1b5b366e")) != 1) {
                std::cerr << QJsonDocument(resized).toJson(QJsonDocument::Compact).constData() << '\n';
                throw std::runtime_error("resized legacy gesture or host cursor reply differs");
            }
        };
        verify_grow(grow, crossing);
        verify_grow(no_pointer, "|");
        const auto sgr = stage(initial, "\x1b[?1002h\x1b[?1006h");
        const auto edge = sample(QJsonArray{sgr}, false, false, false, {500,200}, {500,200});
        expect_single(edge, press + "\x1b[<32;500;200M\x1b[<0;500;200m|", false);
        std::cout << QJsonDocument(QJsonObject{{"drag",result},{"hover",hover},{"legacy_narrow",narrow},
            {"late_hover",late_hover},{"late_key",late_key},
            {"legacy_wide",wide},{"legacy_resize",grow},{"legacy_resize_control",no_pointer},{"sgr_edge",edge}})
            .toJson(QJsonDocument::Compact).constData() << '\n';
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
