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

// Each original search panel transition changes the live application grid.
// A completed search on the previous grid is not a resize acknowledgment.
void await_find_height(const SessionModel& model, int rows) {
    require(QTest::qWaitFor([&] {
        const auto state = model.resize_state();
        return !state.pending && state.transport_rows == rows && model.screen().height() == rows;
    }, child_reply_timeout_ms), "retained Find height did not settle");
}

QLineEdit* open_retained_find(termforge::qt::TerminalWidget& terminal, const SessionModel& model, const QByteArray& query) {
    QTest::keyClick(&terminal, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
    auto* field = terminal.findChild<QLineEdit*>(QStringLiteral("findQuery"));
    require(field && terminal.find_visible_for_test(), "retained Find field did not open");
    await_find_height(model, 23);
    field->selectAll();
    QInputMethodEvent input;
    input.setCommitString(QString::fromUtf8(query));
    QApplication::sendEvent(field, &input);
    // The reference sends the commit and Enter together, before the
    // incremental scan can reveal its first result.
    QTest::keyClick(field, Qt::Key_Return);
    require(field->text().toUtf8() == query && QTest::qWaitFor([&] {
                return terminal.find_search_status_for_test() == termforge::SearchStatus::complete;
            }, child_reply_timeout_ms), "retained Find query did not complete");
    return field;
}

void find_retained_mark_suffix(termforge::qt::TerminalWidget& terminal, const SessionModel& model,
                               const termforge::TextDocument& document,
                               const QJsonObject& reference, bool wrapped) {
    const auto query = QByteArray::fromHex(reference.value("query_hex").toString().toLatin1());
    const auto bytes = reference.value("document_byte_range").toArray();
    require(query.size() == 6 && bytes.size() == 2 && bytes[1].toInt() - bytes[0].toInt() == query.size() &&
            QByteArray::fromStdString(document.line(5).projection.text).endsWith(query), "invalid Find reference");
    auto* field = open_retained_find(terminal, model, query);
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
    await_find_height(model, 25);
    require(!terminal.find_visible_for_test(), "retained Find did not close");
    const auto copy = terminal.copy_selection();
    require(copy.status == termforge::SelectionCopyStatus::ok && copy.text == query.toStdString(),
            "retained Find copied the base or unmatched marks instead of the exact UTF-8 suffix");
}

// Reconstruct every observed caret from projected text, including endpoints
// inside a cell with zero-width marks. Use the leading edge on a soft break.
int check_emoji_projection(const QJsonArray& rows, int width) {
    int top = 2, checked = 0;
    for (int i = 0; i < rows.size(); ++i) {
        const auto row = rows.at(i).toObject();
        const auto raw = row.value("text").toString().toUtf8().toStdString();
        termforge::Parser parser(1, 91, 0);
        parser.feed(raw);
        termforge::HistoryViewport view;
        const auto page = view.project(parser.screen, width, 2, {0, 0}, 1);
        std::vector<std::pair<int, int>> coordinates(raw.size() + 1, {-1, -1});
        std::string body;
        for (const auto& line : page.snapshot.lines) {
            const auto part = termforge::project_line(line);
            for (const auto& span : part.spans) {
                const auto position = body.size() + span.byte_begin;
                coordinates.at(position) = {147 + static_cast<int>(span.column_begin) * 8, top * 18};
                for (size_t b = span.byte_begin + 1; b <= span.byte_end; ++b)
                    coordinates.at(body.size() + b) = {147 + static_cast<int>(span.column_end) * 8, top * 18};
            }
            ++top;
            body += part.text;
        }
        require(body == raw, "modifier projection changed the source row");
        for (const auto value : row.value("points").toArray()) {
            const auto point = value.toArray();
            require(point.size() == 4, "invalid original scalar coordinates");
            const auto pos = static_cast<size_t>(point[0].toInt(-1));
            require(pos <= raw.size() && (pos == raw.size() || (raw[pos] & 0xc0) != 0x80),
                    "original offset is not a UTF-8 scalar boundary");
            const auto expected = width == 61 ? std::pair{point[2].toInt(), point[3].toInt()}
                                               : std::pair{point[1].toInt(), (2 + i) * 18};
            require(coordinates.at(pos) == expected, "retained scalar moved to a different display position");
            ++checked;
        }
    }
    return checked;
}

int compare_emoji_breaks(const std::filesystem::path& directory, const QJsonObject& record) {
    const auto file = directory / "2026-12-27-retained-emoji-wrap.json";
    const auto data = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(file))).object();
    const auto cases = data.value("cases").toArray();
    require(cases.size() == 13 && data.value("exe_sha256") == record.value("exe_sha256") &&
            data.value("distribution_files_sha256") == record.value("distribution_files_sha256") &&
            data.value("cell_px").toArray() == QJsonArray{8, 18} && data.value("origin_x").toInt() == 147,
            "incomplete original modifier boundary reference");
    int checked = 0;
    for (const auto item : cases) {
        const auto sample = item.toObject();
        QJsonArray rows;
        QByteArray setup("\x1b[2J\x1b[H");
        for (const auto value : sample.value("rows").toArray()) {
            auto row = value.toObject();
            const int pad = row.value("pad").toInt(-1);
            require(pad >= 50 && pad <= 57, "invalid modifier row padding");
            const auto text = "TF" + QByteArray::number(rows.size()) + "|" + QByteArray(pad, 'a') + "|" +
                              row.value("value").toString().toUtf8() + "|Z";
            setup += "\x1b[" + QByteArray::number(rows.size() + 3) + ";1H" + text;
            row.insert("text", QString::fromUtf8(text));
            rows.append(row);
        }
        setup += "\x1b[25;1HL>\x1b[6n";
        require(rows.size() == 4 && QCryptographicHash::hash(setup, QCryptographicHash::Sha256).toHex() ==
                    sample.value("setup_sha256").toString().toLatin1(), "modifier setup hash mismatch");
        checked += check_emoji_projection(rows, 91);
        checked += check_emoji_projection(rows, 61);
    }
    require(checked == 660, "incomplete retained modifier coordinate checks");
    return checked;
}

// The original reports UTF-8 offsets including the leading blank lines. Its
// client coordinates use an 8 px advance and an 18 px row, independent of Qt.
void find_retained_emoji(termforge::qt::TerminalWidget& terminal, const SessionModel& model,
                         const termforge::TextDocument& document,
                         const QJsonArray& matches, int phase, bool native_copy) {
    int offset = 2;
    for (int i = 0; i < 4; ++i) {
        const auto sample = matches.at(i).toObject();
        const auto query = sample.value("query").toString().toUtf8();
        const auto source = QByteArray::fromStdString(document.line(i + 2).projection.text);
        const auto range = sample.value("document_byte_range").toArray();
        require(sample.value("document_row").toInt() == i + 2 && source.mid(58) == query &&
                query.startsWith('|') && query.endsWith("|Z") &&
                range == QJsonArray{offset + 58, offset + static_cast<int>(source.size())},
                "retained emoji source or selection offsets differ");
        offset += static_cast<int>(source.size()) + 1;
        const auto positions = sample.value("selection_endpoints_xy").toArray();
        require(positions.size() == 5, "incomplete emoji selection geometry");
        const auto xy = positions.at(phase).toArray();
        const bool wrapped = phase == 2;
        constexpr std::array<int, 4> ends{66, 62, 65, 65};
        const int end = ends.at(i);
        const int split = i == 3 ? 59 : 61;
        require(xy.size() == 4 && xy[0].toInt() == 147 + 58 * 8 &&
                xy[2].toInt() == 147 + (end - (wrapped ? split : 0)) * 8 &&
                xy[3].toInt() - xy[1].toInt() == (wrapped ? 18 : 0),
                "unexpected original emoji Find endpoints");
        auto* field = open_retained_find(terminal, model, query);
        const auto match = terminal.find_current_range_for_test();
        if (terminal.find_match_count_for_test() != 1 || !match ||
            document.index_of(match->begin.line_id) != static_cast<size_t>(i + 2) ||
            match->end.line_id != match->begin.line_id || match->begin.column != 58 ||
            match->end.column != static_cast<size_t>(end)) {
            std::cerr << "emoji phase " << phase << " row " << i << " hits " << terminal.find_match_count_for_test();
            if (match) std::cerr << " range " << match->begin.column << ".." << match->end.column;
            std::cerr << '\n';
            throw std::runtime_error("wrong retained emoji Find range");
        }
        terminal.grab();
        const auto spans = terminal.find_spans_for_test();
        require(spans.size() == (wrapped ? 2u : 1u) && spans.front().column_begin == 58 &&
                spans.front().column_end == static_cast<size_t>(wrapped ? split : end),
                "wrong retained emoji highlight before wrap");
        if (wrapped)
            require(spans.back().row == spans.front().row + 1 && spans.back().column_begin == 0 &&
                    spans.back().column_end == static_cast<size_t>(end - split), "wrong retained emoji suffix after wrap");
        QTest::keyClick(field, Qt::Key_Escape);
        await_find_height(model, 25);
        const auto copy = terminal.copy_selection();
        require(!terminal.find_visible_for_test() && terminal.hasFocus() &&
                copy.status == termforge::SelectionCopyStatus::ok && copy.text == query.toStdString(),
                "Find did not leave the original emoji selection in the focused terminal");
        if (native_copy) check_native_shortcut_copy(terminal, QString::fromUtf8(query));
    }
}

// All queries here are single-line. Measure their start against the original
// LF-separated document rather than assuming one Unicode scalar per cell.
void check_literal_hit(termforge::qt::TerminalWidget& terminal, const termforge::TextDocument& document,
                       const QJsonArray& expected) {
    using namespace termforge;
    const auto hit = terminal.find_current_match_for_test();
    require(hit && expected.size() == 3 && hit->range.begin.line_id == hit->range.end.line_id,
            "retained literal Find hit missing");
    const auto rank = document.index_of(hit->range.begin.line_id);
    require(rank.has_value(), "retained literal Find row missing");
    size_t offset = 0;
    for (size_t i = 0; i < *rank; ++i) {
        const auto line = document.line(i);
        offset += line.projection.text.size() + (line.joins_next ? 0u : 1u);
    }
    const auto row = document.line(*rank);
    const auto cell = std::find_if(row.projection.spans.begin(), row.projection.spans.end(),
        [&](const TextSpan& span) { return span.column_begin == hit->range.begin.column; });
    require(cell != row.projection.spans.end(), "retained Find start has no cell");
    offset += cell->byte_begin + hit->leading_bytes;
    const auto text = expected.at(2).toString().toUtf8().toStdString();
    TextSelection selection;
    if (text.empty() || offset != static_cast<size_t>(expected.at(0).toInt(-1)) ||
        offset + text.size() != static_cast<size_t>(expected.at(1).toInt(-1))) {
        std::cerr << "Find expected " << expected.at(0).toInt() << ".." << expected.at(1).toInt()
                  << ", received start " << offset << " on row " << *rank << " column " << cell->column_begin
                  << " byte " << hit->leading_bytes << " result " << terminal.find_current_index_for_test()
                  << " of " << terminal.find_match_count_for_test() << '\n';
        throw std::runtime_error("literal Find moved to a different UTF-8 offset");
    }
    require(selection.select_match(document, *hit) && selection.copy(document, text.size()).text == text,
            "literal Find changed the selected source spelling");
    terminal.grab();
    require(!terminal.find_spans_for_test().empty(), "literal Find lost its highlighted cells");
}

int compare_literal_hits(termforge::qt::TerminalWidget& terminal, const SessionModel& model,
                         const termforge::TextDocument& document,
                         const QJsonObject& record, int phase, bool native_copy, int& clipboard_checks) {
    const auto rows = record.value("rows").toArray();
    for (int i = 0; i < rows.size(); ++i)
        require(document.line(i + 2).projection.text == rows.at(i).toString().toUtf8().toStdString(),
                "literal Find source row changed");
    int verified = 0;
    const auto samples = record.value("find").toArray();
    require(samples.size() == 11, "incomplete literal Find observations");
    if (phase) {
        const auto top = terminal.history_anchor();
        require(!terminal.history_following(), "Find expected a parked history viewport");
        for (const auto key : {Qt::Key_Control, Qt::Key_Shift, Qt::Key_Alt, Qt::Key_Meta, Qt::Key_AltGr}) {
            QTest::keyClick(&terminal, key);
            require(!terminal.history_following() && terminal.history_anchor() == top,
                    "a modifier without a key changed the history viewport");
        }
    }
    for (const auto sample : samples) {
        const auto item = sample.toObject();
        const auto steps = item.value(phase && item.contains("after_scroll") ? "after_scroll" : "after_return").toArray();
        require(steps.size() == 1 || steps.size() == 4, "invalid Find navigation steps");
        QTest::keyClick(&terminal, Qt::Key_Home, Qt::ControlModifier | Qt::ShiftModifier);
        // Each original spelling starts with an empty selection at document
        // start. Clear the previous probe's selection through the first cell.
        QTest::mouseClick(&terminal, Qt::LeftButton, Qt::NoModifier,
                          QPoint(terminal.content_margin() + 1, terminal.content_margin() + 1));
        require(!terminal.has_selection(), "previous literal selection survived the reset");
        auto* field = open_retained_find(terminal, model, item.value("query").toString().toUtf8());
        for (int i = 0; i < steps.size(); ++i) {
            if (i) QTest::keyClick(field, Qt::Key_Return);
            check_literal_hit(terminal, document, steps.at(i).toArray());
            ++verified;
        }
        QTest::keyClick(field, Qt::Key_Escape);
        await_find_height(model, 25);
        const auto text = steps.last().toArray().at(2).toString();
        const auto copy = terminal.copy_selection();
        require(!terminal.find_visible_for_test() && terminal.hasFocus() &&
                copy.status == termforge::SelectionCopyStatus::ok && copy.text == text.toUtf8().toStdString(),
                "Find closed without preserving the exact literal selection");
        if (native_copy && (phase == 2 || phase == 3)) {
            check_native_shortcut_copy(terminal, text);
            ++clipboard_checks;
        }
    }
    require(verified == 20, "missing literal Find steps");
    return verified;
}

enum class RetainedCase { emoji, marks, literal };

// This test uses the original's row text and mouse output as separate oracles.
// selectLine() selects a different range from a mouse triple click after reflow.
int compare_retained_rows(const std::filesystem::path& exe, const std::filesystem::path& directory,
                          const std::filesystem::path& reference, RetainedCase scenario, bool native_copy) {
    if (native_copy) require_hosted_clipboard();
    const bool long_marks = scenario == RetainedCase::marks;
    const bool literal = scenario == RetainedCase::literal;
    const auto input = QByteArray::fromStdString(read_binary(reference));
    const auto record = QJsonDocument::fromJson(input).object();
    const auto phases = long_marks ? retained_mark_phases(record) : record.value("phases").toArray();
    require(phases.size() == 5 && record.value("rows").toArray().size() == 4, "incomplete retained Unicode fixture");
    QJsonArray emoji_matches;
    QJsonArray find_replies;
    if (long_marks)
        find_replies = record.value("find").toObject().value("peer_reply_hex_by_phase").toArray();
    if (literal)
        for (const auto phase : phases) find_replies.append(phase.toObject().value("find_reply_hex"));
    int projection_checks = 0;
    if (scenario == RetainedCase::emoji) {
        projection_checks = compare_emoji_breaks(reference.parent_path(), record);
        const auto find_path = reference.parent_path() / "2026-12-27-retained-emoji-find.json";
        const auto find = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(find_path))).object();
        emoji_matches = find.value("matches").toArray();
        find_replies = find.value("find_replies_hex").toArray();
        require(emoji_matches.size() == 4 && find.value("exe_sha256") == record.value("exe_sha256") &&
                find.value("distribution_files_sha256") == record.value("distribution_files_sha256") &&
                find.value("history_fixture_sha256").toString().toLatin1() ==
                    QCryptographicHash::hash(input, QCryptographicHash::Sha256).toHex(),
                "retained emoji Find and mouse fixtures do not match");
    }
    require(find_replies.size() == phases.size(), "incomplete Find cursor reference");
    std::string sources, mouse_expected, find_expected;
    for (const auto item : phases) {
        const auto phase = item.toObject();
        const auto literal = phase.value("sent_hex").toString().toLatin1();
        auto bytes = QByteArray::fromHex(literal);
        require(bytes.endsWith("\x1b[6n") && bytes.toHex() == literal, "invalid retained Unicode write");
        bytes.chop(4);  // The gated child appends its CPR query.
        sources += bytes.toHex().toStdString() + "\n";
        mouse_expected += phase.value("reply_hex").toString().toStdString() + "\n";
    }
    for (const auto reply : find_replies)
        find_expected += reply.toString().toStdString() + "\n";
    require(mouse_expected != find_expected, "Find and no-panel cursor controls must be distinct");
    int mouse_checks = 0, clipboard_checks = 0, find_checks = 0;
    const auto replay = [&](bool with_find) {
        const auto work = directory / (with_find ? "find" : "plain");
        require(std::filesystem::create_directory(work), "cannot create retained replay workspace");
        write_binary(work / "sources.hex", sources);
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
                    "retained Unicode clipboard shortcut requires a focused session");
        }
        require(model.start(exe.wstring(), L"--retained-history-child", work.wstring()),
                "retained Unicode child launch failed");
        const auto wait = [&](auto predicate, const char* failure) {
            QElapsedTimer timer;
            timer.start();
            while (!predicate() && model.error().isEmpty() && timer.elapsed() < 4000) QTest::qWait(3);
            require(predicate(), failure);
        };
        quint64 time = 1000;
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
            write_binary(work / ("release-" + id), "");
            wait([&] {return std::filesystem::exists(work / ("done-" + id));}, "retained Unicode child phase failed");
            require(read_binary(work / ("size-" + id)) == std::to_string(width) + "x25",
                    "real child grid differs from the reference");
            const auto selected = phase.value("mouse_triple").toArray();
            require(selected.size() == (literal ? 0 : 4), "incorrect count of original mouse selections");
            const auto& screen = model.screen();
            cursor_trace += " " + std::to_string(width) + "x25 core=" + std::to_string(screen.row + 1) + ";" +
                            std::to_string(screen.column + 1) + " native=" + read_binary(work / ("cursor-" + id));
            require(index == 0 || screen.scrollback_lines() >= 6, "the marked rows did not enter scrollback");
            if (long_marks) require(screen.grapheme_overflows() == 1, "resize lost or repeated the mark spill");
            const termforge::TextDocument document(screen);
            QTest::keyClick(&terminal, Qt::Key_Home, Qt::ControlModifier | Qt::ShiftModifier);
            terminal.refresh_session();
            terminal.grab();
            const auto& page = terminal.painted_page();
            require(page && page->mapping.columns() == static_cast<size_t>(width), "retained Unicode window grid missing");
            if (!with_find) for (const auto item : selected) {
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
            if (with_find && literal) {
                find_checks += compare_literal_hits(terminal, model, document, record, index, native_copy, clipboard_checks);
            } else if (with_find && long_marks) {
                const auto suffix = record.value("find").toObject();
                find_retained_mark_suffix(terminal, model, document, suffix, index == 2);
                ++find_checks;
                if (native_copy && (index == 2 || index == 3)) {
                    const auto query = QByteArray::fromHex(suffix.value("query_hex").toString().toLatin1());
                    check_native_shortcut_copy(terminal, QString::fromUtf8(query));
                    ++clipboard_checks;
                }
            } else if (with_find) {
                const bool copy_hits = native_copy && (index == 2 || index == 3);
                find_retained_emoji(terminal, model, document, emoji_matches, index, copy_hits);
                find_checks += 4;
                if (copy_hits) clipboard_checks += 4;
            }
            QTest::keyClick(&terminal, Qt::Key_End, Qt::ControlModifier | Qt::ShiftModifier);
            const auto live = index == 0 ? "L>" : index == 4 ? "LIVE!" : "LIVE";
            require(std::any_of(screen.visible_lines().begin(), screen.visible_lines().end(), [&](const auto& line) {
                        return termforge::project_line(line).text == live;
                    }), "live marker or its next write differs");
        }
        // Keyboard shortcuts require a live session, including the final checks
        // after the peer has written the live-page suffix and received its CPR.
        wait([&] {return std::filesystem::exists(work / "copy-ready");}, "retained child did not reach the copy gate");
        require(model.running(), "retained child exited during Find checks");
        write_binary(work / "copy-done", "");
        wait([&] {return model.finished();}, "retained Unicode child did not finish");
        require(model.natural_exit() && model.exit_code() == 0 && model.output_eof() &&
                model.cleanup_verified() && !model.active_processes_after(), "retained Unicode cleanup failed");
        const auto received = read_binary(work / "replies.hex");
        const auto& expected_replies = with_find ? find_expected : mouse_expected;
        if (received != expected_replies) {
            std::cerr << "retained cursor expected:\n" << expected_replies << "child:\n" << received
                      << "phase endpoints:" << cursor_trace << '\n';
            throw std::runtime_error("real child received a different CPR");
        }
    };
    replay(false);
    replay(true);
    const char* name = literal ? "retained-find-bytes" : long_marks ? "retained-marks-history" : "retained-emoji-history";
    std::cout << "{\"scenario\":\"" << name
              << "\",\"phases\":5,\"replays\":2,\"mouse_checks\":" << mouse_checks
              << ",\"core_coordinate_checks\":" << projection_checks
              << ",\"native_clipboard_checks\":" << clipboard_checks << ",\"find_checks\":" << find_checks
              << ",\"cleanup_verified\":true}\n";
    return 0;
}
