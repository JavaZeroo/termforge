// Opt-in single-session observer for an external Windows IME driver.
// The product tab and fixed ConPTY are real. This observer injects no input.
#include "session_tabs.hpp"
#include "ime_gui_profile_observer.hpp"
#include <QAbstractNativeEventFilter>
#include <QKeyEvent>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QInputMethod>
#include <QJsonDocument>
#include <QPointer>
#include <QSaveFile>
#include <QTimer>
#include <iostream>
#include <string_view>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void save(const QString& path, const QJsonObject& value) {
    require(!QFileInfo::exists(path), "Observer result already exists");
    const QByteArray bytes = QJsonDocument(value).toJson(QJsonDocument::Indented);
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit(),
            "Observer result write failed");
}

QJsonObject rect(const QRectF& value) {
    return {{"x", value.x()}, {"y", value.y()}, {"width", value.width()}, {"height", value.height()}};
}

// Observe only Ctrl+C on the test window. The native filter neither translates
// nor dispatches the message. ImmGetVirtualKey is meaningful for VK_PROCESSKEY
// before TranslateMessage; preserve its raw value when it is inconclusive.
class ControlKeyObservation final : public QObject, public QAbstractNativeEventFilter {
    HWND window_;
public:
    QJsonArray native, widget;
    explicit ControlKeyObservation(HWND window) : window_(window) {}

    bool nativeEventFilter(const QByteArray& type, void* message, qintptr*) override {
        if (type != "windows_generic_MSG") return false;
        const auto msg = static_cast<const MSG*>(message);
        if (!msg->hwnd || GetAncestor(msg->hwnd, GA_ROOT) != window_ ||
            (msg->message != WM_KEYDOWN && msg->message != WM_KEYUP &&
             msg->message != WM_IME_KEYDOWN && msg->message != WM_IME_KEYUP)) return false;
        const auto scan = static_cast<UINT>((msg->lParam >> 16) & 255);
        if (scan != MapVirtualKeyW('C', MAPVK_VK_TO_VSC)) return false;
        QJsonObject row{{"message", static_cast<int>(msg->message)}, {"vk", static_cast<int>(msg->wParam)},
                        {"scan", static_cast<int>(scan)}, {"ctrl_down", (GetKeyState(VK_CONTROL) & 0x8000) != 0}};
        if (msg->message == WM_KEYDOWN && msg->wParam == VK_PROCESSKEY)
            row.insert("ime_original_vk", static_cast<int>(ImmGetVirtualKey(msg->hwnd)));
        if (native.size() < 32) native.append(row);
        return false;
    }
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress &&
            event->type() != QEvent::KeyRelease) return false;
        const auto key = static_cast<const QKeyEvent*>(event);
        if (key->key() == Qt::Key_C && widget.size() < 32)
            widget.append(QJsonObject{{"type", static_cast<int>(event->type())},
                {"ctrl", key->modifiers().testFlag(Qt::ControlModifier)}, {"spontaneous", key->spontaneous()}});
        return false;
    }
};

bool child_ready(const termforge::Screen& screen) {
    for (const auto& row : screen.visible_lines()) {
        std::string text;
        for (const auto& cell : row) if (cell.width) text += cell.text;
        if (text.find("TF_KEY_READY") != std::string::npos) return true;
    }
    return false;
}
}

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc != 3 || std::string_view(argv[1]) != "--native-ime-single" ||
        qEnvironmentVariable("TERMFORGE_QT_NATIVE_IME_LEASE") != QStringLiteral("isolated-vm")) {
        std::cerr << "Native IME observer requires its isolated Windows VM lease\n";
        return 2;
    }
    char gate[3]{};
    DWORD count = 0;
    BOOL owned = FALSE;
    if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), gate, sizeof(gate), &count, nullptr) ||
        count != sizeof(gate) || std::string_view(gate, count) != "GO\n" ||
        !IsProcessInJob(GetCurrentProcess(), nullptr, &owned) || !owned) {
        std::cerr << "Native IME observer requires an owned Job\n";
        return 2;
    }

    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    try {
        require(QGuiApplication::platformName() == QStringLiteral("windows"), "Native Windows QPA required");
        const QString directory = QDir::fromNativeSeparators(QString::fromLocal8Bit(argv[2]));
        require(QDir::isAbsolutePath(directory) && !QFileInfo::exists(directory) && QDir().mkdir(directory),
                "Observer requires a new absolute output directory");
        qputenv("TERMFORGE_QT_IME_LOG", QFile::encodeName(directory + QStringLiteral("/ime-events.jsonl")));
        const QString receiver = QCoreApplication::applicationDirPath() + QStringLiteral("/shell_input_client.exe");
        const QString received = directory + QStringLiteral("/received.bin");
        require(QFileInfo::exists(receiver), "Independent receiver unavailable");
        termforge::qt::SessionTabs window(receiver.toStdWString(), (QStringLiteral("\"") + received + QLatin1Char('"')).toStdWString(),
                                          directory.toStdWString());
        QPointer<termforge::qt::SessionPage> page = window.current_session();
        require(page && page->launched(), "Native receiver session did not start");
        window.setWindowTitle(QStringLiteral("TermForge Qt IME single observer"));
        window.resize(780, 540);
        window.show();
        page->terminal().setFocus();
        termforge::qt::ime_native::GuiThreadProfile profile(true);
        ControlKeyObservation keys(reinterpret_cast<HWND>(window.winId()));
        app.installNativeEventFilter(&keys);
        page->terminal().installEventFilter(&keys);
        QElapsedTimer lifecycle;
        lifecycle.start();
        QTimer timer;
        bool ready = false;
        bool finishing = false;
        int next_capture = 1;
        // The production tab may announce its exit before the next observer
        // poll. Let that poll verify the receiver file before ending the app.
        QObject::connect(&timer, &QTimer::timeout, &app, [&] {
            try {
                require(lifecycle.elapsed() < 45000, "Native IME observation deadline expired");
                require(page && page->model().error().isEmpty(), "Native IME session failed");
                auto& model = page->model();
                const auto state = model.resize_state();
                const auto capture = [&] {
                    return QJsonObject{{"profile", profile.snapshot()}, {"terminal_focus", page->terminal().hasFocus()},
                        {"native_c", keys.native}, {"widget_c", keys.widget},
                        {"requested_font_points", page->terminal().font().pointSizeF()},
                        {"foreground", GetForegroundWindow() == reinterpret_cast<HWND>(window.winId())},
                        {"window_hwnd", QString::number(static_cast<qulonglong>(window.winId()), 16)},
                        {"cursor_in_window", rect(QGuiApplication::inputMethod()->cursorRectangle())},
                        {"window_width", window.width()}, {"window_height", window.height()},
                        {"dpr", window.devicePixelRatioF()}, {"rows", model.screen().height()},
                        {"columns", model.screen().width()}, {"resize_pending", state.pending},
                        {"child_pid", static_cast<qint64>(state.child_pid)}};
                };
                if (!ready && model.running() && child_ready(model.screen())) {
                    save(directory + QStringLiteral("/ready.json"), capture());
                    ready = true;
                }
                if (ready && !finishing && next_capture <= 8 &&
                    QFileInfo::exists(directory + QStringLiteral("/capture-%1.request").arg(next_capture))) {
                    save(directory + QStringLiteral("/capture-%1.json").arg(next_capture), capture());
                    ++next_capture;
                }
                if (ready && !finishing && QFileInfo::exists(directory + QStringLiteral("/finish.request"))) {
                    require(model.send(std::string(1, '\x04')), "Receiver EOT was rejected");
                    finishing = true;
                }
                if (!model.finished()) return;
                require(finishing && model.natural_exit() && model.exit_code() == 0 && model.output_eof() &&
                        model.cleanup_verified() && model.active_processes_after() == 0, "Receiver did not exit and drain naturally");
                QFile input(received);
                require(input.open(QIODevice::ReadOnly), "Receiver data missing");
                const QByteArray bytes = input.read(17);
                const bool passed = bytes == QByteArray::fromHex("03e4bda0e5a5bd03") ||
                                    bytes == QByteArray::fromHex("0303e4bda0e5a5bd03");
                const QJsonObject result{{"schema", "termforge-qt-native-ime-ctrl-c-v1"},
                                         {"received_hex", QString::fromLatin1(bytes.toHex())},
                                         {"control_and_commit_bytes", passed}, {"native_c", keys.native}, {"widget_c", keys.widget}, {"job_active", 0}, {"presented_done", QJsonValue()}};
                save(directory + QStringLiteral("/complete.json"), result);
                std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
                timer.stop();
                app.exit(passed ? 0 : 1);
            } catch (const std::exception& error) {
                std::cerr << error.what() << '\n';
                timer.stop();
                app.exit(1);
            }
        });
        timer.start(50);
        return app.exec();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
