#pragma once
#include "selection_glyph_cursor.hpp"

namespace termforge::qt {
enum class WordGlyph { word, punctuation, space, han, symbol };
enum class WordRun { ordinary, separator, space, han, symbol };
struct WordGlyphClass { WordGlyph glyph; WordRun run; };

inline WordGlyphClass word_glyph_class(const QString& text) {
    if (text.isEmpty()) return {WordGlyph::symbol, WordRun::symbol};
    const char32_t cp = text.toUcs4().front();
    if (QChar::isSpace(cp)) return {WordGlyph::space, WordRun::space};
    if (QChar::script(cp) == QChar::Script_Han) return {WordGlyph::han, WordRun::han};
    if (QChar::category(cp) == QChar::Symbol_Other || cp == 0x200d || text.contains(QChar(0x20e3)))
        return {WordGlyph::symbol, WordRun::symbol};
    if (QChar::isLetterOrNumber(cp) || cp == '_') return {WordGlyph::word, WordRun::ordinary};
    static const QString separators = QStringLiteral("`!@#$^*()=[{]}|;:'\",<>?");
    return {WordGlyph::punctuation, cp < 128 && separators.contains(QChar(static_cast<char16_t>(cp)))
                                    ? WordRun::separator : WordRun::ordinary};
}

inline std::optional<TextRange> word_at_caret(const TextDocument& document, TextPosition position) {
    const auto boundary = glyph_cursor(document, position);
    if (!boundary) return std::nullopt;
    auto right = *boundary, left = *boundary;
    const bool has_left = left.step(document, false);
    const bool has_right = right.glyph < right.line.projection.spans.size() || right.step(document, true);
    if (!has_left && !has_right) return std::nullopt;

    const auto endpoint = [&](const SelectionGlyphCursor& cursor, bool end) {
        return *document.position(cursor.row, end ? cursor.span().column_end : cursor.span().column_begin);
    };
    // A run of configured separators includes the ordinary text on its far
    // side. A separator encountered from within ordinary text ends that run.
    const auto extend = [&](SelectionGlyphCursor cursor, bool forward) {
        auto edge = endpoint(cursor, forward);
        auto run = word_glyph_class(cursor.text()).run;
        while (run != WordRun::symbol && cursor.step(document, forward)) {
            const auto next = word_glyph_class(cursor.text()).run;
            if (next != run && !(run == WordRun::separator && next == WordRun::ordinary)) break;
            run = next;
            edge = endpoint(cursor, forward);
        }
        return edge;
    };
    const auto left_kind = has_left ? word_glyph_class(left.text()).glyph : WordGlyph::symbol;
    const auto right_kind = has_right ? word_glyph_class(right.text()).glyph : WordGlyph::symbol;
    if (!has_right || right_kind == WordGlyph::symbol ||
        (has_left && left_kind != WordGlyph::space && right_kind == WordGlyph::space)) {
        if (!has_left || left_kind == WordGlyph::symbol) return std::nullopt;
        return TextRange{extend(left, false), endpoint(left, true)};
    }
    // The caret can land between a word and punctuation inside the same
    // configured run ("abc-def"). Preserve which side the click addressed.
    const auto begin = has_left && left_kind == right_kind ? extend(left, false) : endpoint(right, false);
    return TextRange{begin, extend(right, true)};
}
} // namespace termforge::qt
