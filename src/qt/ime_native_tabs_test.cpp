// Opt-in Windows observer: physical input comes from the isolated VM driver.
#include "ime_gui_profile_observer.hpp"
#include "session_tabs.hpp"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFocusEvent>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTabBar>
#include <QTimer>
#include <array>
#include <iostream>
#include <string_view>

namespace {
using termforge::qt::SessionPage;
using termforge::qt::SessionTabs;
constexpr int target_count = 8;
constexpr int error_target = 3;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void save(const QString& path, const QJsonObject& value) {
    require(!QFileInfo::exists(path), "Result must be new");
    QSaveFile file(path);
    const auto bytes = QJsonDocument(value).toJson(QJsonDocument::Compact);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit(),
            "Could not publish observer result");
}
QJsonArray point(QPoint p) { return {p.x(), p.y()}; }

class InputEvents final : public QObject {
public:
    QHash<QObject*, int> owners, close_buttons;
    QJsonArray records;
    bool eventFilter(QObject* object, QEvent* event) override {
        if (close_buttons.contains(object)) {
            if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease) {
                records.append(QJsonObject{{"target", close_buttons.value(object)},
                    {"kind", event->type() == QEvent::MouseButtonPress ? "close-button-press" : "close-button-release"}});
            }
            return false;
        }
        QJsonObject row{{"target", owners.value(object, -1)}};
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseButtonRelease:
            row["kind"] = event->type() == QEvent::MouseButtonPress ? "press" :
                         event->type() == QEvent::MouseButtonDblClick ? "double" : "release";
            row["plain"] = static_cast<QMouseEvent*>(event)->modifiers() == Qt::NoModifier;
            break;
        case QEvent::KeyPress: {
            const auto& key = *static_cast<QKeyEvent*>(event);
            if (key.key() != Qt::Key_C || key.modifiers() != (Qt::ControlModifier | Qt::ShiftModifier))
                return false;
            row["kind"] = "copy-key";
            break;
        }
        case QEvent::InputMethod: {
            const auto& input = *static_cast<QInputMethodEvent*>(event);
            row["kind"] = "ime";
            row["preedit"] = QString::fromLatin1(input.preeditString().toUtf8().toHex());
            row["commit"] = QString::fromLatin1(input.commitString().toUtf8().toHex());
            break;
        }
        case QEvent::FocusIn:
        case QEvent::FocusOut:
            row["kind"] = event->type() == QEvent::FocusIn ? "focus-in" : "focus-out";
            row["reason"] = static_cast<int>(static_cast<QFocusEvent*>(event)->reason());
            break;
        case QEvent::Hide: row["kind"] = "hide"; break;
        case QEvent::Show: row["kind"] = "show"; break;
        default: return false;
        }
        records.append(row);
        return false;
    }
};
struct Target {
    QPointer<SessionPage> page;
    QString directory, path;
    QJsonObject completion;
};

int observe(QApplication& app, const QString& directory, bool fail_receiver_launch) {
    require(QGuiApplication::platformName() == QStringLiteral("windows"), "Native Windows QPA required");
    require(QDir::isAbsolutePath(directory) && !QFileInfo::exists(directory) && QDir().mkdir(directory),
            "A new output directory is required");
    const auto receiver = QCoreApplication::applicationDirPath() + QStringLiteral("/shell_eight_session_client.exe");
    require(QFileInfo::exists(receiver), "Eight-session receiver missing");
    std::array<Target, target_count> targets;
    for (int i = 0; i < target_count; ++i) {
        targets[i].directory = directory + QStringLiteral("/target-%1").arg(i);
        require(QDir().mkdir(targets[i].directory), "Could not create independent receiver directory");
    }
    const auto arguments = [&](int i) {
        return (QLatin1Char('"') + targets[i].directory + QStringLiteral("\" --native-ime") +
                (i == error_target ? QStringLiteral("-error") : QString{})).toStdWString();
    };
    InputEvents input;
    SessionTabs window(receiver.toStdWString(), arguments(0), directory.toStdWString());
    auto* tabs = window.findChild<QTabWidget*>();
    require(tabs && tabs->tabBar(), "Product tab bar missing");
    auto* bar = tabs->tabBar();
    // The watcher saves transport completion before the normal retirement path deletes the page.
    for (int i = 0; i < target_count; ++i) {
        // Use a missing image in our fresh directory so this page returns a real
        // CreateProcess error while the seven independent receivers keep running.
        const bool failed_target = fail_receiver_launch && i == error_target;
        const auto executable = failed_target ? directory + QStringLiteral("/missing-receiver.exe") : receiver;
        auto* page = i == 0 ? window.current_session() :
                window.new_session(executable.toStdWString(), arguments(i), directory.toStdWString());
        require(page && page->launched() == !failed_target, "Unexpected receiver launch outcome");
        auto& target = targets[i];
        target.page = page;
        input.owners.insert(&page->terminal(), i);
        page->terminal().installEventFilter(&input);
        const auto tab_index = tabs->indexOf(page);
        auto* button = bar->tabButton(tab_index, QTabBar::RightSide);
        if (!button) button = bar->tabButton(tab_index, QTabBar::LeftSide);
        require(button != nullptr, "Native tab close button unavailable");
        input.close_buttons.insert(button, i);
        button->installEventFilter(&input);
        auto notify = std::move(page->model().on_changed);
        page->model().on_changed = [&, i, page, notify = std::move(notify)] {
            const auto& model = page->model();
            if (model.finished() && targets[i].completion.isEmpty()) {
                targets[i].completion = {{"natural", model.natural_exit()}, {"eof", model.output_eof()},
                    {"job_verified", model.cleanup_verified()}, {"remaining", static_cast<qint64>(model.active_processes_after())},
                    {"code", static_cast<qint64>(model.exit_code())}, {"error", model.error()}};
            }
            if (notify) notify();
        };
    }
    // The product connected its close handler in its constructor. This observer runs after it returns.
    QObject::connect(tabs, &QTabWidget::tabCloseRequested, &input, [&](int index) {
        input.records.append(QJsonObject{{"kind", "tab-close-handler-returned"}, {"former_index", index}});
    });
    window.setWindowTitle(QStringLiteral("TermForge native IME tabs observer"));
    window.resize(820,540);
    tabs->setCurrentIndex(0);
    window.show();
    targets[0].page->terminal().setFocus();
    termforge::qt::ime_native::GuiThreadProfile profile(true);
    const QRegularExpression handshake(QStringLiteral("^TF8_READY pid=(\\d+) nonce=([a-f0-9]{16})"));
    auto capture = [&] {
        QJsonArray rows;
        int focused = -1;
        for (int i = 0; i < target_count; ++i) {
            auto& target = targets[i];
            auto* page = target.page.data();
            QJsonObject row{{"target", i}, {"completion", target.completion}, {"alive", page != nullptr}};
            if (page) {
                auto& model = page->model();
                auto& term = page->terminal();
                const auto& screen = model.screen();
                const auto state = model.resize_state();
                row["launched"] = page->launched();
                row["running"] = model.running();
                row["error"] = model.error();
                row["child"] = static_cast<qint64>(state.child_pid);
                row["grid"] = QJsonArray{static_cast<int>(screen.width()), static_cast<int>(screen.height())};
                row["cell"] = QJsonArray{term.cell_width(), term.cell_height()};
                row["viewport"] = QJsonArray{term.width(), term.height()};
                const auto* scrollbar = term.history_scrollbar_for_test();
                row["scrollbar"] = scrollbar->isVisible() ? scrollbar->width() : 0;
                row["resize_pending"] = state.pending;
                row["transport_consumed"] = static_cast<qint64>(model.transport_consumed());
                row["visible"] = term.isVisible();
                row["terminal_focus"] = term.hasFocus();
                row["selected"] = term.has_selection();
                row["selected_emoji"] = term.has_selection() &&
                    term.copy_selection(64).text == "\xf0\x9f\x99\x82";
                row["copied"] = term.copy_notice() == QStringLiteral("Copied");
                if (term.hasFocus()) {
                    focused = i;
                    const auto caret = QGuiApplication::inputMethod()->cursorRectangle().toRect();
                    row["ime_anchor"] = point(window.mapToGlobal(caret.bottomLeft()));
                }
                const int index = tabs->indexOf(page);
                if (index >= 0) {
                    const QRect tab = bar->tabRect(index);
                    row["tab"] = point(bar->mapToGlobal(QPoint(tab.left() + 12, tab.center().y())));
                    auto* close = bar->tabButton(index, QTabBar::RightSide);
                    if (!close) close = bar->tabButton(index, QTabBar::LeftSide);
                    if (close) row["close"] = point(close->mapToGlobal(close->rect().center()));
                    row["caption"] = tabs->tabText(index);
                }
                int y = 0;
                for (const auto& line : screen.visible_lines()) {
                    std::string bytes;
                    for (const auto& cell : line) if (cell.width) bytes += cell.text;
                    const auto text = QString::fromUtf8(bytes.data(), static_cast<qsizetype>(bytes.size()));
                    if (target.path.isEmpty()) {
                        const auto match = handshake.match(text);
                        if (match.hasMatch()) {
                            require(match.captured(1).toULongLong() == state.child_pid, "Wrong receiver PID in screen");
                            target.path = target.directory + QLatin1Char('/') + match.captured(2) + QStringLiteral(".bin");
                        }
                    }
                    if (text.startsWith(QStringLiteral("TF08|"))) {
                        row["emoji"] = point(term.mapToGlobal(QPoint(8 + 5 * term.cell_width() + term.cell_width()/2,
                                                                    8 + y * term.cell_height() + term.cell_height()/2)));
                    }
                    if (text.contains(QStringLiteral("seq=120"))) row["last_output_marker"] = true;
                    ++y;
                }
            }
            if (!target.path.isEmpty()) {
                QFile file(target.path);
                require(file.open(QIODevice::ReadOnly) && file.size() <= 4096, "Independent receiver unreadable");
                row["received_hex"] = QString::fromLatin1(file.readAll().toHex());
            }
            rows.append(row);
        }
        return QJsonObject{{"window", QString::number(static_cast<qulonglong>(window.winId()),16)},
            {"foreground", GetForegroundWindow() == reinterpret_cast<HWND>(window.winId())}, {"focused", focused},
            {"profile", profile.snapshot()}, {"events", input.records}, {"targets", rows}};
    };
    QElapsedTimer elapsed;
    elapsed.start();
    QTimer poll;
    int sequence = 0;
    bool finishing = false;
    QObject::connect(&poll, &QTimer::timeout, &app, [&] {
        try {
            require(elapsed.elapsed() < 90000 && input.records.size() <= 512, "Observation bounds reached");
            if (sequence == 0) {
                const auto state = capture();
                for (const auto& target : targets) {
                    if (target.page->launched() ? target.path.isEmpty() : target.completion.isEmpty()) return;
                }
                save(directory + QStringLiteral("/ready.json"), state);
                ++sequence;
                return;
            }
            if (finishing) {
                for (const auto& target : targets) if (target.completion.isEmpty()) return;
                save(directory + QStringLiteral("/complete.json"), capture());
                poll.stop(); app.exit(0); return;
            }
            const auto stem = directory + QStringLiteral("/step-%1").arg(sequence);
            QFile request(stem + QStringLiteral(".request"));
            if (!request.exists()) return;
            require(sequence <= 70 && request.open(QIODevice::ReadOnly) && request.size() < 24, "Invalid request");
            const auto action = request.readAll().trimmed();
            if (action == "output") {
                require(targets[1].page && targets[1].page->model().send(std::string("*BG*")), "Output fixture gate failed");
            } else if (action == "error") {
                require(targets[error_target].page && targets[error_target].page->model().send(std::string(1,'\x04')),
                        "Error fixture gate failed");
            } else if (action == "finish") {
                for (auto& target : targets)
                    if (target.page && target.page->model().running())
                        require(target.page->model().send(std::string(1,'\x04')), "Receiver EOT rejected");
                finishing = true;
            } else require(action == "capture", "Unknown request");
            save(stem + QStringLiteral(".json"), capture());
            ++sequence;
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n'; poll.stop(); app.exit(1);
        }
    });
    poll.start(50);
    return app.exec();
}
} // namespace

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc != 3) return 2;
    const bool fail_receiver_launch = std::string_view(argv[1]) == "--native-ime-failed-target";
    if ((!fail_receiver_launch && std::string_view(argv[1]) != "--native-ime-tabs") ||
        qEnvironmentVariable("TERMFORGE_QT_NATIVE_IME_LEASE") != QStringLiteral("isolated-vm")) return 2;
    char gate[3]{};
    DWORD count = 0;
    BOOL owned = FALSE;
    if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), gate, sizeof(gate), &count, nullptr) || count != sizeof(gate) ||
        std::string_view(gate, count) != "GO\n" || !IsProcessInJob(GetCurrentProcess(), nullptr, &owned) || !owned) return 2;
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    try { return observe(app, QDir::fromNativeSeparators(QString::fromLocal8Bit(argv[2])), fail_receiver_launch); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
