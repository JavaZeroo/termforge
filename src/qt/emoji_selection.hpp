#pragma once

#include "../../experiments/core/text_selection.hpp"
#include <QRegularExpression>
#include <deque>

namespace termforge::qt {
// Screen owns the cells and the soft-wrap links. Follow one glyph at a time
// so selecting from a long wrapped line never requires copying the whole line.
struct EmojiSelectionCursor {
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

inline std::optional<TextRange> emoji_at(const TextDocument& document, TextPosition position) {
    const auto row = document.index_of(position.line_id);
    if (!row) return std::nullopt;
    EmojiSelectionCursor clicked{*row, 0, document.line(*row)};
    const auto& spans = clicked.line.projection.spans;
    while (clicked.glyph < spans.size() && spans[clicked.glyph].column_end <= position.column) ++clicked.glyph;
    if (clicked.glyph == spans.size() || position.column < clicked.span().column_begin) return std::nullopt;

    // Screen's combining marks already belong to the base cell, but ZWJ,
    // regional indicators and skin tones each have a physical cell. Include
    // possible neighbours across soft wraps and let Qt segment their text.
    enum class Kind { other, emoji, joiner, regional, modifier };
    static const QRegularExpression emoji_base(QStringLiteral(
        R"(^(?:\p{Extended_Pictographic}|\p{Emoji_Presentation}|[#*0-9]\x{fe0f}?\x{20e3}))"));
    const auto kind = [](const QString& text) {
        if (text.isEmpty()) return Kind::other;
        const auto cp = text.toUcs4().front();
        if (cp == 0x200d) return Kind::joiner;
        if (cp >= 0x1f1e6 && cp <= 0x1f1ff) return Kind::regional;
        if (cp >= 0x1f3fb && cp <= 0x1f3ff) return Kind::modifier;
        return emoji_base.match(text).hasMatch() ? Kind::emoji : Kind::other;
    };
    struct Part { QString text; Kind kind; TextPosition begin, end; };
    const auto part = [&](const EmojiSelectionCursor& cursor) {
        const auto s = cursor.text();
        return Part{s, kind(s), *document.position(cursor.row, cursor.span().column_begin),
                    *document.position(cursor.row, cursor.span().column_end)};
    };
    std::deque<Part> parts{part(clicked)};
    if (parts.front().kind == Kind::other) return std::nullopt;
    if (parts.front().kind == Kind::regional) {
        // RI pairs depend on the parity of the preceding run. Keep at most
        // the adjacent pair, even for a long uninterrupted row of flags.
        auto cursor = clicked;
        bool odd = false;
        std::optional<Part> previous;
        while (cursor.step(document, false) && kind(cursor.text()) == Kind::regional) {
            if (!previous) previous = part(cursor);
            odd = !odd;
        }
        if (odd) parts.push_front(*previous);
        else {
            cursor = clicked;
            if (cursor.step(document, true) && kind(cursor.text()) == Kind::regional)
                parts.push_back(part(cursor));
        }
    } else {
        for (const bool forward : {false, true}) {
            auto cursor = clicked;
            while (cursor.step(document, forward)) {
                const auto next = part(cursor);
                const auto left = forward ? parts.back().kind : next.kind;
                const auto right = forward ? next.kind : parts.front().kind;
                if (left == Kind::other || right == Kind::other) break;
                if (!(left == Kind::joiner || right == Kind::joiner || right == Kind::modifier)) break;
                if (parts.size() >= TextSelection::maximum_snapshot_bytes / sizeof(Part)) return std::nullopt;
                if (forward) parts.push_back(next);
                else parts.push_front(next);
            }
        }
    }

    QString run;
    qsizetype hit = 0;
    for (const auto& atom : parts) {
        if (atom.begin.line_id == position.line_id && atom.begin.column == clicked.span().column_begin)
            hit = run.size();
        run += atom.text;
    }
    static const QRegularExpression clusters(QStringLiteral(R"(\X)"));
    static const QRegularExpression presentation(QStringLiteral(
        R"(\p{Emoji_Presentation}|\p{Extended_Pictographic}\x{fe0f}|[#*0-9]\x{fe0f}?\x{20e3})"));
    auto matches = clusters.globalMatch(run);
    while (matches.hasNext()) {
        const auto m = matches.next();
        if (hit >= m.capturedEnd()) continue;
        if (!presentation.matchView(m.capturedView()).hasMatch()) return std::nullopt;
        qsizetype offset = 0;
        std::optional<TextPosition> begin;
        for (const auto& atom : parts) {
            if (offset == m.capturedStart()) begin = atom.begin;
            offset += atom.text.size();
            if (begin && offset == m.capturedEnd()) return TextRange{*begin, atom.end};
        }
        break;
    }
    return std::nullopt;
}
} // namespace termforge::qt
