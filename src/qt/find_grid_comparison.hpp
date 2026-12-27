void check_find_receiver(SessionModel& model, const std::filesystem::path& workspace,
                         const QString& scenario, const std::string& id, const std::string& dimensions,
                         const std::string& cursor, std::string& replies) {
    write_binary(workspace / ("release-" + id), "");
    require(QTest::qWaitFor([&] { return std::filesystem::exists(workspace / ("done-" + id)); },
                            child_reply_timeout_ms), "Find grid child did not complete the step");
    const auto actual_cursor = read_binary(workspace / ("cursor-" + id));
    if (actual_cursor != cursor || read_binary(workspace / ("size-" + id)) != dimensions) {
        std::cerr << scenario.toStdString() << '/' << id << " expected native " << cursor
                  << " observed " << actual_cursor << '\n';
        throw std::runtime_error("native Find cursor or window differs");
    }
    const auto& screen = model.screen();
    require(std::to_string(screen.row + 1) + ";" + std::to_string(screen.column + 1) == cursor,
            "Qt Find cursor and native cursor differ");
    replies += QByteArray::fromStdString("\x1b[" + cursor + 'R').toHex().toStdString() + '\n';
}

void finish_find_receiver(SessionModel& model, const std::filesystem::path& workspace, const std::string& replies) {
    require(QTest::qWaitFor([&] { return model.finished(); }, child_reply_timeout_ms) && model.error().isEmpty() &&
            model.exit_code() == 0 && model.natural_exit() && model.output_eof() &&
            model.cleanup_verified() && !model.active_processes_after(), "Find grid lifecycle failed");
    require(read_binary(workspace / "replies.hex") == replies, "Find leaked input or sent an incorrect application CPR");
}

// A native consistency check, independent of the original character-only
// fixture. Include trailing blanks, an empty row below all the text, and
// an empty row below the cursor. A plain-text-only map loses those runs.
void check_find_attributes(const std::filesystem::path& exe, const std::filesystem::path& workspace) {
    using termforge::qt::TerminalWidget;
    require(std::filesystem::create_directory(workspace), "cannot create attribute test workspace");
    const std::string source =
        "\x1b[3;4HPrefix\x1b[42m    \x1b[0m"
        "\x1b[5;12H\x1b[44m     \x1b[0m"
        "\x1b[7;31H\x1b[42m    \x1b[0m"
        "\x1b[20;3H\x1b[44m    \x1b[0m\x1b[8;12H";
    write_binary(workspace / "sources.hex", hex(source) + "\n\n\n\n\n");
    SessionModel model;
    TerminalWidget terminal(model);
    const int margin = terminal.content_margin(), w = terminal.cell_width(), h = terminal.cell_height();
    const auto size = [&](int columns) {
        terminal.resize(2 * margin + columns * w, 3 * margin + 26 * h);
    };
    size(91);
    terminal.show();
    terminal.activateWindow();
    terminal.setFocus();
    auto* field = terminal.findChild<QLineEdit*>(QStringLiteral("findQuery"));
    require(field && QTest::qWaitFor([&] { return terminal.hasFocus(); }, child_reply_timeout_ms),
            "attribute test requires terminal focus");
    require(model.start(exe.wstring(), L"--cell-grid-child", workspace.wstring()) && model.uses_host_resize_maps(),
            "cannot start native attribute receiver");
    std::string replies;
    for (int step = 0; step < 5; ++step) {
        const int columns = step == 2 ? 61 : 91;
        const int rows = (step == 0 || step == 4) ? 25 : 23;
        const auto id = std::to_string(step);
        std::cerr << "Find attribute grid " << id << ' ' << columns << 'x' << rows << '\n';
        if (step == 1) QTest::keyClick(&terminal, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        if (step == 2 || step == 3) size(columns);
        if (step == 4) QTest::keyClick(field, Qt::Key_Escape);
        const bool settled = QTest::qWaitFor([&] {
            const auto state = model.resize_state();
            return !state.pending && state.transport_columns == columns && state.transport_rows == rows &&
                   model.screen().width() == columns && model.screen().height() == rows &&
                   (rows == 25 ? terminal.hasFocus() : field->hasFocus());
        }, child_reply_timeout_ms);
        if (!settled) {
            const auto state = model.resize_state();
            std::cerr << "requested " << state.requested_columns << 'x' << state.requested_rows
                      << " transport " << state.transport_columns << 'x' << state.transport_rows
                      << " model " << model.screen().width() << 'x' << model.screen().height()
                      << " history " << model.screen().scrollback_lines()
                      << " field focus " << field->hasFocus() << '\n';
            throw std::runtime_error("attribute grid resize or focus did not settle");
        }
        check_find_receiver(model, workspace, "attributes", id,
                            std::to_string(columns) + "x" + std::to_string(rows), "8;12", replies);
        terminal.refresh_session();
        terminal.grab();
        const auto& screen = model.screen();
        require(terminal.painted_page() && !terminal.painted_row_offset() && !screen.scrollback_lines(),
                "Find created a spurious history row or hid the native grid");
        QJsonArray expected;
        expected.append(QJsonArray{2, "   Prefix"});
        check_native_page(screen, *terminal.painted_page(), read_binary(workspace / ("cells-" + id)), expected);
        for (int r = 0; r < rows; ++r) {
            const auto& line = screen.visible_lines().at(r);
            for (int c = 0; c < columns; ++c) {
                const bool green = (r == 2 && c >= 9 && c < 13) || (r == 6 && c >= 30 && c < 34);
                const bool blue = (r == 4 && c >= 11 && c < 16) || (r == 19 && c >= 2 && c < 6);
                if (line.at(c).style.bg != (green ? 2 : blue ? 4 : -1)) {
                    std::cerr << "unexpected color at " << r + 1 << ',' << c + 1 << '\n';
                    throw std::runtime_error("blank attribute run changed during Find");
                }
            }
        }
    }
    finish_find_receiver(model, workspace, replies);
}

// The original local Shell's Win32 viewport is the oracle for the application.
// Telnet DSR is recorded separately, including cases where the two differ.
int compare_find_grid(const std::filesystem::path& exe, const std::filesystem::path& directory,
                      const std::filesystem::path& reference) {
    using termforge::qt::TerminalWidget;
    const auto fixture = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto cases = fixture.value("cases").toArray();
    const auto sources = fixture.value("shell_output_hex").toArray();
    const auto screens = fixture.value("shell_nonempty_rows_zero_based").toArray();
    const QStringList names{"tail", "base", "rows", "flow", "resize", "query", "margin", "alt", "short", "medium"};
    require(cases.size() == names.size() && !sources.isEmpty() && !screens.isEmpty() &&
            fixture.value("shell_extra_input").toString() == "" && fixture.value("query").toString() == "needle",
            "incomplete Find grid fixture");
    TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    int checked = 0, queries = 0;
    for (qsizetype n = 0; n < cases.size(); ++n) {
        const auto sample = cases.at(n).toObject();
        const auto steps = sample.value("steps").toArray();
        const auto scenario = sample.value("name").toString();
        QStringList actions{"base", "open", "idle", "close", "open", "close", "write"};
        if (scenario == "short" || scenario == "medium") actions.insert(1, scenario);
        if (scenario == "resize") { actions[2] = "narrow"; actions.insert(3, "wide"); }
        if (scenario == "query") actions[2] = "find";
        if (scenario == "alt") actions.push_back("restore");
        require(scenario == names.at(n) && steps.size() == actions.size(), "missing Find grid stages");
        const auto workspace = directory / std::to_string(checked);
        require(std::filesystem::create_directory(workspace), "cannot create Find grid workspace");
        std::string writes;
        for (const auto row : steps) {
            const auto spec = row.toArray();
            const int index = spec.at(5).toInt(-1);
            require(spec.size() == 9 && index >= 0 && index < sources.size(), "invalid Find grid phase");
            const auto bytes = sources.at(index).toString().toLatin1();
            require(QByteArray::fromHex(bytes).toHex() == bytes, "invalid Find grid write");
            writes += bytes.toStdString() + '\n';
        }
        write_binary(workspace / "sources.hex", writes);
        SessionModel model;
        TerminalWidget terminal(model);
        const int margin = terminal.content_margin(), w = terminal.cell_width(), h = terminal.cell_height();
        const auto resize = [&](int columns, int rows) {
            terminal.resize(2 * margin + columns * w, 3 * margin + (rows + 1) * h);
        };
        resize(91, 25);
        terminal.show();
        terminal.activateWindow();
        terminal.setFocus();
        auto* field = terminal.findChild<QLineEdit*>(QStringLiteral("findQuery"));
        auto* panel = terminal.findChild<QFrame*>(QStringLiteral("findPanel"));
        require(field && panel && QTest::qWaitFor([&] { return terminal.hasFocus(); }, child_reply_timeout_ms),
                "Find test requires a focused terminal");
        require(model.start(exe.wstring(), L"--gated-grid-child", workspace.wstring()), "Find grid receiver failed");
        require(model.uses_host_resize_maps(), "Find grid requires fixed ConPTY");
        bool visible = false;
        std::string replies;
        for (qsizetype i = 0; i < steps.size(); ++i) {
            const auto row = steps.at(i).toArray();
            const auto action = row.at(0).toString();
            const int columns = row.at(1).toInt(), rows = row.at(2).toInt();
            const int editor_rows = row.at(8).toInt();
            require(action == actions.at(i) && columns > 0 && editor_rows > 0 && editor_rows <= rows,
                    "unexpected Find action or editor size");
            const auto cursor = std::to_string(row.at(3).toInt()) + ";" + std::to_string(row.at(4).toInt());
            const auto dimensions = std::to_string(columns) + "x" + std::to_string(rows);
            const auto id = std::to_string(i);
            if (action == "open") {
                QTest::keyClick(&terminal, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
                visible = true;
            } else if (action == "close") {
                QTest::keyClick(field, Qt::Key_Escape);
                visible = false;
            } else if (action == "find") {
                field->selectAll();
                QTest::keyClicks(field, fixture.value("query").toString());
                require(QTest::qWaitFor([&] {
                    return terminal.find_search_status_for_test() == termforge::SearchStatus::complete;
                }, child_reply_timeout_ms), "Find grid scan did not complete");
                QTest::keyClick(field, Qt::Key_Return);
                ++queries;
            } else if (action == "narrow" || action == "wide") resize(columns, 25);
            else if (action == "short" || action == "medium") resize(91, rows);
            else require(action == "base" || action == "idle" || action == "write" || action == "restore",
                         "unknown Find transition");
            require(terminal.find_visible_for_test() == visible, "Find visibility differs");
            const auto requested = model.resize_state();
            if (requested.requested_columns != columns || requested.requested_rows != rows) {
                std::cerr << scenario.toStdString() << '/' << id << " expected " << dimensions
                          << " requested " << requested.requested_columns << 'x' << requested.requested_rows << '\n';
                throw std::runtime_error("Find did not reserve the observed terminal grid");
            }
            require(QTest::qWaitFor([&] {
                const auto actual = model.resize_state();
                return !actual.pending && actual.transport_columns == columns && actual.transport_rows == rows &&
                       model.screen().width() == columns && model.screen().height() == rows &&
                       (visible ? field->hasFocus() : terminal.hasFocus());
            }, child_reply_timeout_ms), "Find focus or native resize did not settle");
            if (visible)
                require((panel->geometry().top() - margin) / h == editor_rows &&
                        panel->geometry().bottom() < terminal.height() && field->width() >= w && field->height() > 0,
                        "Find editor height or query field geometry differs");
            if (scenario == "query" && action == "close") {
                const auto copy = terminal.copy_selection();
                require(copy.status == termforge::SelectionCopyStatus::ok &&
                        copy.text == fixture.value("query_selected").toString().toUtf8().toStdString(),
                        "Find selection did not survive grid restoration");
            }
            check_find_receiver(model, workspace, scenario, id, dimensions, cursor, replies);
            const auto& screen = model.screen();
            QJsonArray observed;
            for (int r = 0; r < rows; ++r) {
                const auto text = termforge::qt::tui_test::row_text(screen.visible_lines()[r]);
                if (!text.empty()) observed.append(QJsonArray{r, QString::fromStdString(text)});
            }
            const int index = row.at(6).toInt(-1);
            require(index >= 0 && index < screens.size(), "missing captured Find screen");
            if (observed != screens.at(index).toArray()) {
                std::cerr << scenario.toStdString() << '/' << id << " rows "
                          << QJsonDocument(observed).toJson(QJsonDocument::Compact).constData() << '\n';
                throw std::runtime_error("Find changed visible shell text");
            }
            ++checked;
        }
        finish_find_receiver(model, workspace, replies);
    }
    require(queries == 1 && checked == 74, "missing Find query and close control");
    TerminalWidget::setHistoryScrollbarEnabledForTest(true);
    check_find_attributes(exe, directory / "attributes");
    std::cout << "{\"scenario\":\"find-grid\",\"cases\":" << cases.size() << ",\"steps\":" << checked
              << ",\"attribute_steps\":5,\"cleanup_verified\":true}\n";
    return 0;
}
