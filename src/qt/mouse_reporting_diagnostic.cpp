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

QJsonObject sample(const QJsonArray& phases, bool native, const QByteArray& injected) {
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
        if (injected.isEmpty()) {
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
