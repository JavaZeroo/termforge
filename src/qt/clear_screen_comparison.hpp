// Included by query_reply_test.cpp. The child inspects the host before it
// sends another request. Two clears and the next key are posted in one turn.
void check_clear_history(const termforge::Screen& screen, const QJsonObject& sample) {
    const auto name = sample.value("id").toString();
    const auto count = screen.history_lines().size();
    if (name == "alt" || name == "empty") {
        // Alternate has no scrollback. In the empty control the product's
        // existing ED2 policy had already discarded the initial marker.
        require(!count, "clearing an empty or alternate page added history");
        return;
    }
    const auto expected_rows = sample.value("after_scroll").toInt() + (name == "bottom" ? 1 : 0);
    require(count == static_cast<size_t>(expected_rows), "clear archived the wrong number of physical rows");
    const termforge::TextDocument document(screen);
    QJsonArray text;
    std::string body;
    int line = 0;
    for (size_t row = 0; row < count; ++row) {
        body += document.line(row).projection.text;
        if (!document.meta(row).joins_next) {
            if (!body.empty()) text.append(QJsonArray{line, QString::fromStdString(body)});
            body.clear();
            ++line;
        }
    }
    auto observed = sample.value("line_text").toArray();
    // In the 91x25 Telnet negotiation WindTerm clamps CUP 25;91 to row 24.
    // The Windows child can address the 25th row. Keep the difference visible.
    if (name == "bottom") {
        require(observed.size() == 2 && observed.last().toArray().at(0).toInt() == 23,
                "bottom reference changed");
        observed.replace(1, QJsonArray{24, observed.last().toArray().at(1)});
    }
    require(body.empty() && text == observed, "clear altered historical text or soft wrapping");
}

void check_clear_case(const std::filesystem::path& exe, const std::filesystem::path& directory,
                      const QJsonObject& sample) {
    using termforge::qt::TerminalWidget;
    const auto name = sample.value("id").toString();
    const bool alternate = name == "alt";
    const auto replies = sample.value("cpr_hex").toArray();
    require(replies.size() == 3, "missing reference CPR");
    std::cerr << "clear-screen case=" << name.toStdString() << '\n';
    const auto phase = directory / name.toStdWString();
    require(std::filesystem::create_directory(phase), "cannot create clear fixture directory");
    write_binary(phase / "source", attribute_bytes(sample, "source_hex"));
    const auto start = termforge::qt::tui_test::input_bytes().size();
    SessionModel model;
    model.enable_transport_capture();
    TerminalWidget terminal(model);
    const int margin = terminal.content_margin();
    terminal.resize(2 * margin + 91 * terminal.cell_width(), 3 * margin + 26 * terminal.cell_height());
    terminal.show();
    terminal.activateWindow();
    terminal.setFocus();
    require(model.resize(91, 25) && model.start(exe.wstring(), L"--clear-child", phase.wstring(),
            termforge::qt::tui_test::observe_input), "clear child failed to start");
    termforge::qt::tui_test::wait(model, [&] {
        return terminal.hasFocus() && std::filesystem::exists(phase / "ready");
    }, "clear child or terminal did not become ready");
    const auto send = [&](int key, Qt::KeyboardModifiers modifiers, QString text) {
        QKeyEvent event(QEvent::KeyPress, key, modifiers, text);
        event.setAccepted(false);
        QApplication::sendEvent(&terminal, &event);
        require(event.isAccepted(), "clear shortcut or following input rejected");
    };
    send(Qt::Key_L, Qt::ControlModifier, QString(QChar(12)));
    send(Qt::Key_L, Qt::ControlModifier, QString(QChar(12)));
    send(Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
    require(QTest::qWaitFor([&] { return model.finished(); }, product_finish_timeout_ms) &&
            model.error().isEmpty() && model.natural_exit() && model.exit_code() == 0 && model.output_eof() &&
            model.cleanup_verified() && model.active_processes_after() == 0, "clear transport or child failed");
    const auto reply = [&](int i) { return QByteArray::fromHex(replies.at(i).toString().toLatin1()).toStdString(); };
    // The negotiated and reported capacity is 25 on both sides. In
    // WindTerm both CUP and full-page scrolling stop at physical row 24.
    // Preserve the addressable last row and origin-relative CPR here.
    // Compare both post-clear CPRs verbatim in every case.
    if (name == "history") require(reply(0) == "\x1b[24;5R", "history reference changed");
    if (name == "bottom") require(reply(0) == "\x1b[24;91R", "last-row reference changed");
    if (name == "origin") require(reply(0) == "\x1b[4;7R", "origin reference changed");
    const auto before = name == "origin" ? std::string("\x1b[2;7R") :
                        name == "history" ? std::string("\x1b[25;5R") :
                        name == "bottom" ? std::string("\x1b[25;91R") : reply(0);
    const std::string expected = before + "a" + reply(1) + reply(2);
    const auto received = read_binary(phase / "replies");
    if (received != expected || termforge::qt::tui_test::input_bytes().substr(start) != expected) {
        std::cerr << "expected=" << hex(expected) << " child=" << hex(received) << '\n';
        throw std::runtime_error("Ctrl+L leaked input or cursor order differs");
    }
    std::string native(91 * 25, ' ');
    if (alternate) {
        native.replace(91 + 5, 3, "Alt");
        native[3 * 91 + 4] = 'X';
    }
    require(read_binary(phase / "cleared") == native, "first key overtook clear or damaged the alternate page");
    native[alternate ? 3 * 91 + 5 : 0] = 'Y';
    require(read_binary(phase / "final") == native, "child wrote to stale native coordinates after clear");
    check_clear_history(model.screen(), sample);
    terminal.refresh_session();
    terminal.grab();
    const auto& page = terminal.painted_page();
    require(page && page->lines.size() == 25 && !terminal.painted_row_offset(),
            "clear did not return to the visible page");
    for (size_t row = 0; row < 25; ++row) {
        const auto& cells = page->lines.at(row);
        for (size_t col = 0; col < 91; ++col)
            require(cells.at(col).text == native.substr(91 * row + col, 1),
                    "painted grid after clear differs from the child");
    }
}

int compare_clear_screen(const std::filesystem::path& exe, const std::filesystem::path& directory,
                         const std::filesystem::path& reference) {
    const auto fixture = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto cases = fixture.value("cases").toArray();
    require(cases.size() == 13 && fixture.value("matching_sessions_per_case").toInt() == 2 &&
            fixture.value("columns").toInt() == 91 && fixture.value("rows").toInt() == 25,
            "incomplete clear reference");
    termforge::qt::TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    int failures = 0;
    for (const auto item : cases) {
        const auto sample = item.toObject();
        const auto name = sample.value("id").toString();
        try {
            check_clear_case(exe, directory, sample);
        } catch (const std::exception& error) {
            std::cerr << "clear-screen case=" << name.toStdString() << " failed: " << error.what() << '\n';
            ++failures;
        }
    }
    require(!failures, "one or more clear-screen cases failed");
    std::cout << "{\"scenario\":\"local-clear\",\"cases\":13,\"immediate_key\":true,"
                 "\"native_grid\":true,\"history\":true,\"cleanup_verified\":true}\n";
    return 0;
}
