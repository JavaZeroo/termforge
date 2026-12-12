// A blank used for shaping must never enter the searchable or copied text.
int compare_isolated_mark_display(const std::filesystem::path& exe, const std::filesystem::path& directory,
                                  bool native_copy) {
    if (native_copy) require_hosted_clipboard();
    const std::string acute = "\xcc\x81";
    const std::string nbsp = "\xc2\xa0";
    const std::array<std::string, 3> rows{acute + "X", nbsp + acute + "Y", nbsp + "X"};
    std::string writes, replies, expected_input;
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto row = std::to_string(i + 1);
        writes += hex("\x1b[" + row + ";1H" + rows[i] + "\x1b[6n") + "\n";
        const auto reply = "\x1b[" + row + ";3R";
        replies += hex(reply) + "\n";
        expected_input += reply;
    }
    write_binary(directory / "sources.hex", writes);
    SessionModel model;
    require(model.resize(91, 25) && model.start(exe.wstring(), L"--live-copy-child", directory.wstring(),
                                               termforge::qt::tui_test::observe_input),
            "isolated mark child did not start");
    require(QTest::qWaitFor([&] { return model.finished() || std::filesystem::exists(directory / "copy-ready"); },
                            product_finish_timeout_ms) && model.running(), "isolated mark child did not reach copy");
    require(read_binary(directory / "replies.hex") == replies, "isolated mark or control moved the child cursor");
    require(termforge::qt::tui_test::input_bytes() == expected_input, "isolated mark reply bytes differ");
    const termforge::TextDocument document(model.screen());
    for (size_t i = 0; i < rows.size(); ++i)
        require(document.line(i).projection.text == rows[i], "isolated mark or control changed document text");

    termforge::qt::TerminalWidget terminal(model);
    prepare_mouse_grid(terminal);
    // The Find shortcut, like native Copy, is only accepted by the focused terminal.
    terminal.activateWindow();
    terminal.setFocus();
    require(QTest::qWaitFor([&] { return terminal.hasFocus(); }, child_reply_timeout_ms) && model.running(),
            "isolated mark shortcuts require a focused live session");
    const int w = terminal.cell_width(), h = terminal.cell_height(), margin = terminal.content_margin();
    const auto image = terminal.grab().toImage();
    const auto cell = [&](int row, int column) {
        const auto scale = image.devicePixelRatio();
        return image.copy(qRound((margin + column * w) * scale), qRound((margin + row * h) * scale),
                          qRound(w * scale), qRound(h * scale));
    };
    require(cell(0, 0) == cell(1, 0) && cell(0, 0) != cell(2, 0),
            "isolated mark did not paint the same ink as an accent on a blank");
    require(cell(0, 1) == cell(2, 1) && cell(0, 1) != cell(2, 0), "isolated mark changed adjacent X");
    for (int columns : {1, 2}) {
        const QPointF start(margin + 1, margin + h / 2);
        const QPointF end(start.x() + columns * w, start.y());
        QMouseEvent press(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&terminal, &press);
        QApplication::sendEvent(&terminal, &move);
        QApplication::sendEvent(&terminal, &release);
        const auto copy = terminal.copy_selection();
        const auto& expected = columns == 1 ? acute : rows[0];
        require(copy.status == termforge::SelectionCopyStatus::ok && copy.text == expected,
                "isolated mark drag changed the source");
        if (native_copy) check_native_shortcut_copy(terminal, QString::fromStdString(expected));
    }
    QTest::keyClick(&terminal, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
    auto* field = terminal.findChild<QLineEdit*>(QStringLiteral("findQuery"));
    require(field && terminal.find_visible_for_test(), "isolated mark Find did not open");
    field->selectAll();
    QInputMethodEvent input;
    input.setCommitString(QString::fromStdString(rows[0]));
    QApplication::sendEvent(field, &input);
    require(field->text().toStdString() == rows[0] && QTest::qWaitFor([&] {
        return terminal.find_search_status_for_test() == termforge::SearchStatus::complete;
    }, child_reply_timeout_ms), "isolated mark Find did not finish");
    QTest::keyClick(field, Qt::Key_Return);
    const auto match = terminal.find_current_range_for_test();
    require(terminal.find_match_count_for_test() == 1 && match && document.index_of(match->begin.line_id) == 0 &&
            match->end.line_id == match->begin.line_id && match->begin.column == 0 && match->end.column == 2,
            "isolated mark Find did not cover the two source cells");
    terminal.grab();
    const auto spans = terminal.find_spans_for_test();
    require(spans.size() == 1 && spans[0].row == 0 && spans[0].column_begin == 0 && spans[0].column_end == 2,
            "isolated mark Find painted the wrong range");
    QTest::keyClick(field, Qt::Key_Escape);
    require(!terminal.find_visible_for_test() && terminal.hasFocus() &&
            termforge::qt::tui_test::input_bytes() == expected_input,
            "isolated mark Find lost terminal focus or sent local shortcuts to the child");
    write_binary(directory / "copy-done", "");
    require(QTest::qWaitFor([&] { return model.finished(); }, product_finish_timeout_ms) &&
            model.error().isEmpty() && model.natural_exit() && model.exit_code() == 0 && model.output_eof() &&
            model.cleanup_verified() && !model.active_processes_after(), "isolated mark child lifecycle failed");
    std::cout << "{\"schema\":\"termforge-isolated-mark-v1\",\"child_replies\":3,\"selections\":2,"
                 "\"native_copies\":" << (native_copy ? 2 : 0) << ",\"find_columns\":[0,2]}\n";
    return 0;
}
