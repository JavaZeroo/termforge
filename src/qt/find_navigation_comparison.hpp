// Replay editor actions against a gated local Shell. Native grids and byte
// offsets were captured independently of the Qt search implementation.
int compare_find_navigation(const std::filesystem::path& exe, const std::filesystem::path& directory,
                            const std::filesystem::path& reference) {
    using termforge::qt::TerminalWidget;
    const auto fixture = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto groups = fixture.value("source_needle_rows").toObject();
    const auto cases = fixture.value("cases").toArray();
    const QStringList names{"park", "multi", "scan", "even", "reverse", "repeat", "func", "funcshift", "retype",
                            "shrink", "soft", "buttons", "instant", "quickshift", "quickf", "quickback"};
    require(cases.size() == names.size() && fixture.value("prefix_hex").toString() == "1b5b324a1b5b48" &&
            fixture.value("document_rows").toInt() == 79, "incomplete Find navigation fixture");
    TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    int checked = 0, positions = 0;
    for (qsizetype n = 0; n < cases.size(); ++n) {
        const auto sample = cases.at(n).toObject();
        const auto name = sample.value("name").toString();
        const auto steps = sample.value("steps").toArray();
        const auto hits = groups.value(sample.value("source").toString()).toArray();
        require(name == names.at(n) && !hits.empty() && steps.size() >= 8, "missing Find navigation actions");
        const auto workspace = directory / std::to_string(n);
        require(std::filesystem::create_directory(workspace), "cannot create Find navigation workspace");
        QByteArray source("\x1b[2J\x1b[H");
        std::array<int, 78> offsets{};
        for (int i = 0; i < 78; ++i) {
            // The editor counts one byte per line separator.
            offsets[i] = static_cast<int>(source.size()) - 7 - i;
            source += (hits.contains(i) ? "needle" : "row") + QByteArray::number(i);
            if (name == "soft") source += QByteArray(62, 'a');
            source += "\r\n";
        }
        source += "LIVE";
        write_binary(workspace / "sources.hex", source.toHex().toStdString() +
                     std::string(static_cast<size_t>(steps.size() - 1), '\n') + "21\n");
        SessionModel model;
        TerminalWidget terminal(model);
        const int margin = terminal.content_margin(), w = terminal.cell_width(), h = terminal.cell_height();
        const auto size = [&](int columns, int rows) {
            terminal.resize(2 * margin + columns * w, 3 * margin + (rows + 1) * h);
        };
        size(91, 25);
        terminal.show();
        terminal.activateWindow();
        terminal.setFocus();
        auto* field = terminal.findChild<QLineEdit*>(QStringLiteral("findQuery"));
        require(field && QTest::qWaitFor([&] { return terminal.hasFocus(); }, child_reply_timeout_ms) &&
                model.start(exe.wstring(), L"--gated-grid-child", workspace.wstring()) && model.uses_host_resize_maps(),
                "Find navigation child or focus failed");
        std::string replies;
        bool visible = false;
        for (qsizetype i = 0; i < steps.size(); ++i) {
            const auto spec = steps.at(i).toArray();
            const auto action = spec.at(0).toString();
            const int rows = spec.at(1).toInt(), target = spec.at(5).toInt(-1);
            const int top = spec.at(4).toInt(), columns = spec.at(8).toInt(), painted = spec.at(9).toInt();
            const auto cursor = std::to_string(spec.at(2).toInt()) + ";" + std::to_string(spec.at(3).toInt());
            require(spec.size() == 10 && columns > 0 && rows > 0 && top >= 0 && target >= -1 && target < 78,
                    "invalid Find navigation step");
            if (action == "short") size(91, 16);
            else if (action == "narrow") size(61, 25);
            else if (action == "wide") size(91, 25);
            else if (action == "home") QTest::keyClick(&terminal, Qt::Key_Home, Qt::ControlModifier | Qt::ShiftModifier);
            else if (action == "open") {
                QTest::keyClick(&terminal, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
                visible = true;
            } else if (action == "close") {
                QTest::keyClick(field, Qt::Key_Escape);
                visible = false;
            } else if (action == "type" || action == "row" || action.startsWith("instant")) {
                field->selectAll();
                QInputMethodEvent commit;
                commit.setCommitString(action == "row" ? QStringLiteral("row") : QStringLiteral("needle"));
                QApplication::sendEvent(field, &commit);
                if (action.startsWith("instant"))
                    QTest::keyClick(field, action.endsWith("f3") ? Qt::Key_F3 : Qt::Key_Return,
                                    action.contains("shift") ? Qt::ShiftModifier : Qt::NoModifier);
            } else if (action == "enter" || action == "shift-enter" || action == "f3" || action == "shift-f3") {
                QTest::keyClick(field, action.endsWith("f3") ? Qt::Key_F3 : Qt::Key_Return,
                                action.startsWith("shift") ? Qt::ShiftModifier : Qt::NoModifier);
            } else if (action == "alt-f3") QTest::keyClick(&terminal, Qt::Key_F3, Qt::AltModifier);
            else if (action == "left" || action == "right") {
                auto* button = terminal.findChild<QPushButton*>(action == "left" ? "findPrevious" : "findNext");
                require(button && button->isVisible(), "Find button missing");
                QTest::mouseClick(button, Qt::LeftButton);
            } else require((i == 0 && action == "base") || action == "idle" ||
                           (i + 1 == steps.size() && action == "write"), "unexpected Find navigation action");

            if (!QTest::qWaitFor([&] {
                const auto state = model.resize_state();
                return !state.pending && state.transport_columns == columns && model.screen().width() == columns && state.transport_rows == rows &&
                       model.screen().height() == rows && terminal.find_visible_for_test() == visible &&
                       (visible ? field->hasFocus() : terminal.hasFocus()) &&
                       terminal.find_search_status_for_test() != termforge::SearchStatus::running;
            }, child_reply_timeout_ms)) {
                std::cerr << name.toStdString() << '/' << i << " " << action.toStdString()
                          << " focus " << field->hasFocus() << " rows " << model.screen().height() << '\n';
                throw std::runtime_error("Find navigation, focus or resize did not settle");
            }
            const auto dimensions = std::to_string(columns) + "x" + std::to_string(rows);
            check_grid_receiver(model, workspace, name, std::to_string(i), dimensions, cursor, replies);
            if (visible && !field->text().isEmpty())
                require(terminal.find_search_status_for_test() == termforge::SearchStatus::complete,
                        "a cursor query invalidated a completed Find scan");
            const auto actual_top = terminal.history_state().top;
            const auto current = terminal.find_current_range_for_test();
            const auto range = current ? current : terminal.selection_range_for_test();
            const termforge::TextDocument document(model.screen());
            const auto rank = range ? document.index_of(range->begin.line_id) : std::nullopt;
            if (actual_top != static_cast<size_t>(top) ||
                (target >= 0 && (!rank || *rank != static_cast<size_t>(target)))) {
                std::cerr << name.toStdString() << '/' << i << " " << action.toStdString() << " expected top/hit "
                          << top << '/' << target << " actual " << actual_top << '/'
                          << (rank ? static_cast<int>(*rank) : -1) << '\n';
                throw std::runtime_error("Find reading position or selected source row changed");
            }
            if (target >= 0) {
                const auto literal = field->text().toStdString();
                require(range && document.valid(range->begin) && document.valid(range->end) &&
                        range->begin.line_id == range->end.line_id && range->begin.column == 0 &&
                        range->end.column == literal.size() && offsets.at(target) == spec.at(6).toInt() &&
                        offsets.at(target) + static_cast<int>(literal.size()) == spec.at(7).toInt() &&
                        document.line(*rank).projection.text.substr(0, literal.size()) == literal,
                        "Find editor UTF-8 offsets differ");
                if (!current) require(terminal.copy_selection().text == literal, "Find selection is not copyable");
                terminal.grab();
                const auto spans = current ? terminal.find_spans_for_test() : terminal.selection_spans();
                int observed = -1;
                for (const auto& span : spans) {
                    if (span.row < terminal.painted_row_offset()) continue;
                    const auto r = span.row - terminal.painted_row_offset();
                    if (r < static_cast<size_t>(rows) && span.column_begin == 0 && span.column_end == literal.size())
                        observed = static_cast<int>(r);
                }
                if (observed != painted) {
                    std::cerr << name.toStdString() << '/' << i << " expected highlight " << painted
                              << " observed " << observed << '\n';
                    throw std::runtime_error("Find highlight moved in the editor");
                }
                ++positions;
            }
            ++checked;
        }
        finish_grid_receiver(model, workspace, replies);
    }
    require(checked == 198 && positions == 152, "missing Find navigation position");
    std::cout << "{\"scenario\":\"find-navigation\",\"cases\":" << cases.size() << ",\"steps\":" << checked
              << ",\"positions\":" << positions << ",\"cleanup_verified\":true}\n";
    return 0;
}
