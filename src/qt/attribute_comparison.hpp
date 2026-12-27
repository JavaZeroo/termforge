// Included by query_reply_test.cpp. Read the frozen peer's text and replies
// independently of both implementations of the CSI parser.
std::string attribute_bytes(const QJsonObject& sample, const char* field) {
    const auto encoded = sample.value(QString::fromLatin1(field)).toString().toLatin1();
    const auto bytes = QByteArray::fromHex(encoded);
    require(!bytes.isEmpty() && bytes.toHex() == encoded, "invalid attribute fixture bytes");
    return bytes.toStdString();
}

void check_attribute_grid(SessionModel& model, const std::string& native, const QJsonArray& rows) {
    require(native.size() == 91 * 25, "incomplete native attribute readback");
    termforge::qt::TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    termforge::qt::TerminalWidget terminal(model);
    prepare_mouse_grid(terminal);
    const int margin = terminal.content_margin(), height = terminal.cell_height();
    quint64 time = 100;
    for (const auto item : rows) {
        const auto record = item.toObject();
        const int row = record.value("row").toInt() - 1;
        const auto line = attribute_bytes(record, "line_hex");
        const auto selection = attribute_bytes(record, "selection_hex");
        const bool last_line = row == rows.size() + 1; // First record starts at zero-based row 2.
        require(row >= 0 && row < 24 && line.size() < 91 &&
                selection == (last_line ? line : line + "\n"),
                "unexpected WindTerm attribute row");
        const auto offset = static_cast<size_t>(row);
        const auto actual = native.substr(offset * 91, 91);
        if (actual != line + std::string(91 - line.size(), ' ')) {
            std::cerr << "native attribute row=" << row + 1 << " expected=" << hex(line)
                      << " actual=" << hex(actual) << '\n';
            throw std::runtime_error("fixed host attribute cells differ");
        }
        require(termforge::project_line(model.screen().visible_lines().at(offset)).text == line,
                "core attribute row differs");
        const auto& cells = terminal.painted_page()->lines.at(offset);
        for (size_t col = 0; col < line.size(); ++col)
            require(cells.at(col).text == line.substr(col, 1), "painted attribute column differs");
        const QPointF point(margin + 1, margin + row * height + height / 2);
        mouse_click(terminal, QEvent::MouseButtonPress, point, time);
        mouse_click(terminal, QEvent::MouseButtonDblClick, point, time + 5);
        mouse_click(terminal, QEvent::MouseButtonPress, point, time + 10);
        // The mouse triple-click omits the boundary. The original
        // selectLine() includes LF only if another document line exists.
        const auto clicked = terminal.copy_selection();
        require(clicked.status == termforge::SelectionCopyStatus::ok && clicked.text == line,
                "attribute triple-click differs from the physical row");
        const auto next = point + (last_line ? QPointF(static_cast<int>(line.size()) * terminal.cell_width(), 0)
                                             : QPointF(0, height));
        QMouseEvent press(QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, next, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, next, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&terminal, &press);
        QApplication::sendEvent(&terminal, &move);
        QApplication::sendEvent(&terminal, &release);
        const auto dragged = terminal.copy_selection();
        // The original API returns LF. SelectionCopy emits Windows CRLF
        // for a hard boundary. Preserve every preceding byte, including ESC.
        const auto windows_selection = last_line ? selection : selection.substr(0, selection.size() - 1) + "\r\n";
        if (dragged.status != termforge::SelectionCopyStatus::ok || dragged.text != windows_selection) {
            std::cerr << "attribute selection row=" << row + 1 << " expected=" << hex(windows_selection)
                      << " actual=" << hex(dragged.text) << '\n';
            throw std::runtime_error("attribute drag through the line ending differs from selectLine");
        }
        time += static_cast<quint64>(QApplication::doubleClickInterval()) + 100;
    }
}

int compare_attribute_forms(const std::filesystem::path& exe, const std::filesystem::path& directory,
                            const std::filesystem::path& reference) {
    const auto fixture = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto cases = fixture.value("cases").toArray();
    const bool paired = fixture.contains("methods");
    require(fixture.value("grid").toArray() == QJsonArray{91, 25} &&
            fixture.value("independent_sessions").toInt() == 2 && cases.size() == (paired ? 8 : 20),
            "incomplete WindTerm attribute sample");
    std::string writes, expected_rows, expected_transport;
    QJsonArray rows;
    const auto add = [&](const QJsonObject& record, const std::string& source) {
        const auto reply = attribute_bytes(record, "reply_hex");
        require(record.value("row").toInt() == rows.size() + 3 && !source.empty() && reply.back() == 'R',
                "invalid attribute sample order or reply");
        rows.append(record);
        writes += source + "\n" + hex("|Z") + "\n";
        expected_rows += hex(reply) + "\n";
        expected_transport += reply;
    };
    for (const auto item : cases) {
        const auto sample = item.toObject();
        if (!paired) {
            const auto source = attribute_bytes(sample, "source_hex");
            require(QByteArray::fromStdString(source).endsWith("\x1b[6n"), "missing attribute CPR");
            add(sample, hex(source));
            continue;
        }
        const auto request = attribute_bytes(sample, "request_hex");
        for (const bool split : {false, true}) {
            const auto record = sample.value(split ? "bytes" : "whole").toObject();
            const auto row = std::to_string(record.value("row").toInt());
            const auto prefix = "\x1b[" + row + ";1HTF" + (row.size() < 2 ? "0" : "") + row + "|";
            if (split) {
                writes += hex(prefix) + "\n";
                for (const char ch : request) writes += hex(std::string(1, ch)) + "\n";
                add(record, hex("\x1b[6n"));
            } else {
                add(record, hex(prefix + request + "\x1b[6n"));
            }
        }
    }
    run_ordered_queries(exe, directory, writes, expected_rows, expected_transport, rows);
    std::cout << "{\"scenario\":\"device-attribute-forms\",\"rows\":" << rows.size()
              << ",\"bytewise\":" << (paired ? cases.size() : 0)
              << ",\"native_grid\":true,\"triple_click\":true,\"drag_through_lf\":true,\"child_input_hex\":\""
              << hex(expected_transport) << "\",\"cleanup_verified\":true}\n";
    return 0;
}
