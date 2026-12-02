#pragma once
#include "../../experiments/core/text_document.hpp"
#include <QString>

namespace termforge::qt {
// Screen owns the cells and the soft-wrap links. Follow one glyph at a time
// so selecting from a long wrapped line never requires copying the whole line.
struct SelectionGlyphCursor {
    size_t row, glyph;
    DocumentLine line;

    const TextSpan& span() const { return line.projection.spans[glyph]; }
    QString text() const {
        const auto& s = span();
        return QString::fromUtf8(line.projection.text.data() + s.byte_begin,
                                 static_cast<qsizetype>(s.byte_end - s.byte_begin));
    }
    bool step(const TextDocument& document, bool forward) {
        if (forward && glyph + 1 < line.projection.spans.size()) { ++glyph; return true; }
        if (!forward && glyph > 0) { --glyph; return true; }
        if (forward ? !line.joins_next : (row == 0 || !document.meta(row - 1).joins_next)) return false;
        row = forward ? row + 1 : row - 1;
        line = document.line(row);
        if (line.projection.spans.empty()) return false;
        glyph = forward ? 0 : line.projection.spans.size() - 1;
        return true;
    }
};

inline std::optional<SelectionGlyphCursor> glyph_cursor(const TextDocument& document, TextPosition position) {
    const auto row = document.index_of(position.line_id);
    if (!row) return std::nullopt;
    SelectionGlyphCursor cursor{*row, 0, document.line(*row)};
    const auto& spans = cursor.line.projection.spans;
    while (cursor.glyph < spans.size() && spans[cursor.glyph].column_end <= position.column) ++cursor.glyph;
    return cursor;
}
} // namespace termforge::qt
