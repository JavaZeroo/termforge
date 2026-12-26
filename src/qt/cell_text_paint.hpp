#pragma once
#include "../../experiments/core/grapheme_capacity.hpp"
#include <QPainter>
#include <QTextLayout>
#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <string_view>

namespace termforge::qt {
inline QString cell_paint_text(QPainter& painter, const QRectF& area, std::string_view bytes,
                               bool mark_fragment) {
    constexpr std::string_view vs16 = "\xef\xb8\x8f", enclosing_keycap = "\xe2\x83\xa3";
    const auto key = bytes.empty() ? '\0' : bytes.front();
    if (bytes.size() >= 4 && ((key >= '0' && key <= '9') || key == '#' || key == '*')) {
        auto marks = bytes.substr(1);
        if (marks.substr(0, vs16.size()) == vs16) {
            marks.remove_prefix(vs16.size());
            if (marks.empty()) return QString(QLatin1Char(key));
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
            return QString(QLatin1Char(key));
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
    return text;
}

// The observer sees the layout that drew the text, including any fallback
// runs. The reference is valid only for the duration of the callback.
class CellTextPainter {
public:
    using Observer = std::function<void(size_t, size_t, std::string_view, const QTextLayout&)>;

    CellTextPainter(QPainter& painter, const Observer& observer) : painter_(painter), observer_(observer) {}

    void paint(size_t row, size_t column, const QRectF& area, std::string_view bytes, bool mark_fragment) {
        const auto draw = [&](const QTextLayout& layout) {
            const auto line = layout.lineAt(0);
            // QTextLine::height rounds up. Centre the actual, unrounded ascent
            // and descent just as single-line QPainter text does.
            const auto top = area.y() + (area.height() - line.ascent() - line.descent()) / 2;
            const auto left = painter_.layoutDirection() == Qt::RightToLeft ?
                area.right() - line.horizontalAdvance() : area.x();
            line.draw(&painter_, QPointF(left, top));
            if (observer_) observer_(row, column, bytes, layout);
        };
        if (bytes.size() == 1 && bytes.front() >= ' ' && bytes.front() <= '~') {
            auto& cached = ascii_[static_cast<size_t>(bytes.front() - ' ')];
            if (!cached) {
                cached.emplace(QString(QLatin1Char(bytes.front())), painter_.font());
                shape(*cached);
            }
            draw(*cached);
        } else {
            QTextLayout layout(cell_paint_text(painter_, area, bytes, mark_fragment), painter_.font());
            shape(layout);
            draw(layout);
        }
    }

private:
    QPainter& painter_;
    const Observer& observer_;
    // Font, device and layout direction stay fixed within one paint event.
    // Discard the cache with the painter, including on font or DPI changes.
    std::array<std::optional<QTextLayout>, 95> ascii_;

    void shape(QTextLayout& layout) const {
        QTextOption option(Qt::AlignLeft);
        option.setTextDirection(painter_.layoutDirection());
        option.setWrapMode(QTextOption::NoWrap);
        layout.setTextOption(option);
        layout.setCacheEnabled(true);
        layout.beginLayout();
        auto line = layout.createLine();
        line.setLineWidth(0x01000000);
        layout.endLayout();
    }
};
}  // namespace termforge::qt
