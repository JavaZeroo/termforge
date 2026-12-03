// Test helpers included by query_reply_test.cpp. The native WCHAR grid can
// report the BMP base and suffix locations. The Qt document observes full text.
std::string dense_native_grid(HANDLE output, const CONSOLE_SCREEN_BUFFER_INFO& info) {
    auto rect = info.srWindow;
    const SHORT width = rect.Right - rect.Left + 1;
    const SHORT height = rect.Bottom - rect.Top + 1;
    require((width == 8 || width == 61 || width == 91) && height == 25, "dense grid dimensions differ");
    std::vector<CHAR_INFO> cells(static_cast<size_t>(width) * height);
    require(ReadConsoleOutputW(output, cells.data(), {width, height}, {0, 0}, &rect) &&
            rect.Left == info.srWindow.Left && rect.Top == info.srWindow.Top &&
            rect.Right == info.srWindow.Right && rect.Bottom == info.srWindow.Bottom,
            "dense native read incomplete");
    std::string ascii;
    for (const auto& cell : cells) ascii += cell.Char.UnicodeChar <= 127 ? static_cast<char>(cell.Char.UnicodeChar) : '?';
    return ascii;
}

int compare_dense_mark_reflow(const std::filesystem::path& exe, const std::filesystem::path& directory) {
    std::string source, glyphs, accents;
    for (int i = 0; i < 4096; ++i) accents += "\xcc\x81";
    for (char id = 'A'; id <= 'I'; ++id) {
        source += std::string(1, id) + accents + "1234567";
        glyphs += std::string(1, id) + "1234567";
    }
    source += 'X';
    glyphs += 'X';
    write_binary(directory / "sources.hex", hex("\x1b[2J\x1b[H" + source) + "\n\n\n\n21\n");
    SessionModel model;
    require(model.resize(8, 25) && model.start(exe.wstring(), L"--dense-mark-child", directory.wstring()),
            "dense mark child did not start");
    const std::array<int, 5> widths{8, 91, 61, 91, 8};
    std::string expected_replies;
    for (size_t phase = 0; phase < widths.size(); ++phase) {
        const int width = widths[phase];
        if (phase == widths.size() - 1) { glyphs += '!'; source += '!'; }
        require(model.resize(width, 25) && QTest::qWaitFor([&] {
            const auto state = model.resize_state();
            return !state.pending && state.transport_columns == width && model.screen().width() == width;
        }, child_reply_timeout_ms), "dense mark resize did not settle");
        const auto id = std::to_string(phase);
        write_binary(directory / ("release-" + id), "");
        require(QTest::qWaitFor([&] { return std::filesystem::exists(directory / ("done-" + id)); },
                                child_reply_timeout_ms), "dense mark child phase incomplete");
        const auto native = read_binary(directory / ("dense-grid-" + id));
        const auto start = native.find_first_not_of(' ');
        const auto& lines = model.screen().visible_lines();
        require(start != std::string::npos && start % width == 0 && native.size() == size_t(width * 25) &&
                glyphs.size() <= native.size() - start &&
                native == std::string(start, ' ') + glyphs + std::string(native.size() - start - glyphs.size(), ' '),
                "dense native grid lost a base or suffix after resizing");
        std::string text;
        for (const auto& line : lines) text += termforge::project_line(line).text;
        require(text == source, "dense Qt grid lost or duplicated marked text after resizing");
        for (size_t i = 0; i < 9; ++i) {
            const size_t rank = start + 8 * i;
            const auto& cell = lines.at(rank / width).at(rank % width);
            require(cell.width == 1 && cell.marks == 4096 &&
                    cell.text == std::string(1, static_cast<char>('A' + i)) + accents,
                    "dense Qt marked base lost its text or position");
        }
        const size_t cursor = start + glyphs.size();
        const auto position = std::to_string(cursor / width + 1) + ";" + std::to_string(cursor % width + 1);
        require(read_binary(directory / ("cursor-" + id)) == position, "dense native cursor differs");
        expected_replies += hex("\x1b[" + position + 'R') + "\n";
    }
    require(QTest::qWaitFor([&] { return model.finished(); }, child_reply_timeout_ms) && model.natural_exit() &&
            model.exit_code() == 0 && model.error().isEmpty() && model.output_eof() && model.cleanup_verified() &&
            !model.active_processes_after(), "dense mark child lifecycle differs");
    require(read_binary(directory / "replies.hex") == expected_replies, "dense child CPR differs");
    std::cout << "{\"schema\":\"termforge-dense-mark-reflow-v1\",\"phases\":5,\"bases\":9}\n";
    return 0;
}
