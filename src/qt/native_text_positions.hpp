// A CPR can agree with Qt even when the native row is shorter. Persist the
// independently read Win32 cursor and the actual suffix columns as well.
std::string native_text_cursor(HANDLE output) {
    CONSOLE_SCREEN_BUFFER_INFO info{};
    require(GetConsoleScreenBufferInfo(output, &info), "cannot read native text cursor");
    return hex("\x1b[" + std::to_string(info.dwCursorPosition.Y - info.srWindow.Top + 1) + ";" +
               std::to_string(info.dwCursorPosition.X - info.srWindow.Left + 1) + "R") + "\n";
}

std::string native_text_suffixes(HANDLE output) {
    std::array<CHAR_INFO, 91 * 25> cells{};
    SMALL_RECT bounds{0, 0, 90, 24};
    require(ReadConsoleOutputW(output, cells.data(), {91, 25}, {0, 0}, &bounds) &&
            bounds.Left == 0 && bounds.Top == 0 && bounds.Right == 90 && bounds.Bottom == 24,
            "cannot read native text suffix positions");
    std::string suffixes;
    for (int row = 0; row < 25; ++row) {
        for (int col = 0; col < 90; ++col) {
            const auto i = row * 91 + col;
            if (cells[i].Char.UnicodeChar == L'|' && cells[i + 1].Char.UnicodeChar == L'Z')
                suffixes += std::to_string(row + 1) + ";" + std::to_string(col + 1) + "\n";
        }
    }
    return suffixes;
}

// Reconstruct the three independent writes from the recorded scalar groups.
// All reply bytes, including the intermediate positions, come from the peer.
QJsonArray modifier_scalar_samples(const QJsonObject& record) {
    const auto groups = record.value("all_scalar_widths").toArray();
    require(groups.size() == 4, "incomplete modifier groups");
    QJsonArray samples;
    int count = 0;
    for (const auto item : groups) {
        const auto group = item.toObject();
        const auto raw = group.value("source_utf8_hex").toString().toLatin1();
        const auto content = QByteArray::fromHex(raw);
        const auto points = QString::fromUtf8(content).toUcs4();
        require(!points.empty() && content.toHex() == raw && content.size() == points.size() * 4,
                "invalid modifier group bytes");
        for (const auto cp : points) {
            const auto expected = count < 26 ? 0x1f1e6u + count : 0x1f3fbu + count - 26;
            require(cp == expected, "missing or out-of-order modifier");
            ++count;
        }
        const auto methods = group.value("methods").toArray();
        require(methods.size() == 3, "missing modifier write methods");
        for (const auto method : methods) {
            const auto captured = method.toObject();
            const int row = captured.value("row").toInt();
            require(row == samples.size() + 3, "unexpected modifier reference row");
            const auto line = captured.value("line_text").toString().toUtf8();
            const auto label = "TF" + QByteArray::number(row).rightJustified(2, '0') + "|";
            require(line == label + content + "|Z", "modifier bytes differ from selected text");
            const auto start = "\x1b[" + QByteArray::number(row) + ";1H" + label;
            const auto kind = captured.value("method").toString();
            constexpr const char* order[] = {"whole", "bytes", "queried-scalars"};
            require(kind == order[(row - 3) % 3], "missing or out-of-order modifier write method");
            const auto replies = captured.value("reply_hex").toArray();
            require(replies.size() == (kind == "queried-scalars" ? points.size() : 1), "missing modifier CPR");
            QJsonArray writes;
            const auto append = [&](const QByteArray& bytes) { writes.append(QString::fromLatin1(bytes.toHex())); };
            if (kind == "whole") append(start + content + "\x1b[6n");
            else if (kind == "bytes") {
                append(start);
                for (char byte : content) append(QByteArray(1, byte));
                append("\x1b[6n");
            } else {
                require(kind == "queried-scalars", "unknown modifier write method");
                append(start);
                for (qsizetype i = 0; i < content.size(); i += 4) append(content.mid(i, 4) + "\x1b[6n");
            }
            append("|Z");
            const auto last = QByteArray::fromHex(replies.last().toString().toLatin1());
            bool ok = false;
            const int column = last.chopped(1).split(';').last().toInt(&ok);
            require(ok && column == 6 + 2 * points.size(), "wrong modifier suffix reference");
            samples.append(QJsonObject{{"row", row}, {"line_text", QString::fromUtf8(line)},
                                       {"cursor_column", column}, {"writes_hex", writes}, {"replies_hex", replies}});
        }
    }
    require(count == 31, "incomplete regional indicators and skin tones");
    return samples;
}
