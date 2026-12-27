// Drive the popup in its own Qt event loop. At the lower limit the
// unavailable action must leave the font and the child alone.
void choose_zoom(termforge::qt::TerminalWidget& terminal, bool out, bool enabled) {
    bool found = false;
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, &terminal, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu || !menu->isVisible()) return;
        watch.stop();
        for (auto* action : menu->actions()) {
            if (action->text() != (out ? "Zoom Out" : "Zoom In")) continue;
            found = menu->parentWidget() == &terminal && action->isEnabled() == enabled;
            if (enabled && found) {
                menu->setActiveAction(action);
                QTest::keyClick(menu, Qt::Key_Return);
                return;
            }
        }
        menu->close();
    });
    watch.start(20);
    const auto point = terminal.rect().center();
    QContextMenuEvent event(QContextMenuEvent::Keyboard, point, terminal.mapToGlobal(point));
    QApplication::sendEvent(&terminal, &event);
    require(found, "missing zoom action or incorrect lower limit");
}

// The original editor supplies the steps, the lower limit and the CPRs.
// The product uses its bundled font. Derive the grid from its measured
// pitch and the unchanged available area, including the reserved status row.
int compare_font_zoom(const std::filesystem::path& exe, const std::filesystem::path& directory,
                      const std::filesystem::path& reference) {
    using termforge::qt::TerminalWidget;
    const auto fixture = QJsonDocument::fromJson(QByteArray::fromStdString(read_binary(reference))).object();
    const auto cases = fixture.value("cases").toArray();
    require(cases.size() == 9 && fixture.value("initial_grid").toArray() == QJsonArray{91, 25} &&
            fixture.value("fresh_sessions_per_case_and_probe").toInt() == 2 &&
            fixture.value("shell_extra_input_hex").toString("missing").isEmpty(), "missing zoom reference");
    TerminalWidget::setHistoryScrollbarEnabledForTest(false);
    int checked = 0, saturated = 0, menu_steps = 0;
    for (qsizetype index = 0; index <= cases.size(); ++index) {
        const bool menu = index == cases.size();
        const auto entry = cases.at(menu ? 0 : index);
        const auto scenario = entry.toObject().value("name").toString();
        if (menu) require(scenario == "base", "expected base control for menu zoom");
        const auto steps = entry.toObject().value("steps").toArray();
        const auto workspace = directory / std::to_string(index);
        require(!steps.isEmpty() && std::filesystem::create_directory(workspace), "missing font steps");
        std::string sources, replies;
        for (const auto item : steps) {
            const auto row = item.toArray();
            const auto source = row.at(1).toString().toLatin1();
            require(row.size() == 12 && QByteArray::fromHex(source).toHex() == source,
                    "invalid zoom application input");
            sources += source.toStdString() + '\n';
        }
        write_binary(workspace / "sources.hex", sources);
        SessionModel model;
        TerminalWidget terminal(model);
        const int margin = terminal.content_margin(), w = terminal.cell_width(), h = terminal.cell_height();
        const auto size = [=](int columns) { return QSize(2 * margin + columns * w, 3 * margin + 26 * h); };
        auto frame = size(91);
        terminal.resize(frame);
        terminal.show();
        terminal.activateWindow();
        terminal.setFocus();
        require(QTest::qWaitFor([&] { return terminal.hasFocus(); }, child_reply_timeout_ms) &&
                model.start(exe.wstring(), L"--gated-grid-child", workspace.wstring()) &&
                model.uses_host_resize_maps(), "cannot start font zoom child");
        int points = 11, previous_pitch = 0, bottom_row = 25;
        for (qsizetype i = 0; i < steps.size(); ++i) {
            const auto step = steps.at(i).toArray();
            const auto action = step.at(0).toString();
            const int pitch = step.at(6).toInt();
            const auto id = std::to_string(i);
            if (action == "out" || action == "in") {
                const bool out = action == "out";
                require(pitch > 0 && pitch == step.at(10).toInt(), "missing original editor pitch");
                if (out && pitch == previous_pitch) {
                    require(points == 2, "unexpected lower zoom limit");
                    ++saturated;
                    if (saturated == 1) choose_zoom(terminal, true, false);
                } else {
                    require(out ? pitch < previous_pitch : pitch > previous_pitch, "unexpected font direction");
                    points += out ? -1 : 1;
                }
                if (menu) choose_zoom(terminal, out, true);
                else QTest::keyClick(&terminal, out ? Qt::Key_Minus : Qt::Key_Equal, Qt::ControlModifier);
            } else if (action == "narrow" || action == "wide") {
                frame = size(action == "narrow" ? 61 : 91);
                terminal.resize(frame);
            } else {
                require(action == "base" || action == "restore" || action == "write" || action == "idle",
                        "unexpected font action");
            }
            previous_pitch = pitch;
            require(terminal.size() == frame && terminal.font().pointSize() == points,
                    "zoom changed the window size or skipped a point");
            const int cw = terminal.cell_width(), ch = terminal.cell_height();
            const int columns = std::clamp((frame.width() - 2 * margin) / cw, 1, 500);
            const int rows = std::clamp((frame.height() - 3 * margin) / ch - 1, 1, 200);
            const auto grid = std::to_string(columns) + "x" + std::to_string(rows);
            std::cerr << "font " << scenario.toStdString() << '/' << id << ' ' << points << "pt " << grid << '\n';
            require(QTest::qWaitFor([&] {
                const auto state = model.resize_state();
                return !state.pending && state.requested_columns == columns && state.requested_rows == rows &&
                       state.transport_columns == columns && state.transport_rows == rows &&
                       model.screen().width() == columns && model.screen().height() == rows;
            }, child_reply_timeout_ms), "zoom did not synchronize the grid");
            auto rc = step.at(4).toArray();
            int r = rc.at(0).toInt(), c = rc.at(1).toInt();
            require(r > 0 && c > 0 && step.at(8).toString().toStdString() ==
                    hex("\x1b[" + std::to_string(r) + ";" + std::to_string(c) + 'R'),
                    "Shell and Telnet cursor controls differ");
            // The last line follows the new lower edge on shrink and keeps
            // that row when the viewport grows back, even with another font.
            if (scenario == "history") {
                bottom_row = (std::min)(bottom_row, rows);
                r = bottom_row;
            }
            check_grid_receiver(model, workspace, scenario, id, grid,
                                std::to_string(r) + ";" + std::to_string(c), replies);
            terminal.refresh_session();
            terminal.grab();
            QInputMethodQueryEvent query(Qt::ImCursorRectangle);
            QApplication::sendEvent(&terminal, &query);
            require(terminal.painted_page() && query.value(Qt::ImCursorRectangle).toRect() ==
                    QRect(margin + (c - 1) * cw, margin + (r - 1) * ch, cw, ch),
                    "font change left the input method at a stale caret");
            if (!menu && scenario == "base" && i == 0) {
                QInputMethodEvent composition(QStringLiteral("ni"), {});
                QApplication::sendEvent(&terminal, &composition);
                QTest::keyClick(&terminal, Qt::Key_Minus, Qt::ControlModifier);
                require(terminal.font().pointSize() == points, "zoom out interrupted composition");
                QTest::keyClick(&terminal, Qt::Key_Equal, Qt::ControlModifier);
                require(terminal.font().pointSize() == points, "zoom in interrupted composition");
                QInputMethodEvent cancel;
                QApplication::sendEvent(&terminal, &cancel);
            }
            if (menu) ++menu_steps;
            else ++checked;
        }
        finish_grid_receiver(model, workspace, replies);
    }
    require(checked == 73 && saturated == 3 && menu_steps == 6, "zoom control count differs");
    std::cout << "{\"scenario\":\"font-zoom\",\"steps\":" << checked << ",\"menu_steps\":" << menu_steps
              << ",\"cleanup_verified\":true}\n";
    return 0;
}
