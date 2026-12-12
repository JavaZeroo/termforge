#pragma once
#include "../../experiments/core/grapheme_capacity.hpp"
#include <QPainter>
#include <algorithm>
#include <string_view>

namespace termforge::qt {
inline void paint_cell_text(QPainter& painter, const QRectF& area, std::string_view bytes,
                            bool mark_fragment = false) {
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
            // Keep the native strokes of the terminal's digit or symbol. A
            // one-cell enclosure leaves more detail than shrinking a color emoji.
            const qreal height = (std::min)(area.height(), qreal(painter.fontMetrics().capHeight() + 6));
            QRectF frame(area.left(), area.center().y() - height / 2, area.width(), height);
            frame.adjust(0.5, 0.5, -0.5, -0.5);
            if (frame.width() >= 2 && frame.height() >= 2) {
                auto outline = painter.pen().color();
                outline.setAlphaF(outline.alphaF() * 0.55);
                painter.save();
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(outline, 1));
                painter.drawRoundedRect(frame, 2, 2);
                painter.restore();
            }
            painter.drawText(area, align, QString(QLatin1Char(key)));
            return;
        }
    }
    auto text = QString::fromUtf8(bytes.data(), static_cast<qsizetype>(bytes.size()));
    if (mark_fragment && !text.isEmpty()) {
        const auto first = text.front();
        const char32_t scalar = first.isHighSurrogate() && text.size() > 1 ?
            QChar::surrogateToUcs4(first, text.at(1)) : first.unicode();
        // The blank supports the isolated accent only while shaping its glyph.
        // Source text, Find offsets and clipboard contents use the original scalar.
        if (termforge::supports_isolated_nonspacing_mark(scalar)) text.prepend(QChar::Nbsp);
    }
    painter.drawText(area, align, text);
}
}  // namespace termforge::qt
