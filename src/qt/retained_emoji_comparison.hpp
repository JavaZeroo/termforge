// Long mark sequences use a compact, hash-checked representation of the
// peer writes and the four identical line/selection samples in all five phases.
QJsonArray retained_mark_phases(const QJsonObject& record) {
    const auto rows = record.value("rows").toArray();
    const auto phases = record.value("phases").toArray();
    require(rows.size() == 4 && phases.size() == 5, "incomplete retained mark reference");
    QByteArray setup("\x1b[2J\x1b[H");
    QJsonArray selected;
    QJsonObject lines;
    for (int i = 0; i < rows.size(); ++i) {
        const auto row = rows.at(i).toObject();
        const int count = row.value("acute_marks").toInt(-1);
        require(count == (i == 0 ? 17 : 4096), "invalid original mark count");
        const QByteArray text = "TF" + QByteArray::number(i) + "|" + QByteArray(55, 'a') + "|" +
                                row.value("base").toString().toUtf8() + QByteArray("\xcc\x81").repeated(count) +
                                row.value("final_mark").toString().toUtf8() + "|Z";
        const auto range = row.value("mouse_range").toArray();
        require(text.size() == row.value("utf8_bytes").toInt() && range.size() == 2 &&
                range.at(1).toInt() - range.at(0).toInt() == text.size() &&
                QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex() ==
                    row.value("line_and_selection_sha256").toString().toLatin1(),
                "reconstructed mark row differs from recorded text or mouse selection");
        const auto body = QString::fromUtf8(text);
        lines.insert(QString::number(i + 2), body);
        selected.append(QJsonObject{{"row", i + 2}, {"selected", body}});
        setup += "\x1b[" + QByteArray::number(i + 3) + ";1H" + text;
    }
    setup += "\x1b[25;1HL>";
    const std::array<QByteArray, 5> writes{setup, QByteArray("\r\n").repeated(8) + "LIVE", "", "", "!"};
    QJsonArray result;
    for (int i = 0; i < phases.size(); ++i) {
        auto phase = phases.at(i).toObject();
        const QByteArray request = writes.at(i) + "\x1b[6n";
        require(QCryptographicHash::hash(request, QCryptographicHash::Sha256).toHex() ==
                    phase.value("sent_sha256").toString().toLatin1(), "retained mark peer write hash mismatch");
        phase.insert("sent_hex", QString::fromLatin1(request.toHex()));
        phase.insert("nonempty", lines);
        phase.insert("mouse_triple", selected);
        result.append(phase);
    }
    return result;
}

void find_retained_mark_suffix(termforge::qt::TerminalWidget& terminal, const termforge::TextDocument& document,
                               const QJsonObject& reference, bool wrapped) {
    const auto query = QByteArray::fromHex(reference.value("query_hex").toString().toLatin1());
    const auto bytes = reference.value("document_byte_range").toArray();
    require(query.size() == 6 && bytes.size() == 2 && bytes[1].toInt() - bytes[0].toInt() == query.size() &&
            QByteArray::fromStdString(document.line(5).projection.text).endsWith(query), "invalid Find reference");
    QTest::keyClick(&terminal, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
    auto* field = terminal.findChild<QLineEdit*>(QStringLiteral("findQuery"));
    require(field && terminal.find_visible_for_test(), "retained Find field did not open");
    field->selectAll();
    QInputMethodEvent input;
    input.setCommitString(QString::fromUtf8(query));
    QApplication::sendEvent(field, &input);
    require(field->text().toUtf8() == query && QTest::qWaitFor([&] {
                return terminal.find_search_status_for_test() == termforge::SearchStatus::complete;
            }, child_reply_timeout_ms), "retained Find query did not complete");
    QTest::keyClick(field, Qt::Key_Return);
    const auto match = terminal.find_current_range_for_test();
    require(terminal.find_match_count_for_test() == 1 && match &&
            document.index_of(match->begin.line_id) == 5 && match->end.line_id == match->begin.line_id &&
            match->begin.column == 60 && match->end.column == 64, "Find lost the marked history suffix");
    terminal.grab();
    const auto spans = terminal.find_spans_for_test();
    require(spans.size() == (wrapped ? 2u : 1u) && spans.front().column_begin == 60 &&
            spans.front().column_end == (wrapped ? 61u : 64u), "Find highlighted the wrong base cell");
    if (wrapped) require(spans.back().row == spans.front().row + 1 && spans.back().column_begin == 0 &&
                         spans.back().column_end == 3, "Find missed the continuation or suffix after wrap");
    QTest::keyClick(field, Qt::Key_Escape);
    require(!terminal.find_visible_for_test(), "retained Find did not close");
}

// This test uses the original's row text and mouse output as separate oracles.
// selectLine() selects a different range from a mouse triple click after reflow.
int compare_retained_rows(const std::filesystem::path& exe, const std::filesystem::path& directory,
                          const std::filesystem::path& reference, bool long_marks, bool native_copy) {
    if (native_copy) require_hosted_clipboard();
    const auto record = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto phases = long_marks ? retained_mark_phases(record) : record.value("phases").toArray();
    require(phases.size() == 5 && record.value("rows").toArray().size() == 4, "incomplete retained Unicode fixture");
    std::string sources, expected_replies;
    for (const auto item : phases) {
        const auto phase = item.toObject();
        const auto literal = phase.value("sent_hex").toString().toLatin1();
        auto bytes = QByteArray::fromHex(literal);
        require(bytes.endsWith("\x1b[6n") && bytes.toHex() == literal, "invalid retained Unicode write");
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
    if (native_copy) {
        terminal.activateWindow();
        terminal.setFocus();
        require(QTest::qWaitFor([&] { return terminal.hasFocus(); }, child_reply_timeout_ms),
                "retained mark clipboard shortcut requires a focused session");
    }
    require(model.start(exe.wstring(), L"--gated-grid-child", directory.wstring()),
            "retained Unicode child launch failed");
    const auto wait = [&](auto predicate, const char* failure) {
        QElapsedTimer timer;
        timer.start();
        while (!predicate() && model.error().isEmpty() && timer.elapsed() < 4000) QTest::qWait(3);
        require(predicate(), failure);
    };
    quint64 time = 1000;
    int mouse_checks = 0, clipboard_checks = 0;
    std::string cursor_trace;
    for (int index = 0; index < phases.size(); ++index) {
        const auto phase = phases.at(index).toObject();
        const auto grid = phase.value("grid").toArray();
        const int width = index == 2 ? 61 : 91;
        require(grid == QJsonArray{width,25}, "wrong retained Unicode phase grid");
        resize_widget(width);
        wait([&] {
            const auto state = model.resize_state();
            return !state.pending && state.transport_columns == width && state.transport_rows == 25 &&
                   model.screen().width() == width && model.screen().height() == 25;
        }, "retained Unicode resize did not settle");
        const auto id = std::to_string(index);
        write_binary(directory / ("release-" + id), "");
        wait([&] {return std::filesystem::exists(directory / ("done-" + id));}, "retained Unicode child phase failed");
        require(read_binary(directory / ("size-" + id)) == std::to_string(width) + "x25",
                "real child grid differs from the reference");
        const auto selected = phase.value("mouse_triple").toArray();
        require(selected.size() == 4, "missing original mouse selections");
        const auto& screen = model.screen();
        cursor_trace += " " + std::to_string(width) + "x25 core=" + std::to_string(screen.row + 1) + ";" +
                        std::to_string(screen.column + 1) + " native=" + read_binary(directory / ("cursor-" + id));
        require(index == 0 || screen.scrollback_lines() >= 6, "the marked rows did not enter scrollback");
        if (long_marks) require(screen.grapheme_overflows() == 1, "resize lost or repeated the mark spill");
        const termforge::TextDocument document(screen);
        QTest::keyClick(&terminal, Qt::Key_Home, Qt::ControlModifier | Qt::ShiftModifier);
        terminal.refresh_session();
        terminal.grab();
        const auto& page = terminal.painted_page();
        require(page && page->mapping.columns() == static_cast<size_t>(width), "retained Unicode window grid missing");
        for (const auto item : selected) {
            const auto mouse = item.toObject();
            const int row = mouse.value("row").toInt(-1);
            const auto source = mouse.value("selected").toString().toUtf8().toStdString();
            require(row >= 2 && row <= 5 && document.line(row).projection.text == source &&
                    phase.value("nonempty").toObject().value(QString::number(row)).toString().toUtf8().toStdString() == source,
                    "retained Unicode source bytes differ from original line text");
            const auto label = source.substr(0, 4);
            size_t visual = terminal.painted_row_offset();
            for (; visual < page->lines.size(); ++visual)
                if (termforge::project_line(page->lines[visual]).text.compare(0, label.size(), label) == 0) break;
            require(visual < page->lines.size() && visual - terminal.painted_row_offset() < 25,
                    "could not locate retained label on the displayed page");
            if (long_marks && row == 5) {
                const auto& base = page->lines.at(visual).at(60);
                const auto& fragment = index == 2 ? page->lines.at(visual + 1).at(0) : page->lines.at(visual).at(61);
                require(base.marks == 4096 && base.width == 1 && !base.grapheme_fragment &&
                        fragment.grapheme_fragment && fragment.text == "\xcc\xa7",
                        "base and continuation lost their source cells across the display boundary");
            }
            const auto y = static_cast<int>(visual - terminal.painted_row_offset());
            const QPointF point(margin + w + 1, margin + y * h + h / 2);
            mouse_click(terminal, QEvent::MouseButtonPress, point, time);
            mouse_click(terminal, QEvent::MouseButtonDblClick, point, time + 4);
            mouse_click(terminal, QEvent::MouseButtonPress, point, time + 8);
            time += static_cast<quint64>(QGuiApplication::styleHints()->mouseDoubleClickInterval()) + 100;
            const auto copy = terminal.copy_selection();
            require(copy.status == termforge::SelectionCopyStatus::ok && copy.text == source,
                    "triple click on the history page changed retained Unicode bytes");
            if (native_copy && (index == 2 || index == 3)) {
                require(model.running(), "child exited before the history clipboard check");
                check_native_shortcut_copy(terminal, QString::fromStdString(source));
                ++clipboard_checks;
            }
            const auto spans = terminal.selection_spans();
            require(!spans.empty() && spans.front().row == visual && spans.back().row == visual + (index == 2 ? 1u : 0u),
                    "selected Unicode source did not highlight all its displayed rows");
            ++mouse_checks;
        }
        if (long_marks)
            find_retained_mark_suffix(terminal, document, record.value("find").toObject(), index == 2);
        QTest::keyClick(&terminal, Qt::Key_End, Qt::ControlModifier | Qt::ShiftModifier);
        const auto live = index == 0 ? "L>" : index == 4 ? "LIVE!" : "LIVE";
        require(std::any_of(screen.visible_lines().begin(), screen.visible_lines().end(), [&](const auto& line) {
                    return termforge::project_line(line).text == live;
                }), "live marker or its next write differs");
    }
    wait([&] {return model.finished();}, "retained Unicode child did not finish");
    require(model.natural_exit() && model.exit_code() == 0 && model.output_eof() &&
            model.cleanup_verified() && !model.active_processes_after(), "retained Unicode cleanup failed");
    const auto received = read_binary(directory / "replies.hex");
    if (received != expected_replies) {
        std::cerr << "retained cursor expected:\n" << expected_replies << "child:\n" << received
                  << "phase endpoints:" << cursor_trace << '\n';
        throw std::runtime_error("real child received a different CPR");
    }
    std::cout << "{\"scenario\":\"" << (long_marks ? "retained-marks-history" : "retained-emoji-history")
              << "\",\"phases\":5,\"mouse_checks\":" << mouse_checks
              << ",\"native_clipboard_checks\":" << clipboard_checks << ",\"find_checks\":" << (long_marks ? phases.size() : 0)
              << ",\"cleanup_verified\":true}\n";
    return 0;
}
