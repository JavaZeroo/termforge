// Exercise each writer in one live session, keeping every row for a final
// comparison with the Win32 reads captured immediately after its CPR.
struct IsolatedMarkCase {
    std::wstring input;
    std::wstring source;
    std::wstring native_cells;
    int cursor_column;
};

static std::vector<IsolatedMarkCase> isolated_mark_cases() {
    const std::wstring full(4096, L'\u0301');
    std::vector<IsolatedMarkCase> cases{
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

static int isolated_mark_child(bool console_w) {
    using namespace tf_mark_readback;
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    configure_child(in, out);
    std::ofstream record("isolated-mark.tsv", std::ios::binary);
    check(bool(record), "open isolated mark evidence");
    const auto cases = isolated_mark_cases();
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
              "isolated mark dimensions");
        const COORD origin{0, static_cast<SHORT>(info.srWindow.Top + i)};
        const SHORT width = static_cast<SHORT>(item.native_cells.size());
        record << reply << '\t' << info.dwCursorPosition.Y - info.srWindow.Top + 1 << ';'
               << info.dwCursorPosition.X + 1 << '\t' << read_cells(out, origin, width)
               << '\t' << read_units(out, origin, width) << '\n';
    }
    record.close();
    check(bool(record), "write isolated mark evidence");
    return 0;
}

static int compare_isolated_marks(const std::filesystem::path& exe, const std::filesystem::path& directory) {
    const auto cases = isolated_mark_cases();
    require(cases.size() <= 25, "isolated mark cases exceed viewport");
    for (const bool console_w : {false, true}) {
        const auto case_dir = directory / (console_w ? "W" : "UTF8");
        require(std::filesystem::create_directory(case_dir), "isolated mark case workspace");
        auto offset = termforge::qt::tui_test::input_bytes().size();
        SessionModel model;
        const auto args = console_w ? L"--isolated-mark-child W" : L"--isolated-mark-child UTF8";
        require(model.resize(91, 25) && model.start(exe.wstring(), args, case_dir.wstring(),
                                                   termforge::qt::tui_test::observe_input),
                "isolated mark child startup");
        require(QTest::qWaitFor([&] { return model.finished(); }, product_finish_timeout_ms) &&
                model.natural_exit() && model.exit_code() == 0 && model.error().isEmpty() &&
                model.output_eof() && model.cleanup_verified() && !model.active_processes_after(),
                "isolated mark child lifecycle");
        const auto records = QByteArray::fromStdString(read_binary(case_dir / "isolated-mark.tsv")).trimmed().split('\n');
        const auto delivered = termforge::qt::tui_test::input_bytes();
        require(records.size() == static_cast<qsizetype>(cases.size()), "isolated mark record count");
        for (size_t i = 0; i < cases.size(); ++i) {
            const auto& expected = cases[i];
            const auto& row = model.screen().visible_lines().at(i);
            const auto report = records.at(i).split('\t');
            const auto position = std::to_string(i + 1) + ";" + std::to_string(expected.cursor_column);
            const auto wire = "\x1b[" + position + "R";
            const auto found = delivered.find(wire, offset);
            const auto fail = [&](const char* detail) {
                std::cerr << "isolated row " << i + 1 << (console_w ? " WriteConsoleW " : " WriteFile ")
                          << records.at(i).constData() << " expected cursor " << position
                          << " source bytes " << termforge::project_line(row).text.size() << '\n';
                throw std::runtime_error(detail);
            };
            if (report.size() != 4 || report[0].toStdString() != position ||
                report[1].toStdString() != position || found == std::string::npos)
                fail("isolated mark child CPR, committed input or native cursor differs");
            offset = found + wire.size();
            if (termforge::project_line(row).text != QString::fromStdWString(expected.source).toUtf8().toStdString())
                fail("isolated mark Qt source bytes differ");
            const auto cells = report[2].split(',');
            const auto chars = report[3].split(',');
            if (cells.size() != static_cast<qsizetype>(expected.native_cells.size()) || chars.size() != cells.size())
                fail("isolated mark native character count differs");
            for (qsizetype col = 0; col < cells.size(); ++col) {
                const auto value = QByteArray::number(expected.native_cells.at(col), 16);
                if (!cells[col].startsWith(value + '/') || chars[col] != value)
                    fail("isolated mark Win32 WCHAR projections differ");
            }
        }
    }
    std::cout << "{\"schema\":\"termforge-isolated-mark-readback-v1\",\"cases\":" << cases.size() * 2 << "}\n";
    return 0;
}
