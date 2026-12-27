// Test helpers included by query_reply_test.cpp. Compare the original
// Shell's native coordinates, the separate Telnet CPR, the actual Win32
// buffer and Qt's current grid after each application command.
std::string read_native_cells(HANDLE output, const CONSOLE_SCREEN_BUFFER_INFO& info) {
    auto r = info.srWindow;
    const int columns = r.Right - r.Left + 1, rows = r.Bottom - r.Top + 1;
    require(columns > 0 && columns <= 91 && rows > 0 && rows <= 25, "unexpected native test grid");
    const COORD size{static_cast<SHORT>(columns), static_cast<SHORT>(rows)};
    std::vector<CHAR_INFO> cells(columns * rows);
    require(ReadConsoleOutputW(output, cells.data(), size, {}, &r) &&
            r.Right - r.Left + 1 == columns && r.Bottom - r.Top + 1 == rows, "incomplete native grid");
    return {reinterpret_cast<const char*>(cells.data()), cells.size() * sizeof(CHAR_INFO)};
}

void check_native_page(const termforge::Screen& screen, const termforge::ViewSnapshot& page,
                       const std::string& bytes, const QJsonArray& expected) {
    const int columns = screen.width();
    std::vector<CHAR_INFO> cells(columns * screen.height());
    require(bytes.size() == cells.size() * sizeof(CHAR_INFO) && page.lines.size() == static_cast<size_t>(screen.height()),
            "incomplete grid snapshot");
    std::memcpy(cells.data(), bytes.data(), bytes.size());
    QJsonArray rows;
    for (int r = 0; r < screen.height(); ++r) {
        const auto& line = screen.visible_lines().at(r);
        const auto& painted = page.lines.at(r);
        const auto text = QString::fromStdString(termforge::qt::tui_test::row_text(line));
        if (!text.isEmpty()) rows.append(QJsonArray{r, text.left(32)});
        for (int c = 0; c < columns; ++c) {
            const auto& cell = line.at(c);
            const auto& native = cells[r * columns + c];
            require(painted.at(c).text == cell.text && painted.at(c).width == cell.width &&
                    painted.at(c).style.bg == cell.style.bg, "painted cell differs from the model");
            const auto flags = native.Attributes & (COMMON_LVB_LEADING_BYTE | COMMON_LVB_TRAILING_BYTE);
            const auto expected_flags = cell.width == 2 ? COMMON_LVB_LEADING_BYTE :
                                        cell.width == 0 ? COMMON_LVB_TRAILING_BYTE : 0;
            require(flags == expected_flags, "native wide glyph boundary differs");
            // The controlled strings contain BMP bases only. A trailing
            // WCHAR repeats the lead. Combining marks stay in the Qt text.
            const auto& value = cell.width == 0 ? line.at(c - 1) : cell;
            const auto base = QString::fromStdString(value.text);
            require(!base.isEmpty() && base.front().unicode() == native.Char.UnicodeChar,
                    "native base cell differs");
            require((native.Attributes & 0xf0) == (cell.style.bg == 2 ? BACKGROUND_GREEN :
                    cell.style.bg == 4 ? BACKGROUND_BLUE : 0),
                    "native background differs");
        }
    }
    if (rows != expected) {
        std::cerr << "expected " << QJsonDocument(expected).toJson(QJsonDocument::Compact).constData()
                  << " observed " << QJsonDocument(rows).toJson(QJsonDocument::Compact).constData() << '\n';
        throw std::runtime_error("visible text differs from the expected rows");
    }
}

int compare_erase(const std::filesystem::path& exe, const std::filesystem::path& directory,
                  const std::filesystem::path& reference, bool selective) {
    using termforge::qt::TerminalWidget;
    const auto fixture = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto cases = fixture.value("cases").toArray();
    const auto samples = fixture.value("samples").toArray();
    require(fixture.value("grid").toArray() == QJsonArray{91, 25} &&
            fixture.value("fresh_processes_per_case_and_transport").toInt() == 2 && !samples.isEmpty() &&
            cases.size() == (selective ? 14 : 16), "missing original erase sessions");
    TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    int phase_count = 0;
    for (const auto item : cases) {
        const auto sample = item.toObject();
        const auto name = sample.value("id").toString();
        const auto steps = sample.value("steps").toArray();
        const auto workspace = directory / std::to_string(phase_count);
        require(!steps.isEmpty() && std::filesystem::create_directory(workspace), "invalid erase case");
        std::string sources, replies;
        for (const auto frame : steps) {
            const auto step = frame.toArray();
            const auto raw = step.at(1).toString().toLatin1();
            require(step.size() == 9 && QByteArray::fromHex(raw).toHex() == raw, "invalid application erase input");
            sources += raw.toStdString() + '\n';
        }
        write_binary(workspace / "sources.hex", sources);
        SessionModel model;
        TerminalWidget terminal(model);
        const int m = terminal.content_margin();
        terminal.resize(m * 2 + 91 * terminal.cell_width(), m * 3 + 26 * terminal.cell_height());
        terminal.show();
        require(model.resize(91, 25) && model.start(exe.wstring(), L"--cell-grid-child", workspace.wstring()),
                "cannot start erase receiver");
        for (int k = 0; k < steps.size(); ++k) {
            const auto step = steps.at(k).toArray();
            const auto id = std::to_string(k);
            std::cerr << "erase " << name.toStdString() << '/' << id << ' ' << step.at(0).toString().toStdString() << '\n';
            write_binary(workspace / ("release-" + id), "");
            require(QTest::qWaitFor([&] { return std::filesystem::exists(workspace / ("done-" + id)); },
                                    child_reply_timeout_ms), "erase input fence timed out");
            const auto& screen = model.screen();
            const auto rc = step.at(2).toArray();
            auto cursor = std::to_string(rc.at(0).toInt()) + ";" + std::to_string(rc.at(1).toInt());
            const auto cpr = step.at(6).toString().toStdString();
            const int index = step.at(3).toInt(-1);
            require(index >= 0 && index < samples.size(), "missing erase rows");
            auto rows = samples.at(index).toArray();
            if (name == "mark") {
                // The Shell bridge gives U+0301 a column of its own. The
                // measured terminal width and selection use the Telnet cell.
                const auto raw = QByteArray::fromHex(QByteArray::fromStdString(cpr));
                require(raw.startsWith("\x1b[") && raw.endsWith('R') &&
                        cursor == (k == 2 ? "1;8" : "1;7"), "missing original Shell accent control");
                cursor = raw.mid(2, raw.size() - 3).toStdString();
                const int editor = step.at(8).toInt(-1);
                require(editor >= 0 && editor < samples.size(), "missing terminal accent text");
                rows = samples.at(editor).toArray();
                require(rows.size() == 1 && rows.at(0).toArray().at(0).toInt(-1) == 0,
                        "expected one accented row");
                auto text = rows.at(0).toArray().at(1).toString();
                while (text.endsWith(' ')) text.chop(1);
                // A single braced QJsonArray may select the copy constructor
                // on MSVC. Append a row explicitly to preserve the outer list.
                rows = QJsonArray();
                rows.append(QJsonArray{0, text});
            }
            const auto native = read_binary(workspace / ("cursor-" + id));
            const auto model_cursor = std::to_string(screen.row + 1) + ";" + std::to_string(screen.column + 1);
            require(read_binary(workspace / ("size-" + id)) == "91x25", "erase changed the application grid");
            if (native != cursor || model_cursor != cursor) {
                std::cerr << "expected " << cursor << " native " << native << " Qt " << model_cursor << '\n';
                throw std::runtime_error("application erase moved the native or Qt cursor");
            }
            // At the right edge Telnet retains wrap-pending after ED2.
            // Use the measured local shell cursor for that pair of writes.
            replies += (name == "bottom" && k >= 2 ? hex("\x1b[" + cursor + 'R') :
                        cpr) + "\n";
            terminal.refresh_session();
            terminal.grab();
            require(terminal.painted_page() && !terminal.painted_row_offset(), "erase did not paint the entire grid");
            check_native_page(screen, *terminal.painted_page(), read_binary(workspace / ("cells-" + id)), rows);
            // ED3 explicitly discards scrollback. A 1049 page and its
            // return never add application text to primary history.
            const bool isolated = name == "alt" || name == "tabs" || (name == "purge" && k >= 3) ||
                                  step.at(0).toString() == "purge" || step.at(0).toString() == "drop";
            const int count = isolated ? 0 : step.at(4).toInt(-1);
            require(screen.scrollback_lines() == static_cast<size_t>(count), "unexpected history after erase");
            ++phase_count;
        }
        require(QTest::qWaitFor([&] { return model.finished(); }, child_reply_timeout_ms) && model.error().isEmpty() &&
                model.natural_exit() && model.exit_code() == 0 && model.output_eof() && model.cleanup_verified() &&
                !model.active_processes_after(), "erase receiver lifecycle failed");
        require(read_binary(workspace / "replies.hex") == replies, "unexpected application erase CPR or extra input");
    }
    require(phase_count == (selective ? 77 : 84), "incomplete erase trajectory");
    std::cout << "{\"scenario\":\"" << (selective ? "selective-erase" : "erase-display")
              << "\",\"steps\":" << phase_count << ",\"cleanup_verified\":true}\n";
    return 0;
}
