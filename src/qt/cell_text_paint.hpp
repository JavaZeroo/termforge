#pragma once
#include <QGlyphRun>
#include <QPainter>
#include <QTextLayout>
#include <algorithm>
#include <string_view>

namespace termforge::qt {
inline void paint_cell_text(QPainter& painter, const QRectF& area, std::string_view bytes) {
    constexpr auto align = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine;
    constexpr std::string_view vs16 = "\xef\xb8\x8f", enclosing_keycap = "\xe2\x83\xa3";
    const auto key = bytes.empty() ? '\0' : bytes.front();
    if (bytes.size() >= 4 && ((key >= '0' && key <= '9') || key == '#' || key == '*')) {
        auto marks = bytes.substr(1);
        if (marks.substr(0, vs16.size()) == vs16) {
            marks.remove_prefix(vs16.size());
            if (marks.empty()) {
                painter.drawText(area, align, QString(QLatin1Char(key)));
                return;
            }
        }
        if (marks == enclosing_keycap) {
            // Shape the complete qualified keycap for either input spelling.
            // Fit its horizontal extent to the cell before the widget clip applies.
            const auto text = QString(QLatin1Char(key)) + QStringLiteral("\ufe0f\u20e3");
            QTextLayout layout(text, painter.font(), painter.device());
            layout.beginLayout();
            auto line = layout.createLine();
            line.setNumColumns(static_cast<int>(text.size()));
            layout.endLayout();
            auto bounds = line.naturalTextRect();
            for (const auto& run : layout.glyphRuns()) bounds = bounds.united(run.boundingRect());
            if (bounds.width() > 0 && bounds.height() > 0) {
                painter.save();
                painter.translate(area.center());
                painter.scale((std::min)(qreal(1), area.width() / bounds.width()),
                              (std::min)(qreal(1), area.height() / bounds.height()));
                layout.draw(&painter, -bounds.center());
                painter.restore();
                return;
            }
        }
    }
    painter.drawText(area, align, QString::fromUtf8(bytes.data(), static_cast<qsizetype>(bytes.size())));
}
}  // namespace termforge::qt
