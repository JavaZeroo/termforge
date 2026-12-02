// This test uses the original's row text and mouse output as separate oracles.
// selectLine() selects a different range from a mouse triple click after reflow.
int compare_retained_emoji(const std::filesystem::path& exe, const std::filesystem::path& directory,
                           const std::filesystem::path& reference) {
    const auto record = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto phases = record.value("phases").toArray();
    require(phases.size() == 5 && record.value("rows").toArray().size() == 4, "incomplete retained emoji fixture");
    std::string sources, expected_replies;
    for (const auto item : phases) {
        const auto phase = item.toObject();
        const auto literal = phase.value("sent_hex").toString().toLatin1();
        auto bytes = QByteArray::fromHex(literal);
        require(bytes.endsWith("\x1b[6n") && bytes.toHex() == literal, "invalid retained emoji write");
        bytes.chop(4);  // The gated child appends its CPR query.
        sources += bytes.toHex().toStdString() + "\n";
        expected_replies += phase.value("reply_hex").toString().toStdString() + "\n";
    }
    write_binary(directory / "sources.hex", sources);
    using termforge::qt::TerminalWidget;
    SessionModel model;
    TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    TerminalWidget terminal(model);
    const int margin = terminal.content_margin(), w = terminal.cell_width(), h = terminal.cell_height();
    const auto resize_widget = [&](int columns) { terminal.resize(2 * margin + columns * w, 3 * margin + 26 * h); };
    resize_widget(91);
    terminal.show();
    require(model.start(exe.wstring(), L"--retained-emoji-child", directory.wstring()),
            "retained emoji child launch failed");
    const auto wait = [&](auto predicate, const char* failure) {
        QElapsedTimer timer;
        timer.start();
        while (!predicate() && model.error().isEmpty() && timer.elapsed() < 4000) QTest::qWait(3);
        require(predicate(), failure);
    };
    quint64 time = 1000;
    int mouse_checks = 0;
    for (int index = 0; index < phases.size(); ++index) {
        const auto phase = phases.at(index).toObject();
        const auto grid = phase.value("grid").toArray();
        const int width = index == 2 ? 61 : 91;
        require(grid == QJsonArray{width,25}, "wrong retained emoji phase grid");
        resize_widget(width);
        wait([&] {
            const auto state = model.resize_state();
            return !state.pending && state.transport_columns == width && state.transport_rows == 25 &&
                   model.screen().width() == width && model.screen().height() == 25;
        }, "retained emoji resize did not settle");
        const auto id = std::to_string(index);
        write_binary(directory / ("release-" + id), "");
        wait([&] {return std::filesystem::exists(directory / ("done-" + id));}, "retained emoji child phase failed");
        require(read_binary(directory / ("size-" + id)) == std::to_string(width) + "x25",
                "real child grid differs from the reference");
        const auto selected = phase.value("mouse_triple").toArray();
        require(selected.size() == 4, "missing original mouse selections");
        const auto& screen = model.screen();
        require(index == 0 || screen.scrollback_lines() >= 6, "the marked rows did not enter scrollback");
        const termforge::TextDocument document(screen);
        QTest::keyClick(&terminal, Qt::Key_Home, Qt::ControlModifier | Qt::ShiftModifier);
        terminal.refresh_session();
        terminal.grab();
        const auto& page = terminal.painted_page();
        require(page && page->mapping.columns() == static_cast<size_t>(width), "retained emoji window grid missing");
        for (const auto item : selected) {
            const auto mouse = item.toObject();
            const int row = mouse.value("row").toInt(-1);
            const auto source = mouse.value("selected").toString().toUtf8().toStdString();
            require(row >= 2 && row <= 5 && document.line(row).projection.text == source &&
                    phase.value("nonempty").toObject().value(QString::number(row)).toString().toUtf8().toStdString() == source,
                    "retained emoji source bytes differ from original line text");
            const auto label = source.substr(0, 4);
            size_t visual = terminal.painted_row_offset();
            for (; visual < page->lines.size(); ++visual)
                if (termforge::project_line(page->lines[visual]).text.compare(0, label.size(), label) == 0) break;
            require(visual < page->lines.size() && visual - terminal.painted_row_offset() < 25,
                    "could not locate retained label on the displayed page");
            const auto y = static_cast<int>(visual - terminal.painted_row_offset());
            const QPointF point(margin + w + 1, margin + y * h + h / 2);
            mouse_click(terminal, QEvent::MouseButtonPress, point, time);
            mouse_click(terminal, QEvent::MouseButtonDblClick, point, time + 4);
            mouse_click(terminal, QEvent::MouseButtonPress, point, time + 8);
            time += static_cast<quint64>(QGuiApplication::styleHints()->mouseDoubleClickInterval()) + 100;
            const auto copy = terminal.copy_selection();
            require(copy.status == termforge::SelectionCopyStatus::ok && copy.text == source,
                    "triple click on the history page changed retained emoji bytes");
            const auto spans = terminal.selection_spans();
            require(!spans.empty() && spans.front().row == visual && spans.back().row == visual + (index == 2 ? 1u : 0u),
                    "selected emoji source did not highlight all its displayed rows");
            ++mouse_checks;
        }
        QTest::keyClick(&terminal, Qt::Key_End, Qt::ControlModifier | Qt::ShiftModifier);
        const auto live = index == 0 ? "L>" : index == 4 ? "LIVE!" : "LIVE";
        require(std::any_of(screen.visible_lines().begin(), screen.visible_lines().end(), [&](const auto& line) {
                    return termforge::project_line(line).text == live;
                }), "live marker or its next write differs");
    }
    wait([&] {return model.finished();}, "retained emoji child did not finish");
    require(model.natural_exit() && model.exit_code() == 0 && model.output_eof() &&
            model.cleanup_verified() && !model.active_processes_after(), "retained emoji cleanup failed");
    require(read_binary(directory / "replies.hex") == expected_replies, "real child received a different CPR");
    std::cout << "{\"scenario\":\"retained-emoji-history\",\"phases\":5,\"mouse_checks\":" << mouse_checks
              << ",\"cleanup_verified\":true}\n";
    return 0;
}
