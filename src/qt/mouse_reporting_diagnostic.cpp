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

int receive(bool native) {
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!SetConsoleMode(input, native ? ENABLE_MOUSE_INPUT | ENABLE_EXTENDED_FLAGS : ENABLE_VIRTUAL_TERMINAL_INPUT) ||
        !SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) return 2;
    std::ifstream requests("sources.hex");
    std::ofstream capture("received.txt", std::ios::binary);
    if (!requests || !capture) return 3;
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
            } else {
                wchar_t key{};
                if (!ReadConsoleW(input, &key, 1, &n, nullptr) || n != 1 || key > 127) return 6;
                row += static_cast<char>(key);
                if (key == L'|') break;
            }
            if (i == 255) return 7;
        }
        capture << (native ? row : row.toHex()).toStdString() << std::endl;
        if (!capture) return 8;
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
    explicit WindowMouseEvents(TerminalWidget& terminal) : terminal_(terminal) {}
    bool eventFilter(QObject*, QEvent* event) override {
        const auto type = event->type();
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

void physical_drag(TerminalWidget& terminal, const QPoint& start, const QPoint& end, std::vector<SampledMouse>& observed) {
    require(qgetenv("GITHUB_ACTIONS") == "true" && qgetenv("RUNNER_ENVIRONMENT") == "github-hosted" &&
            QGuiApplication::platformName() == "windows", "requires disposable Windows QPA");
    terminal.activateWindow();
    terminal.setFocus();
    const auto owner = reinterpret_cast<HWND>(terminal.winId());
    SetForegroundWindow(owner);
    const auto verify_owner = [&](POINT p) {
        return GetForegroundWindow() == owner && GetAncestor(WindowFromPoint(p), GA_ROOT) == owner;
    };
    // Get the client origin in physical screen coordinates. This lane uses 96 DPI.
    require(GetDpiForWindow(owner) == 96 && terminal.devicePixelRatioF() == 1.0, "expected the hosted 96-DPI display");
    const auto device_point = [&](QPoint p) {
        POINT out{p.x(), p.y()};
        require(ClientToScreen(owner, &out), "native pointer coordinate unavailable");
        return out;
    };
    const auto a = device_point(start), b = device_point(end);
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
    observed = v;
}

QByteArray encode_same_gesture(const std::vector<SampledMouse>& input, bool original) {
    QByteArray result;
    for (const auto& event : input) {
        const bool movement = event.type == QEvent::MouseMove;
        const bool release = event.type == QEvent::MouseButtonRelease;
        const int code = movement ? 32 : (original && release ? 3 : 0);
        result += "\x1b[<" + QByteArray::number(code) + ';' + QByteArray::number(event.column) + ';' +
                  QByteArray::number(event.row) + ((release || (original && movement)) ? 'm' : 'M');
    }
    return result + '|';
}

QJsonObject sample(const QJsonArray& phases, bool native, const QByteArray& injected, std::vector<SampledMouse>* physical = nullptr) {
    QTemporaryDir workspace;
    require(workspace.isValid(), "workspace unavailable");
    QByteArray sources;
    for (const auto phase : phases) sources += phase.toObject().value("sent_hex").toString().toLatin1() + '\n';
    write_file(workspace.filePath("sources.hex"), sources);
    const auto before = input_bytes().size();
    SessionModel model;
    model.enable_transport_capture();
    TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    TerminalWidget terminal(model);
    resize(terminal, 91, 25);
    terminal.show();
    terminal.setFocus();
    QApplication::processEvents();
    require(model.start(QCoreApplication::applicationFilePath().toStdWString(),
                        native ? L"--native-child" : L"--vt-child", workspace.path().toStdWString(), observe_input),
            "could not start mouse receiver");
    require(model.uses_host_resize_maps(), "fixed source ConPTY required");
    const auto point = [&](int column) {
        return QPoint(terminal.content_margin() + (column - 1) * terminal.cell_width() + terminal.cell_width() / 2,
                      terminal.content_margin() + 2 * terminal.cell_height() + terminal.cell_height() / 2);
    };
    for (qsizetype i = 0; i < phases.size(); ++i) {
        const auto marker = "TF_STAGE_" + std::to_string(i) + "_MOUSE";
        wait(model, [&] { return row_text(model.screen().visible_lines()[2]) == marker &&
                                 model.screen().row == 11 && model.screen().column == 0; }, "missing phase or CUP");
        if (physical) {
            physical_drag(terminal, point(7), point(10), *physical);
            QTest::keyClicks(&terminal, "|");
        } else if (injected.isEmpty()) {
            QTest::mousePress(&terminal, Qt::LeftButton, Qt::NoModifier, point(7));
            QMouseEvent move(QEvent::MouseMove, point(10), terminal.mapToGlobal(point(10)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(&terminal, &move);
            QTest::mouseRelease(&terminal, Qt::LeftButton, Qt::NoModifier, point(10));
            QTest::keyClicks(&terminal, "|");
        } else {
            require(model.send(injected), "mouse input control rejected");
        }
    }
    wait(model, [&] { return model.finished(); }, "mouse child did not finish");
    require(model.natural_exit() && model.exit_code() == 0 && model.output_eof() && model.cleanup_verified() &&
            model.error().isEmpty() && model.active_processes_after() == 0, "incomplete mouse child lifecycle");
    QFile capture(workspace.filePath("received.txt"));
    require(capture.open(QIODevice::ReadOnly), "missing mouse capture");
    const auto rows = capture.readAll().trimmed().split('\n');
    require(rows.size() == phases.size(), "incomplete mouse observations");
    QJsonArray observations;
    for (const auto& row : rows) observations.append(QString::fromLatin1(row));
    return {{"child", observations}, {"transport_hex", QString::fromLatin1(QByteArray::fromStdString(input_bytes().substr(before)).toHex())},
            {"output_hex", QString::fromLatin1(QByteArray::fromStdString(model.transport_capture()).toHex())}, {"clean_exit", true}};
}
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--native-child") return receive(true);
    if (argc == 2 && std::string_view(argv[1]) == "--vt-child") return receive(false);
    if (argc != 2 || !owned_job_ready()) return 2;
    QApplication app(argc, argv);
    try {
        QFile reference(app.arguments()[1]);
        require(reference.open(QIODevice::ReadOnly), "missing reference");
        const auto phases = QJsonDocument::fromJson(reference.readAll()).object()["stages"].toArray();
        require(phases.size() == 7, "incomplete WindTerm reference");
        if (QGuiApplication::platformName() == "windows") {
            // The same observed Qt pointer events drive two separately declared controls.
            // The receiver mode is fixed by this experiment; the product never infers it.
            QJsonObject tracking = phases[0].toObject();
            tracking["sent_hex"] = QStringLiteral("1b5b3f31303032681b5b3f3130303668") + tracking["sent_hex"].toString();
            const QJsonArray vt{tracking}, native{phases[0]};
            std::vector<SampledMouse> physical, second;
            const auto actual_vt = sample(vt, false, {}, &physical);
            const auto actual_native = sample(native, true, {}, &second);
            const auto observed_bytes = encode_same_gesture(physical, true);
            const auto corrected_bytes = encode_same_gesture(physical, false);
            require(observed_bytes.toHex() == phases[3].toObject()["received_hex"].toString().toLatin1(),
                    "physical event encoding differs from original peer");
            QJsonObject report{{"system_vt",actual_vt},{"system_win32",actual_native},{"shared_system_qt_events",3},
                {"held_button",true},{"original_vt",sample(vt,false,observed_bytes)},
                {"original_win32",sample(native,true,observed_bytes)},{"standard_vt",sample(vt,false,corrected_bytes)},
                {"standard_win32",sample(native,true,corrected_bytes)}};
            std::cout << QJsonDocument(report).toJson(QJsonDocument::Compact).constData() << '\n';
            return 0;
        }
        const auto fixed = sample(phases, false, {});
        QJsonArray matched;
        for (qsizetype i = 0; i < phases.size(); ++i)
            matched.append(fixed["child"].toArray()[i].toString() == phases[i].toObject()["received_hex"].toString());
        const QJsonArray controlPhase{phases[0]};
        const auto windterm = QByteArray::fromHex(phases[3].toObject()["received_hex"].toString().toLatin1());
        const QByteArray xterm("\x1b[<0;7;3M\x1b[<32;10;3M\x1b[<0;10;3m|");
        QJsonObject result{{"gesture",fixed},{"same_as_original",matched},
                           {"windterm_win32",sample(controlPhase,true,windterm)},{"xterm_win32",sample(controlPhase,true,xterm)}};
        std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
