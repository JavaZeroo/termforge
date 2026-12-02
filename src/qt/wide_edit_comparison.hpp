// Included inside the query-reply test. The peer fixture is the text/CPR oracle;
// independently check the post-edit grid and the text copied by Qt mouse events.
struct WideEditPhase {
    QString body;
    int marks, row, cursor;
    std::string source, reply;
    bool edited;
};

std::vector<WideEditPhase> wide_edit_phases(const QJsonObject& record) {
    const auto cases = record.value("cases").toArray();
    require(cases.size() == 18 && record.value("reference").toObject().value("grid").toArray() == QJsonArray{91,25},
            "wrong wide-edit reference");
    std::vector<WideEditPhase> phases;
    const std::array<const char*, 9> selected{"ich-before-wide-0", "ich-before-wide-17", "ich-before-wide-4096",
        "dch-before-wide-0", "dch-before-wide-17", "dch-before-wide-4096", "ich-right-full",
        "ich-on-trail", "ich-right-trail"};
    for (const auto label : selected) {
        const auto hit = std::find_if(cases.begin(), cases.end(), [&](const auto& item) {
            return item.toArray().at(0).toString() == QLatin1String(label);
        });
        require(hit != cases.end(), "missing wide-edit case");
        const auto item = (*hit).toArray();
        const int row = item.at(1).toInt(), at = item.at(5).toInt();
        const auto prefix = QStringLiteral("TF%1|").arg(row, 2, 10, QLatin1Char('0')) + QString(77, QLatin1Char('.'));
        for (const bool edited : {false, true}) {
            const auto body = prefix + item.at(edited ? 7 : 2).toString();
            const int marks = item.at(edited ? 8 : 3).toInt(-1);
            const auto cpr = item.at(edited ? 9 : 4).toArray();
            const bool discarded = edited && std::string_view(label) == "ich-right-trail";
            require(body.count(QChar(0x754c)) == (discarded ? 0 : 1) && marks >= 0 && marks <= 4096 &&
                    (!discarded || marks == 0) && cpr.size() == 2 &&
                    cpr.at(0).toInt() == row && cpr.at(1).toInt() >= 1 && cpr.at(1).toInt() <= 91,
                    "bad wide-edit row or cursor");
            auto expanded = body;
            if (marks) expanded.insert(body.indexOf(QChar(0x754c)) + 1, QString(marks, QChar(0x0301)));
            const auto utf8 = expanded.toUtf8();
            if (edited)
                require(QCryptographicHash::hash(utf8.mid(82), QCryptographicHash::Sha256).toHex() ==
                            item.at(10).toString().toLatin1(), "wide-edit text differs from the observed UTF-8 hash");
            const auto cup = "\x1b[" + std::to_string(row) + ";" + std::to_string(edited ? at : 1) + "H";
            phases.push_back({body, marks, row, cpr.at(1).toInt(),
                cup + (edited ? "\x1b[" + item.at(6).toString().toStdString() : utf8.toStdString()),
                "\x1b[" + std::to_string(row) + ";" + std::to_string(cpr.at(1).toInt()) + "R", edited});
        }
    }
    return phases;
}

int check_wide_edit_row(const termforge::Line& line, const WideEditPhase& phase) {
    const auto& body = phase.body;
    require(line.size() == 91, "wide-edit source grid differs");
    const auto marked = QByteArray("\xe7\x95\x8c") + QByteArray("\xcc\x81").repeated(phase.marks);
    int column = 0, lead = -1;
    for (const QChar ch : body) {
        const bool wide = ch == QChar(0x754c);
        const auto& cell = line.at(column);
        require(cell.width == (wide ? 2 : 1) && !cell.clipped && !cell.leading_spacer && !cell.grapheme_fragment &&
                cell.marks == static_cast<size_t>(wide ? phase.marks : 0) &&
                cell.text == (wide ? marked.toStdString() : QString(ch).toUtf8().toStdString()),
                "wide-edit content, width or mark count differs at a source cell");
        if (wide) {
            lead = column;
            const auto& trail = line.at(++column);
            require(trail.width == 0 && trail.text.empty() && !trail.marks, "wide edit orphaned a trailing cell");
        }
        ++column;
    }
    // Beyond the observed document extent, the grid may contain only padding.
    // Its actual projected UTF-8, including trailing spaces, is checked below.
    for (size_t i = static_cast<size_t>(column); i < line.size(); ++i) {
        const auto& cell = line[i];
        require(cell.width == 1 && cell.text == " " && !cell.marks && !cell.clipped &&
                !cell.leading_spacer && !cell.grapheme_fragment, "wide edit left nonblank data after the suffix");
    }
    return lead;
}

int compare_wide_edits(const std::filesystem::path& exe, const std::filesystem::path& directory,
                       const std::filesystem::path& reference) {
    const auto phases = wide_edit_phases(QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object());
    std::string writes, replies, input;
    for (const auto& phase : phases) {
        writes += hex(phase.source) + "\n";
        replies += hex(phase.reply) + "\n";
        input += phase.reply;
    }
    write_binary(directory / "sources.hex", writes);
    using termforge::qt::TerminalWidget;
    TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    SessionModel model;
    model.enable_transport_capture();
    TerminalWidget terminal(model);
    const int margin = terminal.content_margin(), width = terminal.cell_width(), height = terminal.cell_height();
    terminal.resize(2 * margin + 91 * width, 3 * margin + 26 * height);
    terminal.show();
    require(model.resize(91,25) && model.start(exe.wstring(), L"--gated-grid-child", directory.wstring(),
            termforge::qt::tui_test::observe_input), "wide-edit child did not start");
    const auto wait = [&](auto ready, const char* failure) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && model.error().isEmpty() && timer.elapsed() < child_reply_timeout_ms) QTest::qWait(3);
        require(ready(), failure);
    };
    QJsonArray tails;
    for (size_t index = 0; index < phases.size(); ++index) {
        const auto& phase = phases[index];
        const auto id = std::to_string(index);
        std::cerr << "wide edit row " << phase.row << (phase.edited ? " edited" : " initial") << '\n';
        write_binary(directory / ("release-" + id), "");
        wait([&] {return std::filesystem::exists(directory / ("done-" + id));}, "wide-edit reply phase timed out");
        require(read_binary(directory / ("size-" + id)) == "91x25", "wide-edit real child grid differs");
        const auto& screen = model.screen();
        require(screen.row + 1 == phase.row && screen.column + 1 == phase.cursor, "wide-edit protocol caret differs");
        const auto& line = screen.visible_lines().at(phase.row - 1);
        const int lead = check_wide_edit_row(line, phase);
        auto expected = phase.body;
        if (phase.marks) expected.insert(expected.indexOf(QChar(0x754c)) + 1, QString(phase.marks, QChar(0x0301)));
        const auto bytes = expected.toUtf8().toStdString();
        const auto actual = termforge::project_line(line).text;
        if (actual != bytes) {
            const auto mismatch = std::mismatch(bytes.begin(), bytes.end(), actual.begin(), actual.end());
            std::cerr << "row " << phase.row << (phase.edited ? " edited" : " initial")
                      << " differs at byte " << (mismatch.first - bytes.begin())
                      << ", expected " << bytes.size() << " bytes, read " << actual.size() << '\n';
            throw std::runtime_error("wide-edit projected row differs from the observed UTF-8 including trailing spaces");
        }
        if (!phase.edited) continue;
        terminal.refresh_session();
        terminal.grab();
        const auto& page = terminal.painted_page();
        require(page && terminal.painted_row_offset() == 0 && page->mapping.columns() == 91 &&
                check_wide_edit_row(page->lines.at(phase.row - 1), phase) == lead,
                "displayed width or data differs from the edited source row");
        // Drag both halves of a surviving glyph. When it moved offscreen,
        // drag the edited suffix through its last observed U+0020.
        const int first = lead >= 0 ? lead : 82;
        const int end = lead >= 0 ? lead + 2 : static_cast<int>(phase.body.size());
        const auto selected = lead >= 0 ? line.at(lead).text : phase.body.mid(first).toUtf8().toStdString();
        const QPointF from(margin + first * width + 1, margin + (phase.row - 1) * height + height / 2);
        const QPointF to(margin + end * width - 1, from.y());
        QMouseEvent press(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&terminal, &press);
        QApplication::sendEvent(&terminal, &move);
        QApplication::sendEvent(&terminal, &release);
        const auto copy = terminal.copy_selection();
        const auto spans = terminal.selection_spans();
        require(copy.status == termforge::SelectionCopyStatus::ok && copy.text == selected && spans.size() == 1 &&
                spans[0].row == static_cast<size_t>(phase.row - 1) && spans[0].column_begin == static_cast<size_t>(first) &&
                spans[0].column_end == static_cast<size_t>(end), "wide-edit drag changed the selected bytes or columns");
        const size_t occupied = static_cast<size_t>(phase.body.size()) + (lead >= 0 ? 1 : 0);
        const auto explicit_blanks = std::count_if(line.begin() + occupied, line.end(), [](const auto& c) {return c.written;});
        const auto tail_begin = actual.find_last_not_of(' ') + 1;
        tails.append(QJsonObject{{"row", phase.row}, {"projected_tail_spaces", static_cast<int>(actual.size() - tail_begin)},
                                 {"written_tail_cells", static_cast<int>(explicit_blanks)}});
    }
    wait([&] {return model.finished();}, "wide-edit child did not exit");
    require(model.error().isEmpty() && model.natural_exit() && model.exit_code() == 0 && model.output_eof() && model.cleanup_verified() &&
            model.active_processes_after() == 0 && model.screen().grapheme_overflows() == 0,
            "wide-edit cleanup or combining mark diagnostics differ");
    const auto output = model.transport_capture();
    size_t offset = 0;
    for (const auto& phase : phases) {
        const auto request = phase.source + "\x1b[6n";
        const auto at = output.find(request, offset);
        require(at != std::string::npos, "wide-edit write missing from fixed ConPTY output");
        offset = at + request.size();
    }
    require(read_binary(directory / "replies.hex") == replies && termforge::qt::tui_test::input_bytes() == input,
            "wide-edit child or product-written CPR bytes differ");
    std::cout << "{\"scenario\":\"wide-character-edits\",\"phases\":" << phases.size()
              << ",\"post_edit_tail\":" << QJsonDocument(tails).toJson(QJsonDocument::Compact).toStdString()
              << ",\"cleanup_verified\":true}\n";
    return 0;
}
