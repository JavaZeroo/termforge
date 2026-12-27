// Original bounded selection state; no HWND, clipboard or mutable row handles.
#pragma once
#include "text_document.hpp"
#include <algorithm>

namespace termforge {
struct SelectionColumns { size_t begin = 0, end = 0; };
enum class SelectionCopyStatus { ok, empty, invalidated, limit_exceeded };
struct SelectionCopy {
    SelectionCopyStatus status = SelectionCopyStatus::empty;
    std::string text;
};
class TextSelection {
public:
    // A discard report identifies the failed check and any differing row projection.
    // The observer runs synchronously and must not reenter selection or the document.
    struct DiscardReport {
        const char* reason = "";
        size_t row = 0;
        size_t saved_bytes = 0, current_bytes = 0;
        size_t saved_columns = 0, current_columns = 0;
        // Differing bytes help distinguish a partial repaint from a content change.
        std::string saved_text, current_text;
    };
    using DiscardObserver = void (*)(const DiscardReport&);
    static void set_discard_observer(DiscardObserver observer) { discard_observer_ = observer; }
private:
    static inline DiscardObserver discard_observer_ = nullptr;
    std::optional<TextRange> range_;
    std::vector<DocumentLine> saved_;
    size_t leading_bytes_ = 0, trailing_bytes_ = 0;
    bool invalidated_ = false;
    static bool same_text(const DocumentLine& a, const DocumentLine& b, bool compare_boundary) {
        if (a.projection.text != b.projection.text || a.projection.spans.size() != b.projection.spans.size() ||
            (compare_boundary && (a.joins_next != b.joins_next || a.ending != b.ending))) return false;
        for (size_t i = 0; i < a.projection.spans.size(); ++i) {
            const auto x = a.projection.spans[i], y = b.projection.spans[i];
            if (x.byte_begin != y.byte_begin || x.byte_end != y.byte_end ||
                x.column_begin != y.column_begin || x.column_end != y.column_end) return false;
        }
        return true;
    }
    // TermForge's bounded first word policy, not an inferred Unicode word-break
    // standard: ASCII letters/digits/_/-, and non-ASCII bases form words;
    // spaces form a run, all other ASCII punctuation is a single glyph.
    static int word_class(const ProjectedLine& row, const TextSpan& span) {
        const auto c = static_cast<unsigned char>(row.text[span.byte_begin]);
        if (c == ' ') return 1;
        return c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_' || c == '-' ? 0 : 2;
    }
    bool invalidate(const DiscardReport& report) {
        if (discard_observer_) discard_observer_(report);
        clear(); invalidated_ = true; return false;
    }
    bool invalidate(const char* reason, size_t row = 0) {
        DiscardReport report; report.reason = reason; report.row = row; return invalidate(report);
    }
public:
    static constexpr size_t maximum_snapshot_bytes = 8 * 1024 * 1024;
    void clear() {
        range_.reset(); saved_.clear(); invalidated_ = false;
        leading_bytes_ = trailing_bytes_ = 0;
    }
    bool empty() const { return !range_; }
    const std::optional<TextRange>& range() const { return range_; }
    size_t leading_bytes() const { return leading_bytes_; }
    bool set(const TextDocument& document, TextRange range) {
        clear();
        const auto normalized = document.normalize(range);
        if (!normalized) return false;
        if (normalized->begin == normalized->end) return true;
        const auto begin = *document.index_of(normalized->begin.line_id);
        const auto end = *document.index_of(normalized->end.line_id);
        std::vector<DocumentLine> saved;
        saved.reserve(end - begin + 1);
        size_t bytes = saved.capacity() * sizeof(DocumentLine);
        if (bytes > maximum_snapshot_bytes) return false;
        for (size_t index = begin; index <= end; ++index) {
            auto line = document.line(index);
            const auto cost = line.projection.text.capacity() +
                              line.projection.spans.capacity() * sizeof(TextSpan);
            if (cost > maximum_snapshot_bytes - bytes) return false;
            bytes += cost; saved.push_back(std::move(line));
        }
        range_ = normalized; saved_ = std::move(saved); return true;
    }
    bool select_match(const TextDocument& document, const SearchMatch& hit) {
        if (!set(document, hit.range) || !range_) return false;
        if (!hit.leading_bytes && !hit.trailing_bytes) return true;
        // Validate against the saved source, never the query. Case folding
        // may have changed the query's spelling. A later reconcile requires
        // these exact bytes and spans before the offsets can be reused.
        const auto& first = saved_.front().projection;
        const auto& last = saved_.back().projection;
        const auto begin = std::find_if(first.spans.begin(), first.spans.end(),
            [&](const TextSpan& span) { return span.column_begin == hit.range.begin.column; });
        const auto end = std::find_if(last.spans.begin(), last.spans.end(),
            [&](const TextSpan& span) { return span.column_end == hit.range.end.column; });
        const auto boundary = [](const std::string& text, size_t index) {
            return (static_cast<unsigned char>(text[index]) & 0xc0) != 0x80;
        };
        if (range_->begin != hit.range.begin || range_->end != hit.range.end ||
            (hit.leading_bytes && (begin == first.spans.end() ||
                hit.leading_bytes >= begin->byte_end - begin->byte_begin ||
                !boundary(first.text, begin->byte_begin + hit.leading_bytes))) ||
            (hit.trailing_bytes && (end == last.spans.end() ||
                hit.trailing_bytes >= end->byte_end - end->byte_begin ||
                !boundary(last.text, end->byte_end - hit.trailing_bytes))) ||
            (saved_.size() == 1 && begin == end && begin != first.spans.end() &&
                begin->byte_begin + hit.leading_bytes >= begin->byte_end - hit.trailing_bytes)) {
            clear();
            return false;
        }
        leading_bytes_ = hit.leading_bytes;
        trailing_bytes_ = hit.trailing_bytes;
        return true;
    }
    // Resize can bump Screen's versions without changing any projected text.
    // Refresh only after exact owned-text/span/break comparison. Real writes,
    // cropping and history eviction invalidate the entire range atomically.
    // An excluded zero-column endpoint may replace its row identity only while
    // both the saved and live rows have no text or spans.
    bool reconcile(const TextDocument& document) {
        if (!range_) return !invalidated_;
        if (range_->begin.epoch != document.epoch() || range_->end.epoch != document.epoch())
            return invalidate("epoch-mismatch", 0);
        const auto begin = document.index_of(range_->begin.line_id);
        if (!begin || saved_.size() > document.size() - *begin) return invalidate("anchor-missing-or-shrunk", 0);
        for (size_t i = 0; i < saved_.size(); ++i) {
            const auto meta = document.meta(*begin + i);
            auto& saved = saved_[i];
            if (meta.id != saved.projection.id &&
                (i + 1 != saved_.size() || range_->end.column != 0 ||
                 !saved.projection.text.empty() || !saved.projection.spans.empty())) return invalidate("row-identity-replaced", i);
            if (meta.id != saved.projection.id || meta.version != saved.projection.version ||
                meta.joins_next != saved.joins_next) {
                auto current = document.line(*begin + i);
                // The last row at column zero is an excluded half-open
                // endpoint. Its own following break is outside the copy.
                const bool compare_boundary = i + 1 != saved_.size() || range_->end.column != 0;
                if (!same_text(saved, current, compare_boundary)) {
                    DiscardReport report; report.reason = "row-text-changed"; report.row = i;
                    report.saved_bytes = saved.projection.text.size(); report.current_bytes = current.projection.text.size();
        report.saved_text = saved.projection.text.substr(0, 48);
        report.current_text = current.projection.text.substr(0, 48);
                    report.saved_columns = saved.columns; report.current_columns = current.columns;
                    return invalidate(report);
                }
                saved = std::move(current);
            }
        }
        const auto first = document.position(*begin, range_->begin.column);
        const auto last = document.position(*begin + saved_.size() - 1, range_->end.column);
        if (!first || !last) return invalidate("endpoint-unavailable", 0);
        range_ = TextRange{*first, *last}; return true;
    }
    bool select_word(const TextDocument& document, size_t index, size_t column) {
        clear();
        if (index >= document.size()) return false;
        auto row = document.line(index);
        size_t glyph = 0;
        while (glyph < row.projection.spans.size() &&
               row.projection.spans[glyph].column_end <= column) ++glyph;
        if (glyph == row.projection.spans.size() || row.projection.spans[glyph].column_begin > column)
            return false;
        const auto kind = word_class(row.projection, row.projection.spans[glyph]);
        size_t first_row = index, last_row = index, first = glyph, last = glyph + 1;
        const auto original = row;
        if (kind != 2) {
            while (true) {
                while (first && word_class(row.projection, row.projection.spans[first - 1]) == kind) --first;
                if (first || !first_row) break;
                auto previous = document.line(first_row - 1);
                if (!previous.joins_next || previous.projection.spans.empty() ||
                    word_class(previous.projection, previous.projection.spans.back()) != kind) break;
                --first_row; row = std::move(previous); first = row.projection.spans.size();
            }
        }
        const auto begin = document.position(first_row, row.projection.spans[first].column_begin);
        row = original;
        if (kind != 2) {
            while (true) {
                while (last < row.projection.spans.size() &&
                       word_class(row.projection, row.projection.spans[last]) == kind) ++last;
                if (last < row.projection.spans.size() || !row.joins_next || last_row + 1 >= document.size()) break;
                auto next = document.line(last_row + 1);
                if (next.projection.spans.empty() ||
                    word_class(next.projection, next.projection.spans.front()) != kind) break;
                ++last_row; row = std::move(next); last = 0;
            }
        }
        const auto end = document.position(last_row, row.projection.spans[last - 1].column_end);
        return begin && end && set(document, {*begin, *end});
    }
    // Mouse triple-click selects one physical row without its line ending.
    bool select_line(const TextDocument& document, size_t index) {
        clear();
        if (index >= document.size()) return false;
        const auto row = document.line(index);
        const auto end = row.projection.spans.empty() ? 0 : row.projection.spans.back().column_end;
        return set(document, {*document.position(index, 0), *document.position(index, end)});
    }
    // Call reconcile once after a screen update, then query only visible rows.
    std::optional<SelectionColumns> columns(const TextDocument& document, size_t index) const {
        if (!range_ || index >= document.size() || !document.valid(range_->begin) ||
            !document.valid(range_->end)) return std::nullopt;
        const auto begin = *document.index_of(range_->begin.line_id);
        const auto end = *document.index_of(range_->end.line_id);
        if (index < begin || index > end) return std::nullopt;
        const auto first = index == begin ? range_->begin.column : 0;
        const auto last = index == end ? range_->end.column : document.meta(index).columns;
        if (first >= last) return std::nullopt;
        return SelectionColumns{first, last};
    }
    SelectionCopy copy(const TextDocument& document, size_t maximum_bytes) {
        if (!reconcile(document)) return {SelectionCopyStatus::invalidated, {}};
        if (!range_) return {};
        const auto first = *document.index_of(range_->begin.line_id);
        std::string text;
        const auto append = [&](const std::string& source, size_t begin, size_t count) {
            if (count > maximum_bytes - text.size()) return false;
            text.append(source, begin, count); return true;
        };
        for (size_t offset = 0; offset < saved_.size(); ++offset) {
            const auto& line = saved_[offset];
            const auto columns = this->columns(document, first + offset);
            if (columns) for (const auto span : line.projection.spans) {
                if (span.column_begin < columns->begin || span.column_end > columns->end) continue;
                const auto begin = span.byte_begin +
                    (offset == 0 && span.column_begin == range_->begin.column ? leading_bytes_ : 0);
                const auto end = span.byte_end -
                    (offset + 1 == saved_.size() && span.column_end == range_->end.column ? trailing_bytes_ : 0);
                if (!append(line.projection.text, begin, end - begin))
                    return {SelectionCopyStatus::limit_exceeded, {}};
            }
            if (offset + 1 < saved_.size() && !line.joins_next &&
                !append("\r\n", 0, 2)) return {SelectionCopyStatus::limit_exceeded, {}};
        }
        return {text.empty() ? SelectionCopyStatus::empty : SelectionCopyStatus::ok, std::move(text)};
    }
};
} // namespace termforge
