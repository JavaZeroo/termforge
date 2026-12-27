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
void check_query_record_boundaries() {
    std::array<uint8_t,16> identity{};
    identity.fill(0xa5);
    const std::string prefix = "\x1b]633;TermForgeQuery;1;a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5;";
    const std::string foreign = "\x1b]633;TermForgeQuery;1;00000000000000000000000000000000;2\x1b\\";
    const std::string tail = "text\x1b]633;TermForge";
    const std::string bytes = "a" + prefix + "1\x1b\\b" + foreign + prefix + "A\x1b\\" +
                              prefix + "L\x1b\\" + prefix + "2\x1b\\" + tail;
    for (size_t chunk_size = 1; chunk_size <= bytes.size(); ++chunk_size) {
        tf_conpty::NativeQueryReports decoder(identity);
        std::string observed;
        const auto append = [&](std::string_view data) { observed.append(data); };
        for (size_t i = 0; i < bytes.size(); i += chunk_size) {
            decoder.feed(std::string_view(bytes).substr(i,chunk_size), append, [&](tf_conpty::NativeQuery state) {
                observed.push_back(state == tf_conpty::NativeQuery::primary_attributes ? 'A' :
                                   state == tf_conpty::NativeQuery::clear_completed ? 'L' :
                                   state == tf_conpty::NativeQuery::focus_enabled ? 'I' : 'O');
            });
        }
        decoder.finish(append);
        require(observed == "aIb" + foreign + "ALO" + tail, "ConPTY query record ordering depends on pipe boundaries");
    }
    const auto drop_data = [](std::string_view) {};
    const auto drop_state = [](tf_conpty::NativeQuery) {};
    for (const auto suffix : {"1\x1b", "3\x1b\\", "A", "A\x1b", "A\x1b!", "L", "L\x1b", "L\x1b!"}) {
        tf_conpty::NativeQueryReports decoder(identity);
        bool rejected = false;
        try {
            decoder.feed(prefix + suffix, drop_data, drop_state);
            decoder.finish(drop_data);
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        require(rejected, "invalid or truncated authenticated query record was accepted");
    }
}

void check_attribute_grid(SessionModel& model, const std::string& native, const QJsonArray& rows);

std::string run_ordered_queries(const std::filesystem::path& exe, const std::filesystem::path& directory,
                                const std::string& writes, const std::string& expected_rows,
                                const std::string& expected_transport, const QJsonArray& attribute_rows = {}) {
    write_binary(directory / "sources.hex", writes);
    SessionModel model;
    model.enable_transport_capture();
    const auto child = attribute_rows.isEmpty() ? L"--query-writes-child" : L"--attribute-child";
    require(model.resize(91,25) && model.start(exe.wstring(), child, directory.wstring(),
            termforge::qt::tui_test::observe_input), "ordered query child did not start");
    QElapsedTimer timer;
    timer.start();
    while (!model.finished() && timer.elapsed() < static_cast<qint64>(product_finish_timeout_ms)) QTest::qWait(5);
    require(model.natural_exit() && model.exit_code() == 0 && model.output_eof() && model.cleanup_verified() &&
            model.active_processes_after() == 0 && model.error().isEmpty(), "ordered query child lifecycle failed");
    require(read_binary(directory / "replies.hex") == expected_rows &&
            termforge::qt::tui_test::input_bytes() == expected_transport, "ordered reply order or child input differs");
    if (!attribute_rows.isEmpty()) check_attribute_grid(model, read_binary(directory / "native-grid"), attribute_rows);
    return model.transport_capture();
}

int compare_focus_queries(const std::filesystem::path& exe, const std::filesystem::path& directory,
                          const std::filesystem::path& reference) {
    check_query_record_boundaries();
    const auto fixture = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto query = fixture.value("mode_query").toObject();
    const auto stages = query.value("stages").toArray();
    require(query.value("sessions").toInt() == 2 && stages.size() == 5, "incomplete WindTerm focus query sample");
    std::string writes, expected_rows, expected_transport;
    const auto expect = [&](std::string_view received) {
        expected_rows += hex(received) + "\n";
        expected_transport += received;
    };
    for (const auto item : stages) {
        const auto stage = item.toObject();
        const auto request = stage.value("sent_hex").toString().toLatin1();
        const auto received = stage.value("received_hex").toString().toLatin1();
        const auto source = QByteArray::fromHex(request);
        const auto response = QByteArray::fromHex(received);
        require(source.toHex() == request && source.endsWith("\x1b[6n") && response.toHex() == received &&
                response.endsWith('R'), "invalid focus query fixture bytes");
        writes += request.toStdString() + "\n";
        expect(response.toStdString());
    }
    writes += hex("\x1b[8;12H\x1b[?1004h\x1b[?10") + "\n" + hex("04$p\x1b[6n") + "\n";
    expect("\x1b[?1004;1$y\x1b[8;12R");
    // This child has no access to the private signal pipe. An OSC with the
    // correct structure and a different identity remains ordinary application output.
    writes += hex("\x1b]633;TermForgeQuery;1;00000000000000000000000000000000;2\x1b\\"
                  "\x1b[9;13H\x1b[6n") + "\n";
    expect("\x1b[9;13R");
    const auto output = run_ordered_queries(exe, directory, writes, expected_rows, expected_transport);
    const std::string request_then_event = "\x1b[?1004$p\x1b]633;TermForgeQuery;1;";
    size_t matches = 0, position = 0;
    while ((position = output.find(request_then_event, position)) != std::string::npos) {
        ++matches;
        position += request_then_event.size();
    }
    require(matches == 7, "public focus requests did not precede their native state records");
    std::cout << "{\"scenario\":\"ordered-focus-queries\",\"reference_stages\":5,\"native_records\":" << matches
              << ",\"split_write\":true,\"foreign_record_ignored\":true,\"child_input_hex\":\"" << hex(expected_transport)
              << "\",\"cleanup_verified\":true}\n";
    return 0;
}

int compare_primary_queries(const std::filesystem::path& exe, const std::filesystem::path& directory,
                            const std::filesystem::path& reference) {
    const auto fixture = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto stages = fixture.value("stages").toArray();
    require(fixture.value("sessions").toInt() == 2 && stages.size() == 8, "incomplete WindTerm DA1 sample");
    std::string writes, expected_rows, expected_transport;
    const auto expect = [&](std::string_view received) {
        expected_rows += hex(received) + "\n";
        expected_transport += received;
    };
    for (const auto item : stages) {
        const auto stage = item.toObject();
        const auto sent = stage.value("sent_hex").toString().toLatin1();
        const auto received = stage.value("received_hex").toString().toLatin1();
        const auto response = QByteArray::fromHex(received);
        require(QByteArray::fromHex(sent).toHex() == sent && QByteArray::fromHex(sent).endsWith("\x1b[6n") &&
                response.toHex() == received && response.endsWith('R'), "invalid DA1 sample bytes");
        writes += sent.toStdString() + "\n";
        const auto name = stage.value("name").toString();
        if (name == "nonzero" || name == "extra")
            require(!response.contains("\x1b[?"), "unexpected attributes for an unsupported query");
        expect(response.toStdString());
    }
    writes += hex("\x1b[11;15H\x1b[0") + "\n" + hex("c\x1b[6n") + "\n";
    expect("\x1b[?65;1;2;6;9;15;16;18;21;22;28;29c\x1b[11;15R");
    writes += hex("\x1b]633;TermForgeQuery;1;00000000000000000000000000000000;A\x1b\\"
                  "\x1b[12;16H\x1b[6n") + "\n";
    expect("\x1b[12;16R");
    const auto output = run_ordered_queries(exe, directory, writes, expected_rows, expected_transport);
    require(output.find("\x1b[c\x1b[?1004h\x1b[?9001h") != std::string::npos, "startup handshake changed");
    const std::string prefix = "\x1b]633;TermForgeQuery;1;";
    size_t matches = 0;
    for (const std::string request : {"\x1b[c", "\x1b[0c", "\x1bZ"}) {
        const auto adjacent = request + prefix;
        size_t pos = 0;
        while ((pos = output.find(adjacent, pos)) != std::string::npos) {
            pos += adjacent.size();
            require(output.compare(pos + 32, 4, ";A\x1b\\") == 0, "DA1 missing its application record");
            ++matches;
        }
    }
    require(matches == 9, "application DA1 record count differs");
    std::cout << "{\"scenario\":\"ordered-primary-queries\",\"reference_stages\":8,\"native_records\":" << matches
              << ",\"unsupported_controls\":2,\"split_write\":true,\"foreign_record_ignored\":true,"
                 "\"child_input_hex\":\"" << hex(expected_transport) << "\",\"cleanup_verified\":true}\n";
    return 0;
}
