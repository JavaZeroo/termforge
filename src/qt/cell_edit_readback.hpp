// Exercise each writer in one live session, keeping every row for a final
// comparison with the Win32 reads captured immediately after its CPR.
struct CellReadbackCase {
    std::wstring input;
    std::wstring source;
    std::wstring native_cells;
    int cursor_column;
};

static std::vector<CellReadbackCase> isolated_mark_cases() {
    const std::wstring full(4096, L'\u0301');
    std::vector<CellReadbackCase> cases{
        {L"\u0300X", L"\u0300X", L"\u0300X", 3},
        {L"\u0301X", L"\u0301X", L"\u0301X", 3},
        {L"\u0327X", L"\u0327X", L"\u0327X", 3},
        {L"\u0301\u0301X", L"\u0301\u0301X", L"\u0301X", 3},
        {L"\x1b[K\u0301X", L"\u0301X", L"\u0301X", 3},
        {L"e\x1b[1G\x1b[1X\u0301X", L"\u0301X", L"\u0301X", 3},
        {L"\u0301X\b\bY", L"YX", L"YX", 2},
        {full + L"\u0327X", full + L"\u0327X", L"\u0301\u0327X", 4},
        {L"e\u0301X", L"e\u0301X", L"eX", 3},
        {L"\u034fX", L"\ufffdX", L"\ufffdX", 3},
        {L"\ufe0fX", L"\ufffdX", L"\ufffdX", 3},
        {L"e\x1b[1K\u0301X", L" \u0301X", L" X", 3},
        {L"e\x1b[2K\u0301X", L" \u0301X", L" X", 3},
        {L"e \x1b[K\u0301X", L"e \u0301X", L"e X", 4},
        {L"\x1b[2G\x1b[K\u0301X", L" \u0301X", L" X", 3},
        {L"e" + full + L"\x1b[K\u0327X", L"e" + full + L"\u0327X", L"e\u0327X", 4},
    };
    for (const std::wstring edit : {L"\x1b[K", L"\x1b[1X", L"\x1b[1P", L"\x1b[1@"}) {
        cases.push_back({L"e" + edit + L"\u0301X", L"e\u0301X", L"eX", 3});
        cases.push_back({L"\u754c\x1b[2G" + edit + L"\u0301X", L" \u0301X", L" X", 3});
    }
    return cases;
}

// Any half-cell edit removes the entire glyph without shifting the suffix.
// Follow each batch with directly written controls for the exact painted rows.
static std::vector<CellReadbackCase> wide_half_cases() {
    const std::wstring edge(87, L'.');
    const std::wstring marked = L"A\u754c" + std::wstring(17, L'\u0301') + L"|Z";
    std::vector<CellReadbackCase> cases;
    const auto add = [&](std::wstring input, const std::wstring& expected, int column) {
        cases.push_back({std::move(input), expected, expected, column});
    };
    add(L"\u4e2d|Z\x1b[2GQ\x1b[3GR", L" QRZ", 4);
    add(L"\u4e2d|Z\x1b[1G\x1b[X", L"  |Z", 1);
    add(L"\u4e2d|Z\x1b[2G\x1b[X", L"  |Z", 2);
    add(L"\u4e2d|Z\x1b[1GQ", L"Q |Z", 2);
    add(L"\u4e2d|Z\x1b[2GQ", L" Q|Z", 3);
    add(marked + L"\x1b[2G\x1b[X", L"A  |Z", 2);
    add(marked + L"\x1b[3GQ", L"A Q|Z", 4);
    add(L"A\U0001f642|Z\x1b[3GQ", L"A Q|Z", 4);
    add(edge + L"\u4e2d|Z\x1b[89GQ", edge + L" Q|Z", 90);
    // ReadConsoleOutputW returns both halves. ReadConsoleOutputCharacterW
    // returns a single BMP character for a complete wide pair.
    cases.push_back({L"A\u754cZ|K\x1b[2G\x1b[P", L"A\u754cZ|K", L"A\u754c\u754cZ|K", 2});
    add(L"A\u754cZ|K\x1b[3G\x1b[P", L"AZ|K", 3);
    cases.push_back({L"A\u754c\u56fdZ|K\x1b[3G\x1b[2P", L"A\u56fdZ|K", L"A\u56fd\u56fdZ|K", 3});
    const auto count = cases.size();
    for (size_t i = 0; i < count; ++i) {
        auto control = cases[i];
        control.input = control.source;
        control.cursor_column = (std::min)(91, static_cast<int>(control.native_cells.size()) + 1);
        cases.push_back(std::move(control));
    }
    return cases;
}

static void check_wide_half_display(SessionModel& model, const std::vector<CellReadbackCase>& cases) {
    termforge::qt::TerminalWidget terminal(model);
    prepare_mouse_grid(terminal);
    const auto image = terminal.grab().toImage();
    const auto scale = image.devicePixelRatio();
    const int w = terminal.cell_width(), h = terminal.cell_height(), margin = terminal.content_margin();
    const auto strip = [&](int row) {
        return image.copy(qRound(margin * scale), qRound((margin + row * h) * scale),
                          qRound(91 * w * scale), qRound(h * scale));
    };
    const int count = static_cast<int>(cases.size() / 2);
    require(strip(0) != strip(1), "distinct wide-half controls painted identical rows");
    for (int i = 0; i < count; ++i) {
        require(strip(i) == strip(i + count), "half-cell edit differs from directly painted text");
        const auto& expected = cases[i].source;
        const QPointF from(margin + 1, margin + i * h + h / 2);
        const auto columns = cases[i].native_cells.size();
        const QPointF to(margin + static_cast<int>(columns) * w - 1, from.y());
        QMouseEvent press(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&terminal, &press);
        QApplication::sendEvent(&terminal, &move);
        QApplication::sendEvent(&terminal, &release);
        const auto copy = terminal.copy_selection();
        const auto spans = terminal.selection_spans();
        require(copy.status == termforge::SelectionCopyStatus::ok &&
                copy.text == QString::fromStdWString(expected).toStdString() && spans.size() == 1 &&
                spans[0].row == static_cast<size_t>(i) && spans[0].column_begin == 0 &&
                spans[0].column_end == columns, "wide-half selection changed columns or text");
    }
}

enum class ReadbackGroup { marks, vertical, wide };

static std::vector<CellReadbackCase> cell_cases(ReadbackGroup group) {
    if (group == ReadbackGroup::marks) return isolated_mark_cases();
    if (group == ReadbackGroup::wide) return wide_half_cases();
    // Move up before LF so the new row remains available for final comparison.
    return {
        {L"e\x1b[L\u0301X", L"\u0301X", L"\u0301X", 3},
        {L"e\x1b[M\u0301X", L"\u0301X", L"\u0301X", 3},
        {L"\x1b[A\x1b[2G\n\u0301X", L" \u0301X", L" X", 3},
        {L"f\x1b[A\n\u0301X", L"f\u0301X", L"fX", 3},
        {L"\x1b[A\r\n\u0301X", L"\u0301X", L"\u0301X", 3},
        {L"e\x1b[1L", L"", L" ", 1},
        {L"e\x1b[1M", L"", L" ", 1},
    };
}

static int cell_readback_child(bool console_w, ReadbackGroup group) {
    using namespace tf_mark_readback;
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    configure_child(in, out);
    std::ofstream record("cell-readback.tsv", std::ios::binary);
    check(bool(record), "open cell readback evidence");
    const auto cases = cell_cases(group);
    write(out, console_w, L"\x1b[2J");
    for (size_t i = 0; i < cases.size(); ++i) {
        const auto& item = cases[i];
        write(out, console_w, L"\x1b[" + std::to_wstring(i + 1) + L";1H");
        write(out, console_w, std::wstring_view(item.input).substr(0, 1));
        write(out, console_w, std::wstring_view(item.input).substr(1));
        const auto reply = query(in, out);
        CONSOLE_SCREEN_BUFFER_INFO info{};
        check(GetConsoleScreenBufferInfo(out, &info) && info.srWindow.Left == 0 &&
              info.dwSize.X == 91 && info.srWindow.Bottom - info.srWindow.Top + 1 == 25,
              "cell readback dimensions");
        const COORD origin{0, static_cast<SHORT>(info.srWindow.Top + i)};
        const SHORT width = static_cast<SHORT>(item.native_cells.size());
        record << reply << '\t' << info.dwCursorPosition.Y - info.srWindow.Top + 1 << ';'
               << info.dwCursorPosition.X + 1 << '\t' << read_cells(out, origin, width)
               << '\t' << read_units(out, origin, width) << '\n';
    }
    record.close();
    check(bool(record), "write cell readback evidence");
    return 0;
}

static size_t compare_cell_readback(const std::filesystem::path& exe, const std::filesystem::path& directory,
                                 ReadbackGroup group) {
    const auto cases = cell_cases(group);
    require(cases.size() <= 25, "cell readback cases exceed viewport");
    for (const bool console_w : {false, true}) {
        const auto case_dir = directory / (console_w ? "W" : "UTF8");
        require(std::filesystem::create_directories(case_dir), "cell readback case workspace");
        auto offset = termforge::qt::tui_test::input_bytes().size();
        SessionModel model;
        const std::wstring args = std::wstring(group == ReadbackGroup::wide ? L"--wide-half-child " :
                                              group == ReadbackGroup::vertical ? L"--vertical-mark-child " :
                                                                                L"--isolated-mark-child ") +
                                  (console_w ? L"W" : L"UTF8");
        require(model.resize(91, 25) && model.start(exe.wstring(), args, case_dir.wstring(),
                                                   termforge::qt::tui_test::observe_input),
                "cell readback child startup");
        require(QTest::qWaitFor([&] { return model.finished(); }, product_finish_timeout_ms) &&
                model.natural_exit() && model.exit_code() == 0 && model.error().isEmpty() &&
                model.output_eof() && model.cleanup_verified() && !model.active_processes_after(),
                "cell readback child lifecycle");
        const auto records = QByteArray::fromStdString(read_binary(case_dir / "cell-readback.tsv")).trimmed().split('\n');
        const auto delivered = termforge::qt::tui_test::input_bytes();
        require(records.size() == static_cast<qsizetype>(cases.size()), "cell readback record count");
        for (size_t i = 0; i < cases.size(); ++i) {
            const auto& expected = cases[i];
            const auto& row = model.screen().visible_lines().at(i);
            const auto report = records.at(i).split('\t');
            const auto position = std::to_string(i + 1) + ";" + std::to_string(expected.cursor_column);
            const auto wire = "\x1b[" + position + "R";
            const auto matched = delivered.compare(offset, wire.size(), wire) == 0;
            const auto fail = [&](const char* detail) {
                std::cerr << "cell readback row " << i + 1 << (console_w ? " WriteConsoleW " : " WriteFile ")
                          << records.at(i).constData() << " expected cursor " << position
                          << " source bytes " << termforge::project_line(row).text.size() << '\n';
                throw std::runtime_error(detail);
            };
            if (report.size() != 4 || report[0].toStdString() != position ||
                report[1].toStdString() != position || !matched)
                fail("cell readback child CPR, committed input or native cursor differs");
            offset += wire.size();
            if (termforge::project_line(row).text != QString::fromStdWString(expected.source).toUtf8().toStdString())
                fail("cell readback Qt source bytes differ");
            const auto cells = report[2].split(',');
            const auto chars = report[3].split(',');
            const auto& units = group == ReadbackGroup::wide ? expected.source : expected.native_cells;
            if (cells.size() != static_cast<qsizetype>(expected.native_cells.size()) ||
                chars.size() != static_cast<qsizetype>(units.size()))
                fail("cell readback native character count differs");
            for (qsizetype col = 0; col < cells.size(); ++col) {
                const auto value = QByteArray::number(expected.native_cells.at(col), 16);
                if (!cells[col].startsWith(value + '/')) fail("ReadConsoleOutputW cell differs");
                if (units.size() != expected.native_cells.size() && (col == 1 || col == 2)) {
                    const auto flag = col == 1 ? COMMON_LVB_LEADING_BYTE : COMMON_LVB_TRAILING_BYTE;
                    if ((cells[col].split('/').last().toInt(nullptr, 16) & 0x300) != flag)
                        fail("ReadConsoleOutputW DCH pair attributes differ");
                }
            }
            for (qsizetype unit = 0; unit < chars.size(); ++unit)
                if (chars[unit] != QByteArray::number(units.at(unit), 16)) fail("ReadConsoleOutputCharacterW text differs");
        }
        require(offset == delivered.size(), "unaccounted child input after the last cell report");
        if (group == ReadbackGroup::wide) check_wide_half_display(model, cases);
    }
    return cases.size() * 2;
}
