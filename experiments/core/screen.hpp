#pragma once
#include "grapheme_capacity.hpp"
#include "unicode_width.hpp"
#include <algorithm>
#include <deque>
#include <cstdint>
#include <limits>
#include <ostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace termforge {
// An ESC retained as part of a literal device-attribute request occupies
// one text cell. The general width table still rejects C0 controls.
inline int stored_scalar_width(uint32_t scalar) {
    return scalar == 27 ? 1 : scalar_width(scalar);
}

// Only malformed or unsupported terminal input uses this exception. Allocation
// failures and programming errors must propagate, including in recovery mode.
class InputError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
struct Style {
    int fg = -1, bg = -1; // -1 default, 0..15 palette index
    bool bold = false;
    bool dim = false; // SGR 2 faint; SGR 22 clears bold and faint together.
    bool underline = false;
    bool reverse = false;
    bool strikethrough = false;
    bool hidden = false; // SGR 8/28: the cell keeps its background only.
    bool overline = false; // SGR 53/55: a line above the cell.
    // DECSCA follows the pen and the cells it writes. It is independent
    // of SGR and is never inherited by an erased cell.
    bool protected_text = false;
    bool plain() const {
        return fg == -1 && bg == -1 && !bold && !dim && !underline && !reverse && !strikethrough && !hidden &&
               !overline && !protected_text;
    }
    void json(std::ostream& out) const {
        out << "{\"fg\":" << fg << ",\"bg\":" << bg << ",\"bold\":" << (bold ? "true" : "false");
        // New attributes appear only when set, so existing records keep their
        // shape while the added ones stay observable.
        if (dim) out << ",\"dim\":true";
        if (underline) out << ",\"underline\":true";
        if (reverse) out << ",\"reverse\":true";
        if (strikethrough) out << ",\"strikethrough\":true";
        if (hidden) out << ",\"hidden\":true";
        if (overline) out << ",\"overline\":true";
        if (protected_text) out << ",\"protected\":true";
        out << '}';
    }
};
struct Cell {
    std::string text = " ";
    int width = 1; // 0 is the trailing cell of a width-2 scalar
    Style style;
    size_t marks = 0;
    bool written = false; // Distinguish explicit spaces from unused terminal padding.
    bool clipped = false; // Candidate retains full text in a constrained footprint.
    bool grapheme_fragment = false; // One-column cell whose source starts with a zero-width mark.
    bool leading_spacer = false; // Autowrap padding; paint it but never copy it as text.
};
enum class LineEnding { none, hard_break, soft_wrap };
enum class ScreenBuffer { primary, alternate };
enum class EraseHistory { leave_unchanged, archive_primary };
// A value container: moving/copying a row preserves its identity and metadata.
// Screen alone creates identities; callers must mutate through Screen.
struct Line : std::vector<Cell> {
    using std::vector<Cell>::vector;
    static constexpr size_t reserved_marks_per_cell = reserved_grapheme_marks;
    static constexpr size_t shared_mark_limit = shared_grapheme_marks;
private:
    friend class Screen;
    // A resize map may join cells from separate source rows. Preserve all
    // mapped bytes, but grant no more shared capacity once this row is full.
    // Saturating the cache also handles imported rows without summing unchecked
    // external counts. Bulk edits invalidate it once, never once per new mark.
    std::optional<size_t> used_shared_marks_ = 0;
    void invalidate_mark_usage() noexcept { used_shared_marks_.reset(); }
    bool has_mark_capacity(const Cell& cell) {
        if (cell.marks < reserved_marks_per_cell) return true;
        if (!used_shared_marks_) {
            size_t used = 0;
            for (const auto& part : *this) {
                if (part.marks > reserved_marks_per_cell)
                    used += (std::min)(part.marks - reserved_marks_per_cell, shared_mark_limit - used);
                if (used == shared_mark_limit) break;
            }
            used_shared_marks_ = used;
        }
        return *used_shared_marks_ < shared_mark_limit;
    }
    void append_mark(Cell& cell, const std::string& utf8) {
        // has_mark_capacity() initialized the cache if a shared slot is needed.
        cell.text += utf8;
        if (cell.marks++ >= reserved_marks_per_cell) ++*used_shared_marks_;
    }
public:
    uint64_t id = 0, version = 0;
    LineEnding ending = LineEnding::none;
    uint64_t next_id = 0; // Only an actual autowrap creates a continuation link.
    // Used columns at the recorded autowrap, not a cap on later visible text.
    // Cursor-addressed writes preserve this event and its successor; they may
    // fill the old wrap gap or columns added by a later physical resize.
    size_t wrap_columns = 0;
    bool logical_wrap_padding = false; // Geometry-only padding copied across a reported host wrap.
    // Minimum source extent, including retained editing blanks. This is not a
    // claim that those cells were explicitly printed, nor allocated padding.
    size_t content_columns = 0;
    bool cropped = false; // Physical resize discarded cells; never implies reflow.
};

class Screen {
    struct FrameState {
        int row = 0, column = 0;
        int last_row = -1, last_column = -1;
        bool wrap_pending = false;
        size_t discarded = 0;
        Style style;
        std::vector<Line> lines;
        std::deque<Line> history;
        // True only while the retained sequence is known to be ordered by id.
        // False is the safe fallback: lookups scan instead of bisecting.
        bool ordered_ = true;
        // Frame storage retains DECSTBM margins for buffer activation. The
        // terminal mode may reset a margin when it enters an alternate frame.
        int scroll_top = 0;
        int scroll_bottom = -1;
        bool origin_mode_ = false;
        template<class State> void swap(State& other) noexcept {
            std::swap(row, other.row); std::swap(column, other.column);
            std::swap(scroll_top, other.scroll_top); std::swap(scroll_bottom, other.scroll_bottom);
            std::swap(origin_mode_, other.origin_mode_);
            std::swap(last_row, other.last_row); std::swap(last_column, other.last_column);
            std::swap(wrap_pending, other.wrap_pending); std::swap(discarded, other.discarded);
            std::swap(style, other.style);
            std::swap(ordered_, other.ordered_);
            lines.swap(other.lines); history.swap(other.history);
        }
    };
    // Permission belongs to the terminal; each frame retains its own edge state.
    bool autowrap_enabled_ = true;
    // Each frame owns its DECOM origin alongside its scrolling margins. A new
    // alternate frame starts with origin off; switching back restores primary.
    bool origin_mode_ = false;
    // Retained storage. Only the owner changes its membership or order:
    // resize, newline, activate_buffer, publish() and restore_frame().
    std::vector<Line> lines;
    std::deque<Line> history;
    int columns_;
    uint64_t next_id_ = 1;
    // DECSTBM margins travel with the buffer through active_state_copy/swap.
    // Negative bottom means "the last row", which survives a height change.
    int scroll_top = 0;
    int scroll_bottom = -1;
    uint64_t buffer_epoch_ = 0;
    uint64_t order_revision_ = 0;
    uint64_t content_revision_ = 0;
    bool ordered_ = true;
    int last_row = -1, last_column = -1;
    ScreenBuffer active_buffer_ = ScreenBuffer::primary;
    std::optional<FrameState> inactive_;
    bool fit_primary_on_return_ = false;
    uint64_t grapheme_overflows_ = 0;
    std::optional<std::pair<int, int>> primary_cursor_after_alternate_reset_;
    void clamp_cursor_after_alternate_reset() noexcept {
        if (primary_cursor_after_alternate_reset_) {
            auto& [saved_row, saved_column] = *primary_cursor_after_alternate_reset_;
            saved_row = (std::min)(saved_row, height() - 1);
            saved_column = (std::min)(saved_column, width() - 1);
        }
    }
    FrameState active_state_copy() const {
        return {row, column, last_row, last_column, wrap_pending, discarded, style, lines, history, ordered_,
                scroll_top, scroll_bottom, origin_mode_};
    }
    void swap_active(FrameState& state) noexcept {
        state.swap(*this);
    }
    static void stamp_line(Line& line) {
        if (line.version == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("line version exhausted");
        ++line.version;
    }
    static void replace_cell(Cell& target, Cell value) {
        // Assigning a short string can keep the old heap allocation. Release
        // storage charged to the row's shared pool when its owning cell goes.
        if (target.marks > Line::reserved_marks_per_cell)
            std::string{}.swap(target.text);
        target = std::move(value);
    }
    void require_content_revision() const {
        if (content_revision_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen content revision exhausted");
    }
    void changed(Line& line) {
        require_content_revision();
        stamp_line(line);
        ++content_revision_;
    }
    // Internal structure mutations advance the document-order revision here.
    // Overflow is reported rather than wrapped; reaching it requires 2^64
    // structural changes in one session, so it is not a caller-visible path.
    void advance_order(bool ordered) {
        if (order_revision_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen order revision exhausted");
        ++order_revision_;
        ordered_ = ordered;
    }
    static Line make_line(int columns, const Cell& cell, uint64_t& identity) {
        if (identity == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("line identities exhausted");
        Line line(columns, cell); line.id = identity++; line.version = 1;
        return line;
    }
    static size_t used_rows(const std::vector<Line>& page) {
        for (size_t count = page.size(); count; --count) {
            const auto& line = page[count - 1];
            if (line.content_columns || line.ending == LineEnding::soft_wrap ||
                std::any_of(line.begin(), line.end(), [](const Cell& cell) { return cell.written; }))
                return count;
        }
        return 0;
    }
    // The local Shell's ED2 drops trailing space-only rows, including
    // painted spaces. A user's Clear Screen counts explicit spaces instead.
    static size_t text_rows(const std::vector<Line>& page) {
        for (size_t count = page.size(); count; --count) {
            const auto& line = page[count - 1];
            if (std::any_of(line.begin(), line.end(), [](const Cell& cell) {
                    return cell.width > 0 && cell.text != " ";
                })) return count;
        }
        return 0;
    }
    void replace_primary_page(size_t count, const Cell& fill) {
        const size_t keep = (std::min)(count, history_limit);
        const size_t excess = history.size() + keep > history_limit ? history.size() + keep - history_limit : 0;
        if (count - keep + excess > (std::numeric_limits<size_t>::max)() - discarded ||
            order_revision_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen clear revision exhausted");
        require_content_revision();
        auto identity = next_id_;
        std::vector<Line> blank;
        blank.reserve(lines.size());
        for (int r = 0; r < height(); ++r) blank.push_back(make_line(width(), fill, identity));
        // Reserve deque nodes before moving any live identity. All joins
        // inside the retained prefix survive. The new page starts a fresh row.
        const auto previous = history.size();
        try {
            for (size_t i = 0; i < keep; ++i) history.emplace_back();
        } catch (...) {
            while (history.size() > previous) history.pop_back();
            throw;
        }
        for (size_t i = 0; i < keep; ++i)
            std::swap(history[previous + i], lines[count - keep + i]);
        for (size_t i = 0; i < excess; ++i) history.pop_front();
        discarded += count - keep + excess;
        lines.swap(blank);
        next_id_ = identity;
        wrap_pending = false;
        invalidate_attachment();
        advance_order(ordered_);
        ++content_revision_;
    }
    void retain_alternate_reset_rows() {
        // The primary document's used height bounds the alternate prefix
        // retained above it on RIS. Untouched screen padding is not a page.
        if (!used_rows(lines)) return;
        auto& primary = *inactive_;
        const auto count = used_rows(primary.lines);
        if (!count) return;
        auto& saved = primary.history;
        const auto keep = (std::min)(count, history_limit);
        auto identity = next_id_;
        const auto previous_size = saved.size();
        try {
            for (size_t i = 0; i < keep; ++i)
                saved.push_back(make_line(width(), Cell{}, identity));
        } catch (...) {
            while (saved.size() > previous_size) saved.pop_back();
            throw;
        }
        // Move complete rows, including styles and wrap identities. Every
        // transferred row gets fresh empty storage in the alternate frame.
        for (size_t i = 0; i < keep; ++i)
            std::swap(saved[previous_size + i], lines[count - keep + i]);
        if (keep && saved.back().ending == LineEnding::soft_wrap) {
            saved.back().ending = LineEnding::none;
            saved.back().next_id = 0;
            saved.back().wrap_columns = 0;
            saved.back().logical_wrap_padding = false;
        }
        primary.discarded += count - keep;
        while (saved.size() > history_limit) { saved.pop_front(); ++primary.discarded; }
        next_id_ = identity;
        primary.ordered_ = false;
        ordered_ = false;
    }
    static void resize_frame(FrameState& state, int rows, int columns, size_t limit, uint64_t& identity) {
        const int shift = (std::max)(0, state.row - rows + 1);
        for (int index = 0; index < shift; ++index) {
            if (limit) {
                state.history.push_back(std::move(state.lines[index]));
                if (state.history.size() > limit) { state.history.pop_front(); ++state.discarded; }
            } else ++state.discarded;
        }
        state.lines.erase(state.lines.begin(), state.lines.begin() + shift);
        // Bottom rows outside the new viewport are dropped; their ids stay spent.
        if (state.lines.size() > static_cast<size_t>(rows)) state.lines.resize(rows);
        while (state.lines.size() < static_cast<size_t>(rows))
            state.lines.push_back(make_line(columns, Cell{}, identity));
        const auto fit = [columns](Line& line) {
            if (line.size() == static_cast<size_t>(columns)) return;
            stamp_line(line);
            if (line.size() > static_cast<size_t>(columns)) line.cropped = true;
            line.invalidate_mark_usage();
            line.resize(columns);
            line.content_columns = (std::min)(line.content_columns, static_cast<size_t>(columns));
            if (line.back().width == 2) replace_cell(line.back(), Cell{});
        };
        for (auto& line : state.lines) fit(line);
        for (auto& line : state.history) fit(line);
        state.row -= shift; state.column = (std::min)(state.column, columns - 1);
        state.wrap_pending = false;
        state.last_row = state.last_column = -1;
    }
    Cell blank() const {
        Cell empty{" ", 1, style, 0};
        empty.style.protected_text = false;
        return empty;
    }
    static int glyph_start(const Line& line, int at) {
        return at > 0 && line[at].width == 0 && line[at - 1].width == 2 ? at - 1 : at;
    }
    // After explicit positioning, a zero-width input belongs to the complete
    // cell immediately before the protocol cursor, including an existing blank.
    // A wide continuation resolves to its lead; column zero has no such base.
    void attach_before_cursor() {
        last_row = last_column = -1;
        if (column == 0) return;
        const auto& line = lines[row];
        const int base = glyph_start(line, column - 1);
        if (line[base].width < 1) return;
        last_row = row; last_column = base;
    }
    // Resolve the predecessor on the edited row. Splitting a wide cell can
    // leave a blank at its former lead, which can itself receive a mark.
    void finish_cell_edit() {
        wrap_pending = false;
        attach_before_cursor();
    }
    // Editing a retained row uses the current protocol footprint. Preserve the
    // surviving document extent separately from Cell::written so erased blanks
    // are not mistaken for untouched allocation padding.
    static void materialize_columns(Line& line, int columns, const Cell& empty) {
        if (line.size() <= static_cast<size_t>(columns)) return;
        line.invalidate_mark_usage();
        size_t extent = line.content_columns;
        for (size_t index = 0; index < line.size(); ++index)
            if (line[index].written || !line[index].style.plain() || line[index].text != " ")
                extent = (std::max)(extent, index + 1);
        line.resize(columns);
        line.content_columns = (std::min)(extent, line.size());
        if (line.back().width == 2) replace_cell(line.back(), empty);
    }
    void materialize_columns(Line& line) { materialize_columns(line, width(), blank()); }
    static void crop_retained_line(Line& line, int columns) {
        if (line.size() <= static_cast<size_t>(columns)) return;
        stamp_line(line);
        materialize_columns(line, columns, Cell{});
        line.wrap_columns = (std::min)(line.wrap_columns, static_cast<size_t>(columns));
    }
    void break_glyph(Line& line, int col) {
        if (line[col].marks > Line::reserved_marks_per_cell) line.invalidate_mark_usage();
        if (line[col].width == 0 && col > 0) {
            if (line[col - 1].marks > Line::reserved_marks_per_cell) line.invalidate_mark_usage();
            replace_cell(line[col - 1], blank());
        }
        else if (line[col].width == 2 && col + 1 < width()) replace_cell(line[col + 1], blank());
        replace_cell(line[col], blank());
    }
    void finish_erasure(Line& line, int first, int last) {
        // Erasing the end destroys a recorded continuation, even if the row
        // happens to remain full of visible characters after later edits.
        if (last == width()) {
            line.ending = LineEnding::none; line.next_id = 0; line.wrap_columns = 0;
            line.logical_wrap_padding = false;
        }
        // A complete erasure replaces every remnant of the clipped row.
        // Later real wraps describe new content at the current width.
        if (first == 0 && last == width()) line.cropped = false;
    }
    void clear_range(Line& line, int first, int last) {
        for (int c = first; c < last; ++c) break_glyph(line, c);
        finish_erasure(line, first, last);
    }
    // DECSEL/DECSED replace unprotected glyphs with blanks but keep their
    // own rendition. Either half of a wide glyph names the entire glyph.
    void selective_range(Line& line, int first, int last) {
        bool edited = false;
        int c = glyph_start(line, first);
        int erased_from = c;
        while (c < last) {
            const int end = (std::min)(width(), c + (line[c].width == 2 ? 2 : 1));
            if (line[c].style.protected_text) {
                erased_from = end;
            } else {
                // A protected-only range leaves the retained row and its
                // version intact, including any content beyond the viewport.
                if (!edited) {
                    changed(line);
                    materialize_columns(line);
                    edited = true;
                }
                for (int i = c; i < end; ++i) {
                    if (line[i].marks > Line::reserved_marks_per_cell) line.invalidate_mark_usage();
                    replace_cell(line[i], Cell{" ", 1, line[i].style});
                }
            }
            c = end;
        }
        // The physical span may extend past either requested half of a
        // wide glyph. Trim the same span from selection and Find text.
        if (c == width() && erased_from < c) {
            line.content_columns = (std::min)(line.content_columns, static_cast<size_t>(erased_from));
            finish_erasure(line, erased_from, c);
        }
    }
    void clear_shift_gap(Line& line, int first, int last) {
        // The vacated cells can still contain the width of their old glyph.
        // Its live lead and trail are already at their destination. Discard
        // each old value, including any remaining text allocation.
        for (int c = first; c < last; ++c) replace_cell(line[c], blank());
        finish_erasure(line, first, last);
    }
    void erase_range(Line& line, int first, int last) {
        changed(line);
        clear_range(line, first, last);
    }
    static std::string text(const Line& line) {
        std::string value;
        for (const auto& cell : line) value += cell.text;
        return value;
    }
    template<class Rows> static void details(std::ostream& out, const char* key, const Rows& rows) {
        bool first = true;
        for (size_t r = 0; r < rows.size(); ++r) for (size_t c = 0; c < rows[r].size(); ++c) {
            const auto& cell = rows[r][c];
            if (cell.width == 1 && cell.style.plain() && cell.text.size() == 1) continue;
            if (first) { out << ",\"" << key << "\":["; first = false; } else out << ',';
            out << "{\"row\":" << r << ",\"column\":" << c << ",\"text\":";
            quoted(out, cell.text); out << ",\"width\":" << cell.width << ",\"style\":";
            cell.style.json(out);
            if (cell.grapheme_fragment) out << ",\"grapheme_fragment\":true";
            out << '}';
        }
        if (!first) out << ']';
    }
    struct PreparedResize {
        std::vector<Line> live, outgoing;
        size_t trim = 0, discarded = 0;
        int row = 0, column = 0;
    };
    static void prepare_outgoing(PreparedResize& next, size_t history_size, size_t limit, size_t count) {
        const size_t retain = limit ? (std::min)(count, limit - history_size) : 0;
        const size_t evicted = count - retain;
        if (evicted > (std::numeric_limits<size_t>::max)() - next.discarded)
            throw std::overflow_error("screen discarded count exhausted");
        next.discarded += evicted;
        next.trim = limit ? evicted : 0;
    }
    template<class State>
    PreparedResize prepare_retained_resize(const State& state, int rows, int columns,
                                          size_t limit, bool fit_hidden_width, uint64_t& identity) const {
        PreparedResize next;
        const auto shift = static_cast<size_t>((std::max)(0, state.row - rows + 1));
        next.discarded = state.discarded;
        prepare_outgoing(next, state.history.size(), limit, shift);
        next.row = state.row - static_cast<int>(shift);
        next.column = (std::min)(state.column, columns - 1);
        const auto fit = [&](Line& line, bool live) {
            // Outgoing rows leave the frame now. Live hidden primary rows use
            // the return width, even when their saved cursor has already clamped.
            if (fit_hidden_width && (!live || active_buffer_ == ScreenBuffer::primary))
                crop_retained_line(line, columns);
            if (live && line.size() < static_cast<size_t>(columns)) line.resize(columns);
        };
        if (limit) {
            next.outgoing.reserve(shift);
            for (size_t index = 0; index < shift; ++index) {
                next.outgoing.push_back(state.lines[index]);
                fit(next.outgoing.back(), false);
            }
        }
        next.live.reserve(rows);
        const auto end = (std::min)(state.lines.size(), shift + static_cast<size_t>(rows));
        for (size_t index = shift; index < end; ++index) {
            next.live.push_back(state.lines[index]);
            fit(next.live.back(), true);
        }
        while (next.live.size() < static_cast<size_t>(rows))
            next.live.push_back(make_line(columns, Cell{}, identity));
        return next;
    }
    void publish_resize(PreparedResize& next, std::optional<PreparedResize>& hidden, int columns,
                        uint64_t identity) {
        // Only primary owns history. Deque growth can allocate blocks or its
        // pointer map. Append before publishing, and undo every appended row on
        // failure; existing history nodes and all live state remain untouched.
        // This bounds copied bodies, not deque map work or elapsed time.
        static_assert(std::is_nothrow_move_constructible_v<Line>);
        auto& primary_history = active_buffer_ == ScreenBuffer::primary ? history : inactive_->history;
        auto& primary_next = active_buffer_ == ScreenBuffer::primary ? next : *hidden;
        size_t appended = 0;
        try {
            for (auto& line : primary_next.outgoing) {
                primary_history.push_back(std::move(line));
                ++appended;
            }
        } catch (...) {
            while (appended) { primary_history.pop_back(); --appended; }
            throw;
        }
        // Every operation from here is nonthrowing. Trimming cannot invalidate
        // the source of a later allocation, and both frames publish together.
        const auto commit = [](auto& state, PreparedResize& prepared) noexcept {
            for (size_t index = 0; index < prepared.trim; ++index) state.history.pop_front();
            state.lines.swap(prepared.live);
            state.row = prepared.row; state.column = prepared.column;
            state.discarded = prepared.discarded;
            state.wrap_pending = false;
            state.last_row = state.last_column = -1;
            state.scroll_top = 0; state.scroll_bottom = -1;
        };
        commit(*this, next);
        if (hidden) commit(*inactive_, *hidden);
        if (active_buffer_ == ScreenBuffer::alternate && columns != width()) fit_primary_on_return_ = true;
        columns_ = columns; next_id_ = identity;
        clamp_cursor_after_alternate_reset();
        ++content_revision_; ++order_revision_;
    }
public:
    int row = 0, column = 0;
    bool wrap_pending = false;
    size_t discarded = 0;
    Style style;
    const size_t history_limit;
    Screen(int rows, int columns, size_t limit) : columns_(columns), history_limit(limit) {
        if (rows < 1 || rows > 200 || columns < 1 || columns > 500 || limit > 10000)
            throw std::invalid_argument("invalid screen dimensions or history limit");
        lines.reserve(rows);
        for (int i = 0; i < rows; ++i) lines.push_back(make_line(columns, Cell{}, next_id_));
    }
    int height() const { return static_cast<int>(lines.size()); }
    int width() const { return columns_; }
    uint64_t grapheme_overflows() const noexcept { return grapheme_overflows_; }
    ScreenBuffer active_buffer() const { return active_buffer_; }
    uint64_t buffer_epoch() const { return buffer_epoch_; }
    // Keep the edge state: enabling after a disabled last-column write must
    // still let the next printable character start the continuation.
    void set_autowrap(bool enabled) { autowrap_enabled_ = enabled; }
    // DECOM (?6): enabling homes the cursor to the region top-left, disabling to
    // the screen origin, matching the observed replies for the fixed margin sample.
    bool origin_mode() const { return origin_mode_; }
    void set_origin_mode(bool enabled) {
        origin_mode_ = enabled;
        move(enabled ? region_top() : 0, 0);
    }
    // An in-place logical reset must invalidate old readers even if the next
    // writes reproduce identical text using the same physical row storage.
    void invalidate_buffer_readers() {
        if (buffer_epoch_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("buffer epoch exhausted");
        ++buffer_epoch_;
    }
    // The configured limit belongs to primary history; the independent
    // alternate storage budget is zero. This does not define a document view.
    size_t active_history_limit() const { return active_buffer_ == ScreenBuffer::primary ? history_limit : 0; }
    // Activation exchanges owned state without applying a terminal mode's
    // clearing, inheritance or cursor-reset policy.
    void activate_buffer(ScreenBuffer buffer) {
        if (buffer == active_buffer_) return;
        if (buffer_epoch_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("buffer epoch exhausted");
        if (order_revision_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen order revision exhausted");
        auto identity = next_id_;
        if (!inactive_) {
            FrameState target;
            target.lines.reserve(lines.size());
            for (int index = 0; index < height(); ++index)
                target.lines.push_back(make_line(width(), Cell{}, identity));
            inactive_.emplace(std::move(target));
        }
        if (buffer == ScreenBuffer::primary && fit_primary_on_return_) {
            auto& live = inactive_->lines;
            if (std::any_of(live.begin(), live.end(), [this](const Line& line) {
                    return line.size() > static_cast<size_t>(width());
                })) {
                auto fitted = live;
                for (auto& line : fitted) crop_retained_line(line, width());
                live.swap(fitted);
            }
            fit_primary_on_return_ = false;
        }
        swap_active(*inactive_);
        active_buffer_ = buffer;
        next_id_ = identity;
        ++buffer_epoch_;
        advance_order(ordered_);
    }
    void enter_alternate_mode() {
        if (active_buffer_ == ScreenBuffer::alternate) {
            invalidate_buffer_readers();
        } else {
            activate_buffer(ScreenBuffer::alternate);
            primary_cursor_after_alternate_reset_.reset();
        }
        // Each 1049 entry restores full-height margins on the active alternate frame.
        scroll_top = 0;
        scroll_bottom = -1;
    }
    void leave_alternate_mode() {
        if (active_buffer_ == ScreenBuffer::alternate) {
            activate_buffer(ScreenBuffer::primary);
        } else if (primary_cursor_after_alternate_reset_) {
            // Alternate RIS returns to primary and homes it. An explicit
            // 1049 exit can still restore the original cursor once.
            const auto [saved_row, saved_column] = *primary_cursor_after_alternate_reset_;
            primary_cursor_after_alternate_reset_.reset();
            move(saved_row, saved_column);
        }
    }
    // Short-lived, read-only views. Callers must not retain them across a
    // structure change; copy rows they need as values.
    const std::vector<Line>& visible_lines() const { return lines; }
    const std::deque<Line>& history_lines() const { return history; }
    size_t history_size() const { return history.size(); }
    size_t retained_size() const { return history.size() + lines.size(); }
    const Line& retained_line(size_t index) const {
        if (index >= retained_size()) throw std::out_of_range("retained line index");
        return index < history.size() ? history[index] : lines[index - history.size()];
    }
    // Rows remain ordered by their monotonically allocated id, including gaps
    // after bottom-row clipping. Lower bound also resolves an evicted anchor.
    size_t lower_bound_line(uint64_t identity) const {
        size_t first = 0, last = retained_size();
        while (first < last) {
            const size_t middle = first + (last - first) / 2;
            if (retained_line(middle).id < identity) first = middle + 1;
            else last = middle;
        }
        return first;
    }
    const Line* find_line(uint64_t identity) const {
        const auto index = locate(identity);
        return index ? &retained_line(*index) : nullptr;
    }
    // Owner-published structure revision: advances whenever retained membership,
    // document order or the history/live split changes. It never stands in for a
    // row content version or for the buffer epoch.
    uint64_t order_revision() const { return order_revision_; }
    // Conservative guard for work spanning several reads. In-place edits,
    // imports and geometry transactions invalidate previously consumed content,
    // even when retained identities and structural order remain unchanged.
    // Readers also bind the owner, buffer epoch and order revision.
    uint64_t content_revision() const { return content_revision_; }
    // Exact retained rank for a live identity. A missing id is never replaced by
    // a neighbour: callers that need the old evicted-anchor fallback must ask for
    // it explicitly (lower_bound_line).
    std::optional<size_t> locate(uint64_t identity) const {
        if (!identity) return std::nullopt;
        if (ordered_) {
            const auto index = lower_bound_line(identity);
            if (index < retained_size() && retained_line(index).id == identity) return index;
            return std::nullopt;
        }
        for (size_t index = 0; index < retained_size(); ++index)
            if (retained_line(index).id == identity) return index;
        return std::nullopt;
    }
    // Restore a complete frame image captured from this same screen family
    // (replay). The restored order is not provably the active sequence any more,
    // so lookups fall back to scanning and readers lose their rank-derived state.
    // Columns and the identity allocator stay with this screen.
    void restore_frame(const Screen& origin) {
        if (order_revision_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen order revision exhausted");
        require_content_revision();
        std::vector<Line> next_lines = origin.lines;
        std::deque<Line> next_history = origin.history;
        row = origin.row; column = origin.column;
        wrap_pending = origin.wrap_pending; discarded = origin.discarded; style = origin.style;
        lines.swap(next_lines); history.swap(next_history);
        ordered_ = origin.ordered_;
        ++order_revision_;
        ++content_revision_;
        invalidate_attachment();
    }
    bool order_known() const { return ordered_; }
    // Explicit publication of an owned row image (import/replay). Identities are
    // validated, never renumbered: a duplicate or zero identity is rejected
    // before anything is committed. Order is recorded so lookups stay exact.
    // Cursor, style, discarded counters and the inactive frame are untouched.
    void publish(std::vector<Line> history_rows, std::vector<Line> live_rows) {
        const auto row_width = static_cast<size_t>(columns_);
        const auto validate = [row_width](std::vector<Line>& rows, const char* what) {
            for (auto& line : rows) {
                if (line.size() != row_width) throw std::invalid_argument(what);
                if (line.content_columns > line.size()) throw std::invalid_argument("published content extent exceeds row");
                if (!line.id) throw std::invalid_argument("published row identity is zero");
                line.invalidate_mark_usage();
            }
        };
        validate(history_rows, "published row width differs from the screen");
        validate(live_rows, "published row width differs from the screen");
        if (live_rows.empty() || live_rows.size() > 200)
            throw std::invalid_argument("published live rows must be between 1 and 200");
        if (history_rows.size() > active_history_limit())
            throw std::invalid_argument("published history exceeds the active retained limit");
        std::vector<uint64_t> identities;
        identities.reserve(history_rows.size() + live_rows.size());
        for (const auto& line : history_rows) identities.push_back(line.id);
        for (const auto& line : live_rows) identities.push_back(line.id);
        std::sort(identities.begin(), identities.end());
        if (std::adjacent_find(identities.begin(), identities.end()) != identities.end())
            throw std::invalid_argument("published row identity is duplicated");
        bool ordered = true;
        uint64_t maximum = next_id_ ? next_id_ - 1 : 0, previous = 0;
        bool first = true;
        const auto track = [&](const std::vector<Line>& rows) {
            for (const auto& line : rows) {
                if (!first && line.id < previous) ordered = false;
                if (line.id > maximum) maximum = line.id;
                previous = line.id; first = false;
            }
        };
        track(history_rows); track(live_rows);
        if (maximum == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen line identities exhausted");
        const auto differs = [](const auto& current, const std::vector<Line>& next) {
            if (current.size() != next.size()) return true;
            for (size_t index = 0; index < next.size(); ++index)
                if (current[index].id != next[index].id) return true;
            return false;
        };
        const bool changed = differs(history, history_rows) || differs(lines, live_rows);
        if (changed && order_revision_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen order revision exhausted");
        require_content_revision();
        // Prepare the replacement storage before touching the published frame so
        // an allocation failure cannot leave history and live rows disagreeing.
        std::deque<Line> next_history(std::make_move_iterator(history_rows.begin()),
                                      std::make_move_iterator(history_rows.end()));
        std::vector<Line> next_live(std::make_move_iterator(live_rows.begin()),
                                    std::make_move_iterator(live_rows.end()));
        history.swap(next_history);
        lines.swap(next_live);
        if (changed) ++order_revision_;
        ++content_revision_;
        ordered_ = ordered;
        next_id_ = maximum + 1;
        // The replaced frame may be shorter or narrower, and the old attachment
        // points at a row that no longer exists.
        row = std::clamp(row, 0, height() - 1);
        column = std::clamp(column, 0, width() - 1);
        invalidate_attachment();
    }
    // Imported rows retain ordered unique identities; conflicts get a fresh identity and version.
    void normalize_identities(std::vector<Line>& retained) {
        uint64_t maximum = next_id_ - 1;
        for (const auto& line : retained) maximum = (std::max)(maximum, line.id);
        uint64_t previous = 0;
        for (auto& line : retained) {
            if (!line.id || line.id <= previous) {
                if (maximum == (std::numeric_limits<uint64_t>::max)())
                    throw std::overflow_error("screen line identities exhausted");
                line.id = ++maximum;
                line.version = 1;
            }
            previous = line.id;
        }
        next_id_ = maximum == (std::numeric_limits<uint64_t>::max)() ? maximum : maximum + 1;
    }
    // Width-only content transaction within this owner.
    // Active source fragments keep their cells, identities and soft links.
    // Hidden primary rows fit the protocol footprint when they return.
    // Discarded cells change their source versions. History is not rewritten.
    // A real width change clamps the active protocol column and cancels the
    // deferred edge write. It does not advance to the next cell when growing.
    // Both scrolling regions reset to the full frame; the origin setting stays
    // frame-local. Subsequent marks use the surviving cell before the cursor.
    void resize_columns_preserving(int columns) {
        if (columns < 1 || columns > 500)
            throw std::invalid_argument("invalid screen width");
        if (columns == width()) return;
        require_content_revision();
        const auto needs_padding = [columns](const auto& rows) {
            return std::any_of(rows.begin(), rows.end(), [columns](const Line& line) {
                return line.size() < static_cast<size_t>(columns);
            });
        };
        const auto prepare = [columns](const std::vector<Line>& rows) {
            auto next = rows;
            for (auto& line : next)
                if (line.size() < static_cast<size_t>(columns)) line.resize(columns);
            return next;
        };
        // No history scan/copy. Prepare every live replacement before publishing
        // either frame; a failed allocation cannot expose a partial transaction.
        std::optional<std::vector<Line>> next, hidden;
        if (needs_padding(lines)) next = prepare(lines);
        if (inactive_ && (active_buffer_ == ScreenBuffer::primary || needs_padding(inactive_->lines))) {
            hidden = prepare(inactive_->lines);
            if (active_buffer_ == ScreenBuffer::primary)
                for (auto& line : *hidden) crop_retained_line(line, columns);
        }
        if (next) lines.swap(*next);
        if (hidden) inactive_->lines.swap(*hidden);
        if (active_buffer_ == ScreenBuffer::alternate) fit_primary_on_return_ = true;
        columns_ = columns;
        clamp_cursor_after_alternate_reset();
        ++content_revision_;
        column = (std::min)(column, columns - 1);
        wrap_pending = false;
        attach_before_cursor();
        scroll_top = 0; scroll_bottom = -1;
        if (inactive_) {
            inactive_->column = (std::min)(inactive_->column, columns - 1);
            inactive_->wrap_pending = false;
            inactive_->scroll_top = 0; inactive_->scroll_bottom = -1;
            inactive_->last_row = inactive_->last_column = -1;
        }
    }
    // Resize retained source within the existing owner. A height transaction
    // prepares only live rows and their outgoing prefix; old history bodies are
    // never traversed or copied. Neither frame pulls old history back into
    // newly added bottom rows. On width changes the hidden alternate is fitted
    // immediately; surviving hidden primary rows are fitted on return. A
    // height-only change preserves hidden source cells.
    void resize_preserving(int rows, int columns) {
        if (rows < 1 || rows > 200 || columns < 1 || columns > 500)
            throw std::invalid_argument("invalid screen dimensions");
        if (rows == height()) { resize_columns_preserving(columns); return; }
        require_content_revision();
        if (order_revision_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen order revision exhausted");
        auto identity = next_id_;
        auto next = prepare_retained_resize(*this, rows, columns, active_history_limit(), false, identity);
        std::optional<PreparedResize> hidden;
        if (inactive_)
            hidden = prepare_retained_resize(*inactive_, rows, columns,
                active_buffer_ == ScreenBuffer::primary ? 0 : history_limit, columns != width(), identity);
        publish_resize(next, hidden, columns, identity);
    }
    // Publish an active viewport using the host's actual resize copy map.
    // The copy indices refer to the old active frame in row-major order.
    // History and hidden frame publication share the retained transaction.
    void resize_from_host(int rows, int columns, int cursor_row, int cursor_column,
                          const std::vector<int>& origins, std::string_view wraps) {
        if (rows < 1 || rows > 200 || columns < 1 || columns > 500 ||
            cursor_row < 0 || cursor_row >= rows || cursor_column < 0 || cursor_column >= columns ||
            origins.size() != static_cast<size_t>(rows) * columns || wraps.size() != static_cast<size_t>(rows))
            throw std::invalid_argument("invalid host viewport transaction");
        require_content_revision();
        if (order_revision_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen order revision exhausted");
        auto identity = next_id_;
        const int old_width = width();
        const auto has_text = [](const Cell& cell) { return cell.width > 0 && (cell.written || cell.text != " "); };
        // A height-only upward translation moves complete physical rows into
        // history, including empty rows that contribute a document separator.
        // Require the cursor and every reported cell to agree on that shift.
        // Width changes, permutations and maps with no evidence use the
        // ordinary per-cell retention policy below.
        const int shift = row - cursor_row;
        bool translated = active_buffer_ == ScreenBuffer::primary && columns == old_width &&
                          column == cursor_column && shift > 0 && shift <= height() - rows;
        bool has_source = false;
        std::vector<bool> copied(static_cast<size_t>(height()) * old_width);
        std::vector<bool> reused(lines.size());
        PreparedResize next;
        next.row = cursor_row;
        next.column = cursor_column;
        next.discarded = discarded;
        next.live.reserve(rows);
        for (int r = 0; r < rows; ++r) {
            auto target = make_line(columns, blank(), identity);
            target.invalidate_mark_usage();
            int anchor = -1;
            int first = -1;
            for (int c = 0; c < columns; ++c) {
                const auto index = origins[r * columns + c];
                if (index == -1) continue;
                if (index < 0 || static_cast<size_t>(index) >= copied.size() || copied[index])
                    throw std::invalid_argument("host viewport has an invalid or duplicate source cell");
                has_source = true;
                if (index != (r + shift) * old_width + c) translated = false;
                copied[index] = true;
                const int source_row = index / old_width, source_column = index % old_width;
                const auto& source = lines[source_row];
                target[c] = source[source_column];
                if (!reused[source_row] && first < 0) first = source_row;
                if (has_text(target[c]) && !reused[source_row] && anchor < 0) anchor = source_row;
                if (has_text(target[c]) || static_cast<size_t>(source_column) < source.content_columns)
                    target.content_columns = static_cast<size_t>(c) + 1;
            }
            if (anchor < 0 || (first >= 0 && lines[first].logical_wrap_padding)) anchor = first;
            if (anchor >= 0) {
                reused[anchor] = true;
                target.id = lines[anchor].id;
                target.version = lines[anchor].version;
                // The host map reports soft wraps only. A whole LF-terminated
                // row copied in place still has its original hard boundary,
                // even if the host omits all unwritten padding on the right.
                // Never infer this from the reused line id alone: a split or
                // a merge can reuse the same id with different contents.
                const auto& source = lines[anchor];
                if (source.ending == LineEnding::hard_break && wraps[r] == '0') {
                    size_t end = source.size();
                    while (end > source.content_columns && !source[end - 1].written &&
                           source[end - 1].width == 1 && source[end - 1].text == " ") --end;
                    bool whole = end <= static_cast<size_t>((std::min)(old_width, columns));
                    for (int c = 0; whole && c < columns; ++c) {
                        const int index = origins[r * columns + c];
                        if (index == -1 && static_cast<size_t>(c) >= end) continue;
                        whole = c < old_width && index == anchor * old_width + c;
                    }
                    if (whole) target.ending = LineEnding::hard_break;
                }
                stamp_line(target);
            }
            for (int c = 0; c < columns; ++c) {
                if (target[c].width == 0 && (c == 0 || target[c - 1].width != 2)) replace_cell(target[c], blank());
                if (target[c].width == 2 &&
                    (c + 1 == columns || target[c + 1].width != 0 ||
                     origins[r * columns + c + 1] != origins[r * columns + c] + 1)) {
                    target[c].width = 1;
                    target[c].clipped = true;
                }
            }
            next.live.push_back(std::move(target));
        }
        for (int r = 0; r + 1 < rows; ++r) {
            if (wraps[r] != '1') continue;
            next.live[r].ending = LineEnding::soft_wrap;
            next.live[r].next_id = next.live[r + 1].id;
            next.live[r].wrap_columns = static_cast<size_t>(columns);
            next.live[r].logical_wrap_padding = true;
        }
        size_t outgoing = 0;
        for (int r = 0; r < height(); ++r) {
            if (translated && has_source && r < shift) {
                ++outgoing;
                if (active_history_limit()) next.outgoing.push_back(lines[r]);
                continue;
            }
            const auto lost = [&](size_t c) {
                return c >= static_cast<size_t>(old_width) || !copied[r * old_width + c];
            };
            const auto& source = lines[r];
            size_t extent = 0;
            for (size_t c = 0; c < source.size(); ++c)
                if (lost(c) && has_text(source[c])) extent = c + 1;
            if (!extent) continue;
            ++outgoing;
            if (!active_history_limit()) continue;
            auto retained = source;
            retained.invalidate_mark_usage();
            retained.resize(extent);
            for (size_t c = 0; c < extent; ++c) if (!lost(c)) replace_cell(retained[c], Cell{});
            if (retained.back().width == 2) {
                retained.back().width = 1;
                retained.back().clipped = true;
            }
            retained.content_columns = extent;
            retained.ending = LineEnding::none;
            retained.next_id = 0;
            retained.wrap_columns = 0;
            retained.logical_wrap_padding = false;
            if (reused[r]) retained.id = make_line(1, Cell{}, identity).id;
            stamp_line(retained);
            next.outgoing.push_back(std::move(retained));
        }
        prepare_outgoing(next, history.size(), active_history_limit(), outgoing);
        std::optional<PreparedResize> hidden;
        if (inactive_)
            hidden = prepare_retained_resize(*inactive_, rows, columns,
                active_buffer_ == ScreenBuffer::primary ? 0 : history_limit, columns != width(), identity);
        publish_resize(next, hidden, columns, identity);
        ordered_ = false;
    }
    // Physical-row policy: no reflow, no pulling old history into the viewport.
    // Both frames share geometry. Prepare both before committing so invalid
    // dimensions or allocation failure cannot leave one frame half-resized.
    void resize(int rows, int columns) {
        if (rows < 1 || rows > 200 || columns < 1 || columns > 500)
            throw std::invalid_argument("invalid screen dimensions");
        if (rows == height() && columns == width()) return;
        require_content_revision();
        if (order_revision_ == (std::numeric_limits<uint64_t>::max)())
            throw std::overflow_error("screen order revision exhausted");
        auto next = active_state_copy();
        auto hidden = inactive_;
        auto identity = next_id_;
        resize_frame(next, rows, columns, active_history_limit(), identity);
        if (hidden)
            resize_frame(*hidden, rows, columns, active_buffer_ == ScreenBuffer::primary ? 0 : history_limit, identity);
        swap_active(next);
        if (hidden) inactive_->swap(*hidden);
        columns_ = columns; next_id_ = identity;
        clamp_cursor_after_alternate_reset();
        ++content_revision_;
        // Physical-row resize policy resets both frames' margins so a stale
        // bottom cannot point past the new height. This is not a WindTerm claim.
        scroll_top = 0; scroll_bottom = -1;
        if (inactive_) { inactive_->scroll_top = 0; inactive_->scroll_bottom = -1; }
        advance_order(ordered_);
    }
    void invalidate_attachment() { last_row = last_column = -1; }
    void move(int r, int c) {
        // Origin mode confines the row to the scroll region; without it the whole
        // viewport is addressable. Columns are never origin-relative.
        const int top = origin_mode_ ? region_top() : 0;
        const int bottom = origin_mode_ ? region_bottom() : height() - 1;
        row = std::clamp(r, top, bottom); column = std::clamp(c, 0, width() - 1);
        wrap_pending = false; attach_before_cursor();
    }
    int region_bottom() const { return scroll_bottom < 0 ? height() - 1 : scroll_bottom; }
    int region_top() const { return scroll_top; }
    // 1-based row argument of CUP/HVP/VPA. Origin mode makes it relative to the
    // scroll-region top; without it the row is absolute.
    int position_row(int one_based) const { return (origin_mode_ ? region_top() : 0) + one_based - 1; }
    // DECSTBM: rows inside [top, bottom] scroll together. The list itself keeps
    // whole rows only, so a partial region scroll shifts entries in place; rows
    // that leave a full-screen region still reach history.
    void set_scroll_region(int top, int bottom) {
        if (top < 0) top = 0;
        if (bottom < 0 || bottom >= height()) bottom = height() - 1;
        // An invalid region is ignored rather than rejected: the reference
        // terminal logs and returns, leaving the previous margins in place.
        if (bottom - top < 1) return;
        scroll_top = top; scroll_bottom = bottom;
        // DECSTBM homes the cursor to the screen origin, matching the reference
        // terminal (vendor/alacritty_terminal/src/term/mod.rs: goto(0, 0)).
        move(0, 0);
    }
    void newline(bool automatic = false, size_t used_columns = 0, bool continue_marks = false) {
        // Ordinary LF below the margins stops at the physical bottom. A mark
        // continuation needs a distinct source row there: scroll the complete
        // page once so the predecessor and successor remain in document order.
        const bool full_page = continue_marks && row == height() - 1 && row > region_bottom();
        const int top = full_page ? 0 : region_top();
        const int bottom = full_page ? height() - 1 : region_bottom();
        auto& previous = lines[row];
        changed(previous);
        previous.ending = automatic ? LineEnding::soft_wrap : LineEnding::hard_break;
        // A physical crop invalidates an older wrap link. A new mark spill
        // creates a fresh link after that row's current visible footprint.
        if (continue_marks) previous.cropped = false;
        previous.logical_wrap_padding = false;
        previous.wrap_columns = automatic ? used_columns : 0;
        // At the bottom margin, the successor is the row about to be allocated,
        // even when a physical row still exists below the scrolling region.
        previous.next_id = automatic ? (row == bottom || row + 1 == height() ? next_id_ : lines[row + 1].id) : 0;
        wrap_pending = false; invalidate_attachment();
        // Only the bottom margin scrolls; rows above it move down normally and
        // rows below it must not disturb the region at all.
        if (row != bottom) {
            if (row + 1 < height()) ++row;
        } else if (top > 0 || bottom < height() - 1) {
            // Scrolling inside the margins moves rows up and blanks the last one.
            for (int r = top; r < bottom; ++r) lines[r] = std::move(lines[r + 1]);
            lines[bottom] = make_line(width(), Cell{}, next_id_);
            row = bottom;
            // A fresh row before retained rows below the region breaks the
            // increasing-id shortcut. Exact lookup must then use document order.
            advance_order(ordered_ && bottom == height() - 1);
        } else {
            const auto limit = active_history_limit();
            if (limit) {
                history.push_back(std::move(lines.front()));
                if (history.size() > limit) { history.pop_front(); ++discarded; }
            } else ++discarded;
            lines.erase(lines.begin()); lines.push_back(make_line(width(), Cell{}, next_id_));
            advance_order(ordered_);
        }
        // LF preserves the column. Only the destination row can supply a base.
        // An automatic wrap is completed by the caller writing its new cell.
        if (!automatic) attach_before_cursor();
    }
    void put(uint32_t cp, const std::string& utf8, bool allow_isolated_mark = false) {
        int cells = stored_scalar_width(cp);
        if (cells < 0) throw InputError("unsupported Unicode scalar or sequence component");
        const bool mark = cells == 0;
        Style ink = style;
        int destination = column;
        bool pending = wrap_pending;
        const bool has_base = last_row == row && last_column >= 0;
        const bool standalone = allow_isolated_mark && mark && !has_base && column == 0 &&
                                !pending && supports_isolated_nonspacing_mark(cp);
        if (standalone) {
            cells = 1;
        } else if (mark) {
            if (!has_base) throw InputError("combining mark without adjacent base");
            auto& source = lines[last_row];
            require_content_revision();
            const auto maximum = (std::numeric_limits<uint64_t>::max)();
            if (source.version == maximum)
                throw std::overflow_error("line version exhausted");
            // A retained tail can change the available mark budget when cut.
            // Prepare it privately until both the attachment and its possible
            // successor have passed their revision checks.
            std::optional<Line> fitted;
            if (source.size() > static_cast<size_t>(width())) {
                fitted.emplace(source);
                materialize_columns(*fitted);
            }
            auto& line = fitted ? *fitted : source;
            auto& base = line[last_column];
            if (line.has_mark_capacity(base)) {
                line.append_mark(base, utf8);
                base.written = true;
                changed(line);
                if (fitted) source = std::move(*fitted);
                return;
            }
            // Keep the original zero-width scalar as the first mark of a
            // one-column continuation. At the right edge the preceding bytes
            // must survive even when ordinary autowrap has been disabled.
            ink = base.style;
            cells = 1;
            // CUP can place the protocol cursor on a wide trailing cell while
            // the preceding attachment still belongs to its two-column lead.
            // A continuation may only start after the complete footprint.
            if (destination < last_column + base.width) {
                destination = last_column + base.width;
                if (destination == width()) { destination = width() - 1; pending = true; }
            }
            if (pending) {
                // Committing the wrap changes the predecessor; committing the
                // new cell changes its successor. Reserve both before either.
                if (content_revision_ == maximum - 1)
                    throw std::overflow_error("screen content revision exhausted");
                if (row == region_bottom() || row + 1 == height()) {
                    if (order_revision_ == maximum || next_id_ == maximum)
                        throw std::overflow_error("screen cannot allocate a continuation row");
                } else if (lines[row + 1].version == maximum) {
                    throw std::overflow_error("line version exhausted");
                }
            }
            if (fitted) source = std::move(*fitted);
        }
        if (cells > width()) throw InputError("wide scalar cannot fit screen");
        // Insufficient room for a wide scalar keeps the existing pre-wrap
        // policy. The permission bit only gates consuming the delayed edge.
        if (((autowrap_enabled_ || mark) && pending) || destination + cells > width()) {
            const auto used = static_cast<size_t>(pending ? width() : destination);
            newline(true, used, mark);
            destination = 0;
        }
        auto& line = lines[row];
        changed(line);
        materialize_columns(line);
        for (int c = destination; c < destination + cells; ++c) break_glyph(line, c);
        line[destination] = {utf8, cells, ink, mark ? size_t{1} : size_t{0}, true, false, mark};
        if (mark && !standalone && grapheme_overflows_ != (std::numeric_limits<uint64_t>::max)()) ++grapheme_overflows_;
        if (cells == 2) line[destination + 1] = {"", 0, style, 0, true};
        last_row = row; last_column = destination;
        if (destination + cells == width()) { column = width() - 1; wrap_pending = true; }
        else column = destination + cells;
    }
    void selective_erase(int mode, bool display) {
        if (mode < 0 || mode > 2) throw InputError("unsupported selective erase mode");
        const int begin = display && mode != 0 ? 0 : row;
        const int end = display && mode != 1 ? height() : row + 1;
        for (int r = begin; r < end; ++r)
            selective_range(lines[r], r == row && mode == 0 ? column : 0,
                            r == row && mode == 1 ? column + 1 : width());
        finish_cell_edit();
    }
    void erase_line(int mode) {
        if (mode > 2) throw InputError("unsupported erase mode");
        auto& line = lines[row];
        changed(line);
        materialize_columns(line);
        clear_range(line, mode == 0 ? column : 0, mode == 1 ? column + 1 : width());
        // EL0/EL2 discard the retained document tail from the protocol cursor.
        // EL1 preserves the content extent, including erased prefix blanks.
        if (mode != 1) line.content_columns = (std::min)(line.content_columns, static_cast<size_t>(column));
        finish_cell_edit();
    }
    void erase_characters(int count) {
        if (count < 1) throw InputError("invalid erase character count");
        erase_range(lines[row], column, column + (std::min)(count, width() - column));
        // ECH edits the current physical row without moving the cursor. The
        // Microsoft Terminal ECH contract explicitly cancels delayed wrapping.
        finish_cell_edit();
    }
    void insert_lines(int count) {
        if (count < 1) throw InputError("invalid insert line count");
        const int bottom = region_bottom();
        const int insert = (std::min)(count, bottom + 1 - row);
        if (insert <= 0) { wrap_pending = false; return; }
        // Rows pushed past the bottom margin leave the screen; their identities
        // stay spent. Inserted rows are new lines and get fresh identities.
        for (int r = bottom; r >= row + insert; --r) lines[r] = std::move(lines[r - insert]);
        for (int r = row; r < row + insert; ++r) lines[r] = make_line(width(), Cell{}, next_id_);
        move(row, 0);
        // New ids may precede surviving rows; readers must refresh cached ranks.
        advance_order(false);
    }
    void delete_lines(int count) {
        if (count < 1) throw InputError("invalid delete line count");
        const int bottom = region_bottom();
        const int remove = (std::min)(count, bottom + 1 - row);
        if (remove <= 0) { wrap_pending = false; return; }
        for (int r = row; r <= bottom - remove; ++r) lines[r] = std::move(lines[r + remove]);
        for (int r = bottom - remove + 1; r <= bottom; ++r) lines[r] = make_line(width(), Cell{}, next_id_);
        move(row, 0);
        advance_order(ordered_ && bottom == height() - 1);
    }
    void insert_characters(int count) {
        if (count < 1) throw InputError("invalid insert character count");
        Line& line = lines[row];
        changed(line);
        materialize_columns(line);
        // Both halves address the same insertion boundary. The protocol cursor
        // stays on the actual addressed column even when the lead is to its left.
        const int first = glyph_start(line, column);
        // The number of blanks still fits the space after the addressed
        // cursor: ICH on the last column inserts at most one.
        const int shift = (std::min)(count, width() - column);
        const int cutoff = width() - shift;
        const bool replaces_wide = line[first].width == 2 && cutoff < first + 2;
        if (cutoff > first && line[cutoff].width == 0 && line[cutoff - 1].width == 2) {
            // Only its lead would survive at the right margin. That final
            // physical cell is unused padding in the resulting document.
            break_glyph(line, cutoff);
            line.content_columns = (std::min)(line.content_columns, static_cast<size_t>(width() - 1));
        }
        line.invalidate_mark_usage();
        for (int c = width() - 1; c >= first + shift; --c) replace_cell(line[c], std::move(line[c - shift]));
        clear_shift_gap(line, first, first + shift);
        if (replaces_wide)
            line.content_columns = (std::max)(line.content_columns, static_cast<size_t>(first + shift));
        finish_cell_edit();
    }
    void delete_characters(int count) {
        if (count < 1) throw InputError("invalid delete character count");
        Line& line = lines[row];
        // DCH addresses a half-open range. Resolve both endpoints on the
        // original row before moving any cells, leaving the cursor in place.
        const int end = column + (std::min)(count, width() - column);
        const int first = glyph_start(line, column);
        const int last = end == width() ? end : glyph_start(line, end);
        const int shift = last - first;
        if (!shift) { finish_cell_edit(); return; }
        changed(line);
        materialize_columns(line);
        line.invalidate_mark_usage();
        for (int c = first; c < width() - shift; ++c) replace_cell(line[c], std::move(line[c + shift]));
        clear_shift_gap(line, width() - shift, width());
        finish_cell_edit();
    }
    void reset() {
        // Clear the active text/history and reset the supported modes before
        // returning to primary. Identities already spent stay spent.
        const bool was_alternate = active_buffer_ == ScreenBuffer::alternate;
        if (was_alternate) retain_alternate_reset_rows();
        style = {}; // New blank cells use the reset pen; archived cells retain their own styles.
        for (int r = 0; r < height(); ++r) erase_range(lines[r], 0, width());
        if (!history.empty()) {
            history.clear();
            advance_order(ordered_);
        }
        row = column = 0;
        wrap_pending = false;
        autowrap_enabled_ = true;
        origin_mode_ = false;
        // Preserve the existing RIS origin-off policy across the saved frame.
        if (inactive_) inactive_->origin_mode_ = false;
        activate_buffer(ScreenBuffer::primary);
        if (was_alternate) {
            // RIS in alternate returns to a homed primary with full-height
            // margins. Keep its old position for a later explicit 1049 exit.
            style = {}; // New writes on the restored primary also start with the reset pen.
            primary_cursor_after_alternate_reset_.emplace(row, column);
            scroll_top = 0;
            scroll_bottom = -1;
            move(0, 0);
        } else {
            primary_cursor_after_alternate_reset_.reset();
        }
        invalidate_attachment();
    }
    size_t scrollback_lines() const { return history.size(); }
    bool can_clear_to_history() const {
        return active_buffer_ == ScreenBuffer::primary && (row || column || wrap_pending || used_rows(lines));
    }
    // A local Clear Screen keeps complete rows through the last written
    // cell, including rows below the caret. Do not reset application modes
    // or erase scrollback. An alternate page belongs to its application.
    void clear_to_history() {
        if (active_buffer_ != ScreenBuffer::primary) return;
        const size_t count = used_rows(lines);
        if (!count && !row && !column && !wrap_pending) return;
        replace_primary_page(count, Cell{});
        row = column = 0;
    }
    void erase_scrollback() {
        // ED3 drops scrollback only; the visible screen is untouched.
        if (!history.empty()) {
            history.clear();
            advance_order(ordered_);
        }
        discarded = 0;
    }
    void erase_display(int mode, EraseHistory policy = EraseHistory::leave_unchanged) {
        if (mode == 3) { erase_scrollback(); return; }
        if (mode == 2 && policy == EraseHistory::archive_primary && active_buffer_ == ScreenBuffer::primary) {
            // ED2 keeps the cursor, margins and pen. Preserve old identities
            // in scrollback and start a clean page, even for repeated ED2.
            replace_primary_page(text_rows(lines), blank());
            finish_cell_edit();
            return;
        }
        if (mode > 2) throw InputError("unsupported erase mode");
        for (int r = 0; r < height(); ++r)
            if (mode == 2 || (mode == 0 && r > row) || (mode == 1 && r < row)) erase_range(lines[r], 0, width());
        erase_line(mode);
    }
    void sgr(const std::vector<int>& params) {
        Style next = style;
        for (int p : params) {
            if (p == 0) {
                next = {};
                next.protected_text = style.protected_text;
            }
            else if (p == 1) next.bold = true;
            else if (p == 2) next.dim = true;
            // SGR 22 means "normal intensity": it clears bold and faint together.
            else if (p == 22) { next.bold = false; next.dim = false; }
            else if (p == 4) next.underline = true;
            else if (p == 24) next.underline = false;
            else if (p == 7) next.reverse = true;
            else if (p == 27) next.reverse = false;
            else if (p == 9) next.strikethrough = true;
            else if (p == 29) next.strikethrough = false;
            else if (p == 8) next.hidden = true;
            else if (p == 28) next.hidden = false;
            else if (p == 53) next.overline = true;
            else if (p == 55) next.overline = false;
            else if (p >= 30 && p <= 37) next.fg = p - 30;
            else if (p >= 40 && p <= 47) next.bg = p - 40;
            else if (p >= 90 && p <= 97) next.fg = p - 90 + 8;
            else if (p >= 100 && p <= 107) next.bg = p - 100 + 8;
            else if (p == 39) next.fg = -1;
            else if (p == 49) next.bg = -1;
            else throw InputError("unsupported SGR parameter");
        }
        style = next;
    }
    static void quoted(std::ostream& out, const std::string& value) {
        out << '"';
        static constexpr char hex[] = "0123456789abcdef";
        for (unsigned char c : value) {
            if (c < 32) out << "\\u00" << hex[c >> 4] << hex[c & 15];
            else { if (c == '"' || c == '\\') out << '\\'; out << static_cast<char>(c); }
        }
        out << '"';
    }
    void json(std::ostream& out) const {
        out << "{\"row\":" << row << ",\"column\":" << column
            << ",\"wrap_pending\":" << (wrap_pending ? "true" : "false")
            << ",\"discarded_history_lines\":" << discarded << ",\"lines\":[";
        for (size_t i = 0; i < lines.size(); ++i) { if (i) out << ','; quoted(out, text(lines[i])); }
        out << "],\"history\":[";
        for (size_t i = 0; i < history.size(); ++i) { if (i) out << ','; quoted(out, text(history[i])); }
        out << ']';
        details(out, "cell_details", lines); details(out, "history_cell_details", history);
        if (!style.plain()) { out << ",\"current_style\":"; style.json(out); }
        out << '}';
    }
};
} // namespace termforge
