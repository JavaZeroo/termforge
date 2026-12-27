// Included by the fixed-ConPTY query test in its test-only namespace.
// Read the shown terminal's own Windows client DC after Qt has painted it.
// A cell's measured RGB values describe visible ink, not the identity of a font.
QImage client_glyph_strip(HWND window, const QRect& area) {
    const HDC source = GetDC(window);
    require(source, "terminal client DC unavailable");
    const auto release = qScopeGuard([&] { ReleaseDC(window, source); });
    const HDC memory = CreateCompatibleDC(source);
    require(memory, "terminal capture DC unavailable");
    const auto delete_dc = qScopeGuard([&] { DeleteDC(memory); });
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = area.width();
    info.bmiHeader.biHeight = -area.height();
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* pixels = nullptr;
    const HBITMAP image = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    require(image, "terminal capture bitmap unavailable");
    const auto delete_image = qScopeGuard([&] { DeleteObject(image); });
    const HGDIOBJ previous = SelectObject(memory, image);
    require(previous && previous != HGDI_ERROR, "terminal capture bitmap selection failed");
    const auto restore = qScopeGuard([&] { SelectObject(memory, previous); });
    require(BitBlt(memory, 0, 0, area.width(), area.height(), source, area.x(), area.y(), SRCCOPY)
                && GdiFlush(), "terminal client raster unavailable");
    return QImage(static_cast<const uchar*>(pixels), area.width(), area.height(),
                  area.width() * 4, QImage::Format_RGB32).copy();
}

QJsonArray compare_native_glyphs(SessionModel& model, const QJsonArray& samples, const QJsonArray& distinct_rows) {
    require(QGuiApplication::platformName() == QStringLiteral("windows"),
            "native glyph test requires the Windows platform plugin");
    const int offset = qEnvironmentVariableIntValue("TF_PROBE_TOP");
    require(offset == 24 || offset == 25 || offset == 26, "invalid diagnostic offset");
    QWidget host;
    termforge::qt::TerminalWidget terminal(model, &host);
    const int margin = terminal.content_margin();
    const int width = terminal.cell_width(), height = terminal.cell_height();
    terminal.resize(2 * margin + 91 * width, 3 * margin + 26 * height);
    terminal.move(2, offset);
    host.resize(terminal.width() + 4, terminal.height() + 28);
    host.setWindowFlag(Qt::WindowStaysOnTopHint);
    host.show();
    require(QTest::qWaitForWindowExposed(&host, 3000), "terminal was not exposed");
    terminal.refresh_session();
    termforge::qt::test::PaintObservations frame;
    terminal.set_cell_paint_observer_for_test(termforge::qt::test::record_painted_cells(frame));
    terminal.repaint();
    QGuiApplication::sync();
    terminal.set_cell_paint_observer_for_test({});
    const HWND window = reinterpret_cast<HWND>(host.winId());
    DWORD owner = 0;
    require(GetWindowThreadProcessId(window, &owner) && owner == GetCurrentProcessId() &&
            IsWindowVisible(window), "glyph window is not owned and visible");
    const auto dpr = terminal.devicePixelRatioF();
    const auto px = [&](int dip) { return qRound(dip * dpr); };
    const int first = samples.first().toObject().value("row").toInt() - 1;
    const int last = samples.last().toObject().value("row").toInt() - 1;
    require(first == 2 && last == 13, "unexpected native glyph row bounds");
    const int left = px(margin + 2), top = px(margin + offset + first * height);
    const QRect area(left, top, px(margin + 2 + 22 * width) - left, px(margin + offset + (last + 1) * height) - top);
    const auto image = client_glyph_strip(window, area);
    require(!image.isNull(), "terminal client capture failed");
    const auto artifacts = qEnvironmentVariable("TERMFORGE_TEST_ARTIFACTS");
    if (!artifacts.isEmpty()) {
        require(QDir().mkpath(artifacts) &&
                image.save(QDir(artifacts).filePath(QStringLiteral("native-glyph-frame.png"))),
                "could not preserve the native glyph frame");
    }
    std::vector<QByteArray> fingerprints;
    QJsonArray observations;
    bool matches = true;
    bool glyphs_available = true;
    for (const auto item : samples) {
        const auto sample = item.toObject();
        const int row = sample.value("row").toInt() - 1;
        const int end = sample.value("cursor_column").toInt() - 1;
        const auto counts = sample.value("ink_pixels").toArray();
        require(row == first + static_cast<int>(fingerprints.size()) &&
                end >= 6 && end <= 10 && counts.size() == end - 5,
                "invalid native reference cell bounds");
        const int y = px(margin + offset + row * height) - top;
        const int bottom = px(margin + offset + (row + 1) * height) - top;
        const QRgb padding = image.pixel(px(margin + 2 + 21 * width) - left, y);
        const QRgb paper = image.pixel(px(margin + 2 + 5 * width) - left, y);
        QRgb strongest = paper;
        int max_contrast = 0;
        QByteArray rgb, interior;
        QJsonArray measured, shaped, delimiters;
        const auto& line = model.screen().visible_lines().at(row);
        for (int column = 4; column < 22; ++column) {
            const int x = px(margin + 2 + column * width) - left;
            const int right = px(margin + 2 + (column + 1) * width) - left;
            const QRgb background = column <= end + 1 ? paper : padding;
            int ink = 0;
            QByteArray tile;
            for (int yy = y; yy < bottom; ++yy) {
                for (int xx = x; xx < right; ++xx) {
                    const auto pixel = image.pixel(xx, yy);
                    if ((pixel & 0xffffff) != (background & 0xffffff)) ++ink;
                    if (column >= 5 && column < end) {
                        const int contrast = std::abs(qRed(pixel) - qRed(paper)) +
                                             std::abs(qGreen(pixel) - qGreen(paper)) +
                                             std::abs(qBlue(pixel) - qBlue(paper));
                        if (contrast > max_contrast) { strongest = pixel; max_contrast = contrast; }
                    }
                    if (column <= end + 1) {
                        tile.append(static_cast<char>(qRed(pixel)));
                        tile.append(static_cast<char>(qGreen(pixel)));
                        tile.append(static_cast<char>(qBlue(pixel)));
                        // This middle region contains the terminal's native key
                        // strokes and excludes the one-pixel enclosure.
                        if (column >= 5 && column < end && xx >= x + (right - x + 4) / 5 &&
                            xx < right - (right - x + 4) / 5 && yy >= y + (bottom - y) / 4 + 1 &&
                            yy < bottom - (bottom - y) / 4 - 1) {
                            interior.append(static_cast<char>(qRed(pixel)));
                            interior.append(static_cast<char>(qGreen(pixel)));
                            interior.append(static_cast<char>(qBlue(pixel)));
                        }
                    }
                }
            }
            if (column >= 5 && column < end) {
                measured.append(ink);
                rgb += tile;
                matches &= (ink > 0) == (counts.at(column - 5).toInt(-1) > 0);
                const auto& cell = line[column];
                if (cell.width) {
                    const auto& glyphs = frame.at({static_cast<size_t>(row), static_cast<size_t>(column)});
                    require(glyphs.source == cell.text, "native paint trace differs from the displayed cell");
                    QJsonArray families, indexes;
                    for (const auto& family : glyphs.families) families.append(family);
                    for (const auto index : glyphs.indexes) indexes.append(static_cast<qint64>(index));
                    shaped.append(QJsonObject{{"cell", column}, {"families", families}, {"missing", glyphs.missing},
                                              {"shaped_hex", QString::fromLatin1(glyphs.shaped_text.toUtf8().toHex())},
                                              {"indexes", indexes},
                                              {"glyphs", glyphs.glyphs}});
                    if (counts.at(column - 5).toInt() > 0)
                        glyphs_available &= glyphs.missing == 0 && glyphs.glyphs > 0;
                }
            } else if (column == 4 || column == end || column == end + 1) {
                matches &= ink > 0;  // '|', '|', 'Z' on the same reference row.
                delimiters.append(QJsonObject{{"column", column}, {"ink", ink},
                    {"rgb_sha256", QString::fromLatin1(QCryptographicHash::hash(tile, QCryptographicHash::Sha256).toHex())}});
            } else {
                matches &= ink == 0;  // The reference ends immediately after Z.
            }
        }
        fingerprints.push_back(QCryptographicHash::hash(rgb, QCryptographicHash::Sha256).toHex());
        const QPointF from(margin + 5 * width + 1, margin + row * height + height / 2);
        const QPointF to(margin + end * width + 1, from.y());
        QMouseEvent press(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&terminal, &press);
        QApplication::sendEvent(&terminal, &move);
        QApplication::sendEvent(&terminal, &release);
        const auto copied = terminal.copy_selection();
        const auto source = sample.value("line_text").toString().toUtf8();
        require(copied.status == termforge::SelectionCopyStatus::ok &&
                copied.text == source.sliced(5, source.size() - 7).toStdString(),
                "the displayed selection changed the source bytes");
        const QJsonObject observation{{"row", row + 1}, {"client_ink", measured}, {"paint_layout", shaped},
            {"delimiters", delimiters}, {"selected_hex", QString::fromStdString(hex(copied.text))},
            {"background", QColor::fromRgb(paper).name()}, {"strongest_ink", QColor::fromRgb(strongest).name()},
            {"interior_sha256", QString::fromLatin1(QCryptographicHash::hash(interior, QCryptographicHash::Sha256).toHex())},
            {"rgb_sha256", QString::fromLatin1(fingerprints.back())}, {"dpi", static_cast<int>(GetDpiForWindow(window))},
            {"diagnostic_top", offset}, {"cell_dip", QJsonArray{width, height}}, {"dpr", dpr}};
        std::cerr << "native glyph " << QJsonDocument(observation).toJson(QJsonDocument::Compact).toStdString() << '\n';
        observations.append(observation);
    }
    for (const auto entry : distinct_rows) {
        const auto pair = entry.toArray();
        require(pair.size() == 2, "invalid distinct glyph reference pair");
        const auto a = pair.at(0).toInt(-1) - first - 1, b = pair.at(1).toInt(-1) - first - 1;
        require(a >= 0 && b >= 0 && a < samples.size() && b < samples.size(),
                "bad reference glyph comparison rows");
        require(fingerprints.at(a) != fingerprints.at(b), "two distinct reference glyphs have identical pixels");
    }
    require(matches, "native terminal differs from original blank / ink cells or delimiters");
    require(glyphs_available, "painted layout reports missing visible glyphs");
    return observations;
}
