constexpr UINT restore_terminal = WM_APP + 28;

bool disposable_windows() {
    return qgetenv("GITHUB_ACTIONS") == "true" && qgetenv("RUNNER_ENVIRONMENT") == "github-hosted";
}

// This HWND belongs to a separate process so Qt actually enters the inactive
// application state. Only the supervisor's window may be reactivated.
int focus_peer(DWORD terminal_pid) {
    if (!disposable_windows()) return 2;
    HWND window = CreateWindowExW(0, L"STATIC", L"TermForge focus control",
                                  WS_OVERLAPPEDWINDOW, 60, 60, 300, 160,
                                  nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return 3;
    ShowWindow(window, SW_SHOWNOACTIVATE);
    std::cout << reinterpret_cast<uintptr_t>(window) << std::endl;
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == restore_terminal && message.hwnd == window) {
            const HWND target = reinterpret_cast<HWND>(message.wParam);
            DWORD owner{};
            GetWindowThreadProcessId(target, &owner);
            if (owner != terminal_pid) return 4;
            SetForegroundWindow(target);
        } else if (message.message == WM_CLOSE && message.hwnd == window) {
            DestroyWindow(window);
            return 0;
        } else {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return 5;
}

int focus_receiver() {
    if (!disposable_windows()) return 2;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD initial_mode{}, n{};
    if (!GetConsoleMode(in, &initial_mode) || !SetConsoleMode(out, ENABLE_PROCESSED_OUTPUT |
                                                                ENABLE_VIRTUAL_TERMINAL_PROCESSING)) return 3;
    const std::array<std::string_view, 5> toggles{"", "\x1b[?1004h", "\x1b[?1004l", "\x1b[?1004h", "\x1b[?1004l"};
    std::ofstream file("focus-received.txt", std::ios::binary);
    file << initial_mode << '\n';
    for (size_t i = 0; i < toggles.size(); ++i) {
        const bool native = i == 4;
        if (!SetConsoleMode(in, native ? ENABLE_WINDOW_INPUT : ENABLE_VIRTUAL_TERMINAL_INPUT)) return 4;
        const auto cue = std::string(toggles[i]) + "TF-FOCUS-" + std::to_string(i) + "!";
        if (!WriteFile(out, cue.data(), static_cast<DWORD>(cue.size()), &n, nullptr) || n != cue.size()) return 5;
        std::string received;
        while (received.size() < 32) {
            if (native) {
                INPUT_RECORD record{};
                if (!ReadConsoleInputW(in, &record, 1, &n) || n != 1) return 6;
                if (record.EventType == FOCUS_EVENT) received.push_back(record.Event.FocusEvent.bSetFocus ? 'I' : 'O');
                if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown ||
                    !record.Event.KeyEvent.uChar.UnicodeChar) continue;
                received.push_back(static_cast<char>(record.Event.KeyEvent.uChar.UnicodeChar));
            } else {
                wchar_t unit{};
                if (!ReadConsoleW(in, &unit, 1, &n, nullptr) || n != 1 || unit > 127) return 7;
                received.push_back(static_cast<char>(unit));
            }
            if (received.back() == '|') break;
        }
        file << hex(received) << std::endl;
        if (!file) return 8;
    }
    return 0;
}

template<class Predicate>
void wait_for_focus(Predicate condition, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < 3000) QTest::qWait(10);
    require(condition(), message);
}

int compare_focus(const std::filesystem::path& exe, const std::filesystem::path& directory,
                  const std::filesystem::path& reference) {
    require(disposable_windows() && QGuiApplication::platformName() == "windows", "requires hosted Windows QPA");
    const auto fixture = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto sample = fixture.value("foreground").toObject();
    require(sample.value("matching_sessions").toInt() == 2 &&
            sample.value("mode_commands_hex").toArray() == QJsonArray{"", "1b5b3f3130303468", "1b5b3f313030346c"} &&
            sample.value("delimiter_after_each_round_trip_hex").toString() == "7c", "unexpected reference scenario");
    SessionModel model;
    termforge::qt::TerminalWidget terminal(model);
    terminal.resize(960, 480);
    terminal.show();
    terminal.activateWindow();
    terminal.setFocus();
    const HWND main = reinterpret_cast<HWND>(terminal.winId());
    SetForegroundWindow(main);
    const auto active = [&] { return GetForegroundWindow() == main &&
        QGuiApplication::applicationState() == Qt::ApplicationActive && terminal.hasFocus(); };
    wait_for_focus(active, "terminal did not acquire native foreground and keyboard focus");
    QProcess peer;
    peer.start(QString::fromStdWString(exe.wstring()), {"--focus-peer", QString::number(GetCurrentProcessId())});
    require(peer.waitForStarted(2000) && peer.waitForReadyRead(2000), "focus peer did not create its HWND");
    bool valid = false;
    const HWND other = reinterpret_cast<HWND>(static_cast<quintptr>(peer.readLine().trimmed().toULongLong(&valid)));
    DWORD peer_pid{};
    GetWindowThreadProcessId(other, &peer_pid);
    require(valid && peer_pid == peer.processId(), "focus peer HWND owner mismatch");

    model.enable_transport_capture();
    require(model.start(exe.wstring(), L"--focus-child", directory.wstring(), termforge::qt::tui_test::observe_input),
            "focus receiver did not start");
    const std::string positive = "\x1b[O\x1b[I|";
    for (size_t i = 0; i < 5; ++i) {
        const auto cue = "TF-FOCUS-" + std::to_string(i) + "!";
        wait_for_focus([&] { return model.transport_capture().find(cue) != std::string::npos; }, "missing child mode cue");
        if (i >= 3) {
            require(model.send(positive), "focus input control was rejected");
            continue;
        }
        require(active(), "foreground target changed before focus transition");
        SetForegroundWindow(other);
        wait_for_focus([&] { return GetForegroundWindow() == other &&
            QGuiApplication::applicationState() == Qt::ApplicationInactive; }, "foreign window did not take foreground");
        require(PostMessageW(other, restore_terminal, reinterpret_cast<WPARAM>(main), 0), "could not request focus return");
        wait_for_focus(active, "native foreground did not return to the terminal");
        QKeyEvent key(QEvent::KeyPress, Qt::Key_Bar, Qt::NoModifier, "|");
        QApplication::sendEvent(&terminal, &key);
    }
    wait_for_focus([&] { return model.finished(); }, "focus receiver did not exit");
    require(model.natural_exit() && model.exit_code() == 0 && model.output_eof() && model.cleanup_verified() &&
            model.active_processes_after() == 0 && model.error().isEmpty(), "focus receiver did not finish cleanly");
    require(PostMessageW(other, WM_CLOSE, 0, 0) && peer.waitForFinished(2000) && peer.exitCode() == 0,
            "focus peer did not close");
    std::istringstream evidence(read_binary(directory / "focus-received.txt"));
    std::string mode;
    require(bool(std::getline(evidence, mode)) && mode.find_first_not_of("0123456789") == std::string::npos &&
            !mode.empty(), "missing original console input mode");
    std::string observed_hex, row;
    for (int i = 0; i < 3; ++i) {
        require(bool(std::getline(evidence, row)) && !row.empty(), "missing child input for a foreground round trip");
        observed_hex += row;
    }
    require(observed_hex == sample.value("received_hex").toString().toStdString(), "child input differs from WindTerm");
    require(bool(std::getline(evidence, row)) && row == hex(positive), "VT positive control mismatch");
    require(bool(std::getline(evidence, row)) && row == hex("OI|") && evidence.peek() == EOF,
            "native input control did not receive the two expected FOCUS_EVENT records");
    require(termforge::qt::tui_test::input_bytes() == "|||" + positive + positive, "unexpected transport input");
    std::cout << "{\"scenario\":\"native-focus\",\"peer_hex\":\"" << observed_hex << "\",\"vt_control_hex\":\"" << hex(positive) << "\","
                 "\"win32_events\":[false,true],\"initial_console_mode\":" << mode << ",\"cleanup_verified\":true}\n";
    return 0;
}
