// Engineering contracts for bounded, read-only Cell projection. These are not
// WindTerm resize observations or a complete grapheme/shaping implementation.
#include "terminal.hpp"
#include "history_view.hpp"
#include "text_selection.hpp"
#include "text_search.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace termforge;

static void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

static bool same_style(const Style& a, const Style& b) {
    return a.fg == b.fg && a.bg == b.bg && a.bold == b.bold && a.dim == b.dim &&
        a.underline == b.underline && a.reverse == b.reverse &&
        a.strikethrough == b.strikethrough && a.hidden == b.hidden && a.overline == b.overline;
}

static bool same_cell(const Cell& a, const Cell& b) {
    return a.text == b.text && a.width == b.width && same_style(a.style, b.style) &&
        a.marks == b.marks && a.written == b.written && a.clipped == b.clipped &&
        a.grapheme_fragment == b.grapheme_fragment && a.leading_spacer == b.leading_spacer;
}

static void same_source(const Screen& before, const Screen& after) {
    check(before.width() == after.width() && before.height() == after.height() &&
          before.retained_size() == after.retained_size() && before.history_size() == after.history_size() &&
          before.row == after.row && before.column == after.column &&
          before.wrap_pending == after.wrap_pending && before.discarded == after.discarded &&
          before.buffer_epoch() == after.buffer_epoch() && before.order_revision() == after.order_revision() &&
          same_style(before.style, after.style), "projection changed source membership or protocol state");
    for (size_t r = 0; r < before.retained_size(); ++r) {
        const auto& a = before.retained_line(r);
        const auto& b = after.retained_line(r);
        check(a.id == b.id && a.version == b.version && a.size() == b.size() &&
              a.ending == b.ending && a.next_id == b.next_id && a.wrap_columns == b.wrap_columns &&
              a.content_columns == b.content_columns && a.cropped == b.cropped,
              "projection changed a source row's identity, rank or content metadata");
        for (size_t c = 0; c < a.size(); ++c)
            check(same_cell(a[c], b[c]), "projection changed a source Cell");
    }
}

static void feed(Parser& parser, const std::string& source, bool bytewise) {
    if (bytewise) for (const char byte : source) parser.feed(std::string_view(&byte, 1));
    else parser.feed(source);
}

static void dsr(Parser& parser, const std::string& expected) {
    parser.feed("\x1b[6n");
    check(parser.take_replies() == std::vector<std::string>{expected}, "projection changed literal DSR");
}

static void one_span(const std::vector<ViewCellSpan>& spans, size_t row, size_t first, size_t last) {
    check(spans.size() == 1 && spans[0].row == row && spans[0].column_begin == first &&
          spans[0].column_end == last, "mapped range differs from its literal display footprint");
}

static void complete_atoms_and_mapping(ParseMode mode, bool bytewise) {
    Parser parser(3, 12, 0, mode);
    // Source cells: e-acute [0,1), e+acute [1,2), CJK [2,4), Z [4,5).
    const std::string body = "\xc3\xa9" "e\xcc\x81" "\xe7\x95\x8c" "Z";
    feed(parser, "\x1b[31;44;1;2;4;7;9;53m" + body + "\x1b[0m", bytewise);
    dsr(parser, "\x1b[1;6R");
    const Screen before = parser.screen;
    const TextDocument document(parser.screen);
    HistoryViewport viewport;
    const auto page = viewport.project(parser.screen, 8, 3, {0, 0}, 3);
    const auto revision = viewport.layout_revision();
    check(page.stop == ProjectionStop::source_end && page.source_rows_read == 3 &&
          page.snapshot.lines.size() == 3, "bounded Unicode page changed hard-row membership");
    const auto& row = page.snapshot.lines[0];
    check(row[0].text == "\xc3\xa9" && row[0].width == 1 && row[0].marks == 0 &&
          row[1].text == "e\xcc\x81" && row[1].width == 1 && row[1].marks == 1 &&
          row[2].text == "\xe7\x95\x8c" && row[2].width == 2 &&
          row[3].text.empty() && row[3].width == 0 && row[4].text == "Z",
          "projection split or rewrote a stored Unicode atom");
    for (size_t c = 0; c < 5; ++c)
        check(same_cell(row[c], before.visible_lines()[0][c]), "projection lost Cell style/marks/flags");
    check(row[0].style.fg == 1 && row[0].style.bg == 4 && row[0].style.bold && row[0].style.dim &&
          row[0].style.underline && row[0].style.reverse && row[0].style.strikethrough && row[0].style.overline,
          "styled Unicode fixture lost its attributes");
    check(row[5].text == " " && !row[5].written && row[5].style.plain() && row.id == 0 &&
          page.snapshot.cursor_row == -1, "display padding invented source content or a protocol caret");

    const auto trail = page.snapshot.mapping.hit(document, 0, 3, ViewAffinity::leading, revision);
    const auto end = page.snapshot.mapping.hit(document, 0, 4, ViewAffinity::trailing, revision);
    check(trail && end, "wide Cell hit endpoints are missing");
    TextSelection selection;
    check(selection.set(document, {*end, *trail}), "reverse drag could not normalize the wide Cell");
    const auto copied = selection.copy(document, 64);
    check(copied.status == SelectionCopyStatus::ok && copied.text == "\xe7\x95\x8c",
          "a trailing-cell drag copied half a wide Cell");
    one_span(page.snapshot.mapping.project(document, *selection.range(), revision), 0, 2, 4);

    struct Query { const char* bytes; size_t first, last; const char* copied; };
    // A query containing just the combining mark still owns the complete Cell.
    for (const auto query : {Query{"\xc3\xa9", 0, 1, "\xc3\xa9"},
                             Query{"\xcc\x81", 1, 2, "e\xcc\x81"},
                             Query{"\xe7\x95\x8c" "Z", 2, 5, "\xe7\x95\x8c" "Z"}}) {
        TextSearch search;
        const auto generation = search.start(document, query.bytes);
        for (int i = 0; i < 100 && search.status() == SearchStatus::running; ++i)
            search.step(document, generation, 4);
        check(search.status() == SearchStatus::complete && search.matches().size() == 1,
              "literal Unicode Find did not finish with one match");
        const auto match = search.match(document, 0);
        check(match && match->range.begin == *document.position(0, query.first) &&
              match->range.end == *document.position(0, query.last), "Find lost its complete source atom range");
        one_span(page.snapshot.mapping.project(document, match->range, revision), 0, query.first, query.last);
        TextSelection found;
        check(found.set(document, match->range) && found.copy(document, 64).text == query.copied,
              "Find range, display highlight and copied source disagree");
    }
    const auto next = viewport.project(parser.screen, 10, 3, {0, 0}, 3);
    check(!page.snapshot.mapping.hit(document, 0, 2, ViewAffinity::leading, viewport.layout_revision()) &&
          page.snapshot.mapping.project(document, *selection.range(), viewport.layout_revision()).empty(),
          "a prior Unicode layout accepted new-layout coordinates");
    check(next.snapshot.mapping.hit(document, 0, 2, ViewAffinity::leading, viewport.layout_revision()) ==
          document.position(0, 2), "fresh Unicode layout lost the stable source position");
    check(selection.copy(document, 64).text == "\xe7\x95\x8c", "display-only relayout invalidated source selection");
    same_source(before, parser.screen);
    dsr(parser, "\x1b[1;6R");
    parser.finish();
}

static void exact_fit_pages_preserve_atoms() {
    Parser parser(3, 6, 0);
    parser.feed("\xc3\xa9" "e\xcc\x81" "\xe7\x95\x8c" "Z");
    const Screen before = parser.screen;
    HistoryViewport viewport;
    const auto first = viewport.project(parser.screen, 2, 1, {0, 0}, 1);
    check(first.stop == ProjectionStop::page_full && first.source_rows_read == 1 &&
          first.snapshot.lines.size() == 1 && first.snapshot.lines[0][0].text == "\xc3\xa9" &&
          first.snapshot.lines[0][1].text == "e\xcc\x81" && first.next.bound &&
          first.next.row == 0 && first.next.column == 2, "first page consumed bytes instead of complete Cells");
    const auto second = viewport.project(parser.screen, 2, 1, first.next, 1);
    check(second.stop == ProjectionStop::page_full && second.source_rows_read == 1 &&
          second.snapshot.lines.size() == 1 && second.snapshot.lines[0][0].text == "\xe7\x95\x8c" &&
          second.snapshot.lines[0][0].width == 2 && second.snapshot.lines[0][1].width == 0 &&
          second.snapshot.lines[0][1].text.empty() && second.next.row == 0 && second.next.column == 4,
          "page continuation split or duplicated a wide lead/trail pair");
    const auto third = viewport.project(parser.screen, 2, 1, second.next, 1);
    check(third.source_rows_read == 1 && third.snapshot.lines.size() == 1 &&
          third.snapshot.lines[0][0].text == "Z" && third.next.row == 1 && third.next.column == 0,
          "whole-atom pagination lost the suffix");
    same_source(before, parser.screen);
}

static std::string repeated(std::string_view scalar, size_t count) {
    std::string bytes;
    bytes.reserve(scalar.size() * count);
    while (count--) bytes.append(scalar);
    return bytes;
}

static void modifier_breaks_and_continuations() {
    const std::string thumb = "\xf0\x9f\x91\x8d";
    const std::string medium = "\xf0\x9f\x8f\xbd";
    const auto verify = [](const std::string& prefix, const std::string& continuation,
                           size_t split, size_t columns) {
        Parser parser(1, 91, 0);
        feed(parser, prefix + continuation, true);
        const Screen before = parser.screen;
        const TextDocument document(parser.screen);
        HistoryViewport view;
        const auto first = view.project(parser.screen, columns, 1, {0, 0}, 1);
        check(first.next.row == 0 && first.next.column == split &&
              project_line(first.snapshot.lines.at(0)).text == prefix,
              "first page ended at a different source boundary");
        const auto next = view.project(parser.screen, columns, 1, first.next, 1);
        check(project_line(next.snapshot.lines.at(0)).text == continuation,
              "modifier or its base lost when resuming the page");
        auto job = view.begin_projection(parser.screen, columns, 2);
        const auto step = view.step_projection(parser.screen, job, 1);
        check(step.page && step.source_rows_read == 1 && step.page->snapshot.lines.size() == 2 &&
              project_line(step.page->snapshot.lines[0]).text == prefix &&
              project_line(step.page->snapshot.lines[1]).text == continuation,
              "incremental and single-page modifier layouts differ");
        const auto& mapping = step.page->snapshot.mapping;
        const auto hit = mapping.hit(document, 1, 0, ViewAffinity::leading, view.layout_revision());
        const auto edge = mapping.hit(document, 0, columns, ViewAffinity::trailing, view.layout_revision());
        check(hit && edge && *hit == *edge && hit->column == split, "modifier wrap introduced a false hit position");
        same_source(before, parser.screen);
    };
    const std::string left(59, 'a');
    for (int low = 0xbb; low <= 0xbf; ++low)
        verify(left, thumb + "\xf0\x9f\x8f" + static_cast<char>(low) + "|Z", 59, 61);
    verify(left, "A" + medium + "|Z", 59, 61);
    verify(left, "a\xcc\x81" + medium + "|Z", 59, 61);
    verify(left, "\xe4\xb8\xad" + medium + "|Z", 59, 61);
    verify(std::string(57, 'a'), thumb + medium + medium + "|Z", 57, 61);
    verify(std::string(57, 'a') + thumb + medium, "|Z", 61, 61);
    verify(left + thumb, thumb + "|Z", 61, 61);
    verify(left + thumb, "\xf0\x9f\x8f\xba|Z", 61, 61); // Neighbor before U+1F3FB.
    verify(left + thumb, "\xf0\x9f\x90\x80|Z", 61, 61); // Neighbor after U+1F3FF.
    verify(thumb, medium, 2, 2);
    verify(thumb, medium + "Z", 2, 3);
}

static void check_copy(const TextDocument& document, TextRange range, const std::string& expected) {
    TextSelection selection;
    check(selection.set(document, range), "source range could not be selected");
    const auto copy = selection.copy(document, expected.size());
    check(copy.status == SelectionCopyStatus::ok && copy.text == expected, "selection changed original UTF-8");
    const auto short_copy = selection.copy(document, expected.size() - 1);
    check(short_copy.status == SelectionCopyStatus::limit_exceeded && short_copy.text.empty(),
          "bounded copy returned a truncated sequence");
}

static void check_find(const TextDocument& document, const std::string& query, TextRange expected) {
    TextSearch search;
    const auto generation = search.start(document, query);
    for (size_t step = 0; step < 1000 && search.status() == SearchStatus::running; ++step)
        search.step(document, generation, 128);
    const auto result = search.match(document, 0);
    check(search.status() == SearchStatus::complete && search.matches().size() == 1 && result &&
          result->range.begin == expected.begin && result->range.end == expected.end,
          "literal Find did not return the complete source cells across marks");
}

static void retained_mark_density() {
    Parser parser(4, 8, 32, ParseMode::strict);
    std::string original;
    const auto accents = repeated("\xcc\x81", 4096);
    for (char id = 'A'; id <= 'I'; ++id)
        original += std::string(1, id) + accents + "1234567";
    original += "X";
    parser.feed(original);
    check(parser.screen.history_size() == 6 && parser.screen.retained_size() == 10 &&
          parser.grapheme_overflows() == 0, "dense source must retain all its soft wraps");
    const auto before = parser.screen;
    const TextDocument document(parser.screen);
    check_copy(document, {*document.position(0, 0), *document.position(9, 1)}, original);
    HistoryViewport viewport;
    for (const unsigned width : {91u, 61u, 91u, 8u}) {
        const auto page = viewport.project(parser.screen, width, 12, {0, 0}, 10);
        std::string projected;
        for (const auto& line : page.snapshot.lines) projected += project_line(line).text;
        check(projected == original, "dense retained projection lost or repeated UTF-8 after resizing");
        for (size_t i = 0; i < 9; ++i) {
            const size_t position = i * 8;
            const auto& cell = page.snapshot.lines.at(position / width).at(position % width);
            check(cell.text == std::string(1, static_cast<char>('A' + i)) + accents &&
                  cell.width == 1 && cell.marks == 4096, "marked base lost its full source after resizing");
        }
    }
    same_source(before, parser.screen);
}

static void fixed_mark_counts(ParseMode mode, bool bytewise) {
    for (const size_t count : {1, 16, 17, 32, 4096}) {
        Parser parser(2, 6, 0, mode);
        const auto atom = "e" + repeated("\xcc\x81", count);
        feed(parser, "A" + atom + "Z", bytewise);
        dsr(parser, "\x1b[1;4R");
        const auto& cell = parser.screen.visible_lines()[0][1];
        check(cell.text == atom && cell.width == 1 && cell.marks == count && !cell.grapheme_fragment &&
              parser.grapheme_overflows() == 0 && parser.diagnostics().replaced_scalars == 0,
              "fixed combining input did not remain on one original base");
        HistoryViewport viewport;
        const auto page = viewport.project(parser.screen, 6, 2, {0, 0}, 2);
        check(same_cell(cell, page.snapshot.lines[0][1]), "projection rejected or rewrote a long base");
        const TextDocument document(parser.screen);
        const TextRange base{*document.position(0, 1), *document.position(0, 2)};
        check_copy(document, base, atom);
        check_find(document, "e\xcc\x81", base);
    }
}

static void long_four_byte_scalars() {
    Parser parser(2, 4, 0);
    const auto atom = "\xf0\xa0\x80\x80" + repeated("\xf0\x9d\x86\x85", 4096);
    parser.feed(atom + "Z");
    HistoryViewport viewport;
    const auto page = viewport.project(parser.screen, 4, 2, {0, 0}, 2);
    const auto& row = page.snapshot.lines[0];
    check(atom.size() == 16388 && row[0].text == atom && row[0].marks == 4096 &&
          row[0].width == 2 && row[1].width == 0 && row[2].text == "Z",
          "supplementary base or marks lost UTF-8 or their wide footprint");
}

// A full physical row budget is different from a fixed limit per glyph. Each
// cell can still store its reserved marks after a neighboring cell used the pool.
static void shared_budget_reuse(ParseMode mode, bool bytewise) {
    Parser parser(2, 8, 0, mode);
    const auto capacity = Line::reserved_marks_per_cell + Line::shared_mark_limit;
    const auto full = repeated("\xcc\x81", capacity);
    const auto reserve = repeated("\xcc\x82", Line::reserved_marks_per_cell);
    feed(parser, "A" + full + "B" + reserve + "\xcc\x83", bytewise);
    const auto& row = parser.screen.visible_lines()[0];
    check(row[0].text == "A" + full && row[1].text == "B" + reserve && row[2].text == "\xcc\x83" &&
          row[2].grapheme_fragment && row[2].marks == 1 && row[2].width == 1 &&
          parser.grapheme_overflows() == 1, "shared budget allocation did not preserve the next cell's reserve");
    feed(parser, "\x1b[1;1HX\x1b[1;4HD" + full, bytewise);
    check(parser.screen.visible_lines()[0][3].text == "D" + full && parser.grapheme_overflows() == 1,
          "overwriting a base did not release its shared marks");
    feed(parser, "\x1b[2K\rE" + full, bytewise);
    check(parser.screen.visible_lines()[0][0].text == "E" + full && parser.grapheme_overflows() == 1,
          "erasing the row did not release its shared marks");
    parser.feed("\x1b[?1049h\x1b[?1049l\x1b" "c");
    check(parser.grapheme_overflows() == 1 && parser.diagnostics().replaced_scalars == 0,
          "switching buffers or resetting duplicated or forgot a recorded fragment");
}

static void spilled_marks_at_margin(ParseMode mode, bool bytewise, bool autowrap) {
    Parser parser(3, 6, 4, mode);
    if (!autowrap) parser.feed("\x1b[?7l");
    const auto capacity = Line::reserved_marks_per_cell + Line::shared_mark_limit;
    const auto base = "\xe7\x95\x8c" + repeated("\xcc\x81", capacity - 1) + "\xcc\x82";
    const auto first = "\xcc\x83" + repeated("\xcc\x81", capacity - 2) + "\xcc\x84";
    const std::string second = "\xcc\x85";
    feed(parser, "ABCD\x1b[31m" + base + first + second + "Z", bytewise);
    dsr(parser, "\x1b[2;4R");
    const auto& upper = parser.screen.visible_lines()[0];
    const auto& lower = parser.screen.visible_lines()[1];
    check(upper[4].text == base && upper[4].marks == capacity && upper[4].width == 2 &&
          upper[5].width == 0 && continues_into(upper, lower), "the margin spill lost its wide base or soft join");
    check(lower[0].text == first && lower[0].marks == capacity && lower[0].width == 1 &&
          lower[1].text == second && lower[1].marks == 1 && lower[1].width == 1 &&
          lower[0].grapheme_fragment && lower[1].grapheme_fragment &&
          lower[0].written && lower[1].written && lower[0].style.fg == 1 && lower[1].style.fg == 1 &&
          lower[2].text == "Z" && parser.grapheme_overflows() == 2 && parser.diagnostics().replaced_scalars == 0,
          "fragment storage, style, suffix or counter differs");

    auto check_document = [&] {
        const TextDocument document(parser.screen);
        const auto begin = *document.position(0, 4), next = *document.position(1, 0);
        const auto one = *document.position(1, 1), two = *document.position(1, 2);
        check_copy(document, {begin, two}, base + first + second);
        check_copy(document, {next, two}, first + second);
        check_find(document, "\xcc\x82\xcc\x83", {begin, one});
        check_find(document, "\xcc\x84\xcc\x85", {next, two});
        HistoryViewport viewport;
        // Wider projection puts both separately budgeted source rows together.
        const auto page = viewport.project(parser.screen, 10, 2, {0, 0}, 2);
        const auto& joined = page.snapshot.lines.at(0);
        check(joined[4].text == base && joined[5].width == 0 && joined[6].text == first &&
              joined[7].text == second && joined[8].text == "Z", "joined projection lost fragment text");
        one_span(page.snapshot.mapping.project(document, {begin, two}, viewport.layout_revision()), 0, 4, 8);
        auto job = viewport.begin_projection(parser.screen, 10, 1);
        const auto partial = viewport.step_projection(parser.screen, job, 1);
        check(!partial.page && partial.status == ProjectionStepStatus::yielded,
              "incremental projection published half of the soft-wrapped marked row");
        const auto complete = viewport.step_projection(parser.screen, job, 1);
        check(complete.page && complete.page->snapshot.lines.size() == 1,
              "incremental projection did not finish the joined row");
        for (size_t column = 0; column < joined.size(); ++column)
            check(same_cell(joined[column], complete.page->snapshot.lines[0].at(column)),
                  "incremental projection changed a joined cell");
        one_span(complete.page->snapshot.mapping.project(document, {begin, two}, viewport.layout_revision()), 0, 4, 8);
        check(parser.grapheme_overflows() == 2, "read-only projection counted a new spill");
    };
    check_document();
    parser.screen.resize(3, 8);
    parser.feed("\x1b[3;1H\n\n");
    check(parser.screen.history_size() == 2, "fixture did not move both source rows into history");
    check_document();
}

static void spill_after_wide_trail(ParseMode mode, bool bytewise) {
    const std::string base = "\xe7\x95\x8c" + repeated("\xcc\x81", 4096);
    const std::string spill = "\xcc\x82";
    for (const bool resize : {false, true}) {
        Parser parser(2, 5, 4, mode);
        feed(parser, base + "\x1b[1;2H", bytewise);
        if (resize) parser.screen.resize_columns_preserving(4);
        feed(parser, spill + "Z", bytewise);
        const auto& row = parser.screen.visible_lines()[0];
        check(row[0].width == 2 && row[0].text == base && row[1].width == 0 &&
              row[2].grapheme_fragment && row[2].text == spill && row[3].text == "Z" &&
              parser.grapheme_overflows() == 1, "spill at addressed wide trail overwrote its own base");
        const TextDocument doc(parser.screen);
        check_copy(doc, {*doc.position(0, 0), *doc.position(0, 4)}, base + spill + "Z");
    }
}

static void spill_below_scroll_region(ParseMode mode, bool bytewise) {
    const std::string base = "e" + repeated("\xcc\x81", 4096);
    const std::string spill = "\xcc\x82";
    Parser parser(3, 1, 4, mode);
    feed(parser, "\x1b[1;2rA\x1b[2;1HB\x1b[3;1H" + base + spill, bytewise);
    const auto& screen = parser.screen;
    check(screen.history_size() == 1 && screen.retained_line(0)[0].text == "A" &&
          screen.retained_line(1)[0].text == "B" && screen.retained_line(2)[0].text == base &&
          screen.retained_line(3)[0].text == spill && screen.retained_line(3)[0].grapheme_fragment &&
          continues_into(screen.retained_line(2), screen.retained_line(3)) &&
          screen.region_top() == 0 && screen.region_bottom() == 1 && parser.grapheme_overflows() == 1,
          "spill below the scroll region failed to preserve content, order or margins");
    const TextDocument doc(screen);
    check_copy(doc, {*doc.position(2, 0), *doc.position(3, 1)}, base + spill);

    Parser no_history(1, 1, 0, mode);
    feed(no_history, base, bytewise);
    const auto original_id = no_history.screen.retained_line(0).id;
    feed(no_history, spill, bytewise);
    const auto& last = no_history.screen.retained_line(0);
    check(no_history.screen.history_size() == 0 && no_history.screen.discarded == 1 &&
          last.id != original_id && last[0].grapheme_fragment && last[0].text == spill,
          "one-cell viewport did not retire the source row at its configured history limit");
}

static void marks_on_addressed_blank(ParseMode mode, bool bytewise) {
    Parser parser(2, 5, 4, mode);
    const auto marks = repeated("\xcc\x81", 4096);
    const std::string base = " " + marks, spill = "\xcc\x82";
    feed(parser, "\x1b[1;2H" + marks, bytewise);
    const TextDocument doc(parser.screen);
    const auto range = [&](size_t end) { return TextRange{*doc.position(0, 0), *doc.position(0, end)}; };
    check(doc.line(0).projection.text == base && doc.line(0).projection.spans.size() == 1 &&
          parser.grapheme_overflows() == 0, "marks attached to an allocated blank were trimmed as unused padding");
    check_copy(doc, range(1), base);
    feed(parser, spill, bytewise);
    check(doc.line(0).projection.spans.size() == 2 && parser.grapheme_overflows() == 1,
          "addressed blank and its spill did not retain separate cell coordinates");
    check_copy(doc, range(1), base);
    check_copy(doc, range(2), base + spill);
    check_copy(doc, {*doc.position(0, 1), *doc.position(0, 2)}, spill);
}

static void exhausted_mark_write_preserves_retained_width() {
    Parser parser(2, 5, 4);
    parser.feed("ABCDE");
    auto rows = parser.screen.visible_lines();
    rows[0].version = (std::numeric_limits<uint64_t>::max)();
    parser.screen.publish({}, std::move(rows));
    parser.screen.resize_columns_preserving(3);
    parser.feed("\x1b[1;3H");
    const Screen before = parser.screen;
    bool rejected = false;
    try { parser.feed("\xcc\x81"); }
    catch (const std::overflow_error&) { rejected = true; }
    check(rejected && before.visible_lines()[0].size() == 5 &&
          parser.screen.content_revision() == before.content_revision() &&
          parser.grapheme_overflows() == 0, "exhausted line version did not reject the mark atomically");
    same_source(before, parser.screen);
}

static void source_window_does_not_publish_a_partial_logical_row() {
    Parser parser(3, 4, 0);
    parser.feed("\xc3\xa9" "e\xcc\x81" "\xe7\x95\x8c" "Z");
    const Screen before = parser.screen;
    HistoryViewport viewport;
    const auto limited = viewport.project(parser.screen, 6, 1, {0, 0}, 1);
    check(limited.stop == ProjectionStop::source_limit && limited.source_rows_read == 1 &&
          limited.snapshot.lines.empty() && limited.next.bound &&
          limited.next.row == 0 && limited.next.column == 0,
          "Unicode source-window exhaustion published a partial soft row or falsely advanced");
    const auto resumed = viewport.project(parser.screen, 6, 1, limited.next, 2);
    check(resumed.source_rows_read == 2 && resumed.snapshot.lines.size() == 1 &&
          resumed.snapshot.lines[0][0].text == "\xc3\xa9" &&
          resumed.snapshot.lines[0][1].text == "e\xcc\x81" &&
          resumed.snapshot.lines[0][2].text == "\xe7\x95\x8c" &&
          resumed.snapshot.lines[0][3].width == 0 && resumed.snapshot.lines[0][4].text == "Z" &&
          resumed.next.row == 2 && resumed.next.column == 0,
          "expanded source window lost or duplicated complete Unicode atoms");
    same_source(before, parser.screen);
}

template<class Operation>
static void rejects_without_publication(HistoryViewport& viewport, const Screen& screen, Operation operation) {
    const auto revision = viewport.layout_revision();
    const Screen before = screen;
    bool rejected = false;
    try { operation(); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "unsupported projection source/request did not throw invalid_argument");
    check(viewport.layout_revision() == revision, "failed projection advanced the published layout");
    same_source(before, screen);
}

static void invalid_atom_request(bool trail_start) {
    Parser parser(2, 8, 0);
    parser.feed("A");
    HistoryViewport viewport;
    (void)viewport.project(parser.screen, 8, 2, {0, 0}, 2);
    parser.feed("\r\xe7\x95\x8c" "Z");
    rejects_without_publication(viewport, parser.screen, [&] {
        // No assertion about a two-column atom with one column remaining on an
        // otherwise wider page. Only impossible width=1 and a mid-atom start.
        (void)viewport.project(parser.screen, trail_start ? 8 : 1, 2,
                               {0, trail_start ? size_t{1} : size_t{0}}, 2);
    });
}

enum class InvalidSource { orphan_trail, missing_trail, nonempty_trail, marked_trail,
                           lead_at_end, overlong_text, clipped, fragment, spacer };

static void invalid_imported_source(InvalidSource kind) {
    Parser parser(2, 8, 0);
    parser.feed("A");
    HistoryViewport viewport;
    (void)viewport.project(parser.screen, 8, 2, {0, 0}, 2);
    auto rows = parser.screen.visible_lines();
    auto& line = rows[0];
    switch (kind) {
    case InvalidSource::orphan_trail: line[1] = {"", 0, {}, 0, true}; break;
    case InvalidSource::missing_trail: line[1] = {"\xe7\x95\x8c", 2, {}, 0, true}; break;
    case InvalidSource::nonempty_trail:
    case InvalidSource::marked_trail:
        line[1] = {"\xe7\x95\x8c", 2, {}, 0, true};
        line[2] = {"", 0, {}, 0, true};
        if (kind == InvalidSource::nonempty_trail) line[2].text = "X";
        else line[2].marks = 1;
        break;
    case InvalidSource::lead_at_end: line[7] = {"\xe7\x95\x8c", 2, {}, 0, true}; break;
    case InvalidSource::overlong_text: line[0].text.assign(69, 'A'); break;
    case InvalidSource::clipped: line[0].clipped = true; break;
    case InvalidSource::fragment: line[0].grapheme_fragment = true; break;
    case InvalidSource::spacer: line[0].leading_spacer = true; break;
    }
    ++line.version;
    parser.screen.publish({}, std::move(rows));
    rejects_without_publication(viewport, parser.screen, [&] {
        (void)viewport.project(parser.screen, 8, 2, {0, 0}, 2);
    });
}

static void check_invalid_import_views(HistoryViewport& viewport, const Screen& screen) {
    rejects_without_publication(viewport, screen, [&] {
        (void)viewport.project(screen, 8, 2, {0, 0}, 2);
    });
    auto job = viewport.begin_projection(screen, 8, 2);
    rejects_without_publication(viewport, screen, [&] {
        (void)viewport.step_projection(screen, job, 2);
    });
}

static void invalid_imported_atoms() {
    // publish() is also an import boundary. A byte cap alone must not accept
    // malformed UTF-8, multiple bases, or metadata incompatible with the atom.
    const auto capacity = Line::reserved_marks_per_cell + Line::shared_mark_limit;
    const auto too_many = repeated("\xcc\x81", capacity + 1);
    const std::vector<Cell> atoms = {
        {"AB", 1}, {"A", 1, {}, 1}, {"e\xcc\x81", 1},
        {"\xc3", 1}, {"\x80", 1}, {"\xed\xa0\x80", 1},
        {"\xc0\xaf", 1}, {"\xf4\x90\x80\x80", 1},
        {"\xcc\x81", 1}, {"\n", 1}, {"A", 2},
        {"x" + too_many, 1, {}, capacity + 1, true},
        {too_many, 1, {}, capacity + 1, true, false, true},
        {"\xcc\x81", 1, {}, 2, true, false, true},
        {"\xcc\x81", 1, {}, 1, false, false, true},
        {"\xcc\x81", 1, {}, 1, true, true, true},
        {"\xcc\x81", 1, {}, 1, true, false, true, true},
        {"\xcc\x81", 2, {}, 1, true, false, true},
        {"\xcc\x81" "A", 1, {}, 2, true, false, true},
        {"\xcc", 1, {}, 1, true, false, true}
    };
    for (const auto& atom : atoms) {
        Parser parser(2, 8, 0);
        parser.feed("A");
        HistoryViewport viewport;
        (void)viewport.project(parser.screen, 8, 2, {0, 0}, 2);
        auto rows = parser.screen.visible_lines();
        rows[0][0] = atom;
        if (atom.width == 2) rows[0][1] = {"", 0};
        ++rows[0].version;
        parser.screen.publish({}, std::move(rows));
        check_invalid_import_views(viewport, parser.screen);
    }
}

static void imported_marks_share_future_capacity() {
    Parser parser(2, 8, 0);
    parser.feed("AB");
    auto rows = parser.screen.visible_lines();
    const auto capacity = Line::reserved_marks_per_cell + Line::shared_mark_limit;
    const auto full = repeated("\xcc\x81", capacity);
    // Two individually valid cells can originate in two separately budgeted
    // source rows and meet in one row imported from a remap.
    rows[0][0] = {"A" + full, 1, {}, capacity, true};
    rows[0][1] = {full, 1, {}, capacity, true, false, true};
    ++rows[0].version;
    parser.screen.publish({}, std::move(rows));
    HistoryViewport viewport;
    const TextDocument document(parser.screen);
    check_copy(document, {*document.position(0, 0), *document.position(0, 2)}, "A" + full + full);
    auto job = viewport.begin_projection(parser.screen, 8, 2);
    const auto step = viewport.step_projection(parser.screen, job, 2);
    check(step.page && step.page->snapshot.lines[0][0].text == "A" + full &&
          step.page->snapshot.lines[0][1].text == full &&
          step.page->snapshot.lines[0][1].grapheme_fragment && parser.grapheme_overflows() == 0,
          "projection rejected or recounted an imported valid fragment");

    const auto reserve = repeated("\xcc\x82", Line::reserved_marks_per_cell);
    parser.feed("\x1b[1;3HC" + reserve + "\xcc\x83");
    const auto& row = parser.screen.visible_lines()[0];
    check(row[0].text == "A" + full && row[1].text == full && row[2].text == "C" + reserve &&
          row[3].text == "\xcc\x83" && row[3].grapheme_fragment && parser.grapheme_overflows() == 1,
          "imported row lost stored bytes or ignored the exhausted shared budget for future input");
}

static void rejected_wrapped_fragment_leaves_both_rows_untouched() {
    Parser parser(2, 3, 2);
    auto rows = parser.screen.visible_lines();
    rows[1].version = (std::numeric_limits<uint64_t>::max)();
    parser.screen.publish({}, std::move(rows));
    const auto base = std::string("\xe7\x95\x8c") + repeated("\xcc\x81", 4096);
    parser.feed(base + "Z");
    parser.screen.resize_columns_preserving(2);
    parser.feed("\x1b[1;2H");
    const auto& screen = parser.screen;
    const auto before = screen.visible_lines()[0];
    const auto revision = screen.content_revision(), order = screen.order_revision();
    bool rejected = false;
    try { parser.feed("\xcc\x82"); } catch (const std::overflow_error&) { rejected = true; }
    const auto& after = screen.visible_lines()[0];
    check(rejected && screen.row == 0 && screen.column == 1 && !screen.wrap_pending &&
          screen.content_revision() == revision && screen.order_revision() == order &&
          after.id == before.id && after.version == before.version && after.ending == before.ending &&
          after.next_id == before.next_id && after.size() == 3 && after[2].text == "Z" &&
          after[0].text == base && screen.visible_lines()[1].version == (std::numeric_limits<uint64_t>::max)() &&
          !parser.grapheme_overflows(), "rejected wrap changed source bytes, coordinates or versions");
}

static void new_fragment_link_uses_the_current_cropped_footprint() {
    Parser parser(2, 4, 2);
    parser.feed("ABCD");
    parser.screen.resize(2, 3);
    check(parser.screen.visible_lines()[0].cropped, "setup did not crop the old row");
    const auto base = std::string("X") + repeated("\xcc\x81", 4096);
    parser.feed("\x1b[1;3H" + base + "\xcc\x82");
    const TextDocument document(parser.screen);
    check(document.meta(0).joins_next && parser.grapheme_overflows() == 1,
          "fresh mark continuation inherited the stale crop of an earlier wrap");
    check_copy(document, {*document.position(0, 0), *document.position(1, 1)}, "AB" + base + "\xcc\x82");
}

static void erasing_shared_marks_releases_their_storage() {
    Parser parser(2, 40, 0);
    const auto marks = repeated("\xcc\x81", Line::reserved_marks_per_cell + Line::shared_mark_limit);
    const auto ordinary_capacity = Cell{}.text.capacity();
    const auto& row = parser.screen.visible_lines()[0];
    for (int column = 1; column <= 40; ++column) {
        const auto cup = "\x1b[1;" + std::to_string(column) + "H";
        parser.feed(cup + "A" + marks + cup + "B");
    }
    for (const auto& cell : row)
        check(cell.text == "B" && cell.text.capacity() <= 2 * ordinary_capacity + 32,
              "erased cells retained heap storage for a whole shared mark budget");

    parser.feed("\x1b[1;1HA" + marks + "\x1b[1;1H\x1b[8@");
    check(row[8].text == "A" + marks, "ICH lost the long cell");
    parser.feed("\x1b[8P");
    check(row[0].text == "A" + marks, "DCH lost the long cell");
    for (size_t index = 1; index < row.size(); ++index)
        check(row[index].text.capacity() <= 2 * ordinary_capacity + 32, "cell shift stranded a shared allocation");
}

int main() {
    size_t passed = 0, failed = 0;
    const auto run = [&](const std::string& name, const auto& operation) {
        try { operation(); ++passed; }
        catch (const std::exception& error) { ++failed; std::cerr << name << ": " << error.what() << '\n'; }
    };
    run("discarded-shared-storage", erasing_shared_marks_releases_their_storage);
    run("atomic-wrapped-fragment", rejected_wrapped_fragment_leaves_both_rows_untouched);
    run("fresh-link-after-crop", new_fragment_link_uses_the_current_cropped_footprint);
    for (const auto mode : {ParseMode::strict, ParseMode::recovery})
        for (const bool bytewise : {false, true})
            run(std::string(mode == ParseMode::strict ? "strict/" : "recovery/") +
                (bytewise ? "bytewise" : "whole"), [&] { complete_atoms_and_mapping(mode, bytewise); });
    run("exact-fit-pages", exact_fit_pages_preserve_atoms);
    run("modifier-wrap", modifier_breaks_and_continuations);
    run("four-byte-scalars", long_four_byte_scalars);
    for (const auto mode : {ParseMode::strict, ParseMode::recovery}) {
        for (const bool bytewise : {false, true}) {
            const std::string format = std::string(mode == ParseMode::strict ? "strict/" : "recovery/") +
                                       (bytewise ? "bytewise/" : "whole/");
            run(format + "fixed-mark-counts", [&] { fixed_mark_counts(mode, bytewise); });
            run(format + "shared-budget-reuse", [&] { shared_budget_reuse(mode, bytewise); });
            run(format + "spill-after-wide-trail", [&] { spill_after_wide_trail(mode, bytewise); });
            run(format + "spill-below-scroll-region", [&] { spill_below_scroll_region(mode, bytewise); });
            run(format + "marks-on-addressed-blank", [&] { marks_on_addressed_blank(mode, bytewise); });
            for (const bool autowrap : {false, true})
                run(format + (autowrap ? "wrap-on" : "wrap-off"),
                    [&] { spilled_marks_at_margin(mode, bytewise, autowrap); });
        }
    }
    run("source-window-resume", source_window_does_not_publish_a_partial_logical_row);
    run("mid-trail-start", [] { invalid_atom_request(true); });
    run("width-one", [] { invalid_atom_request(false); });
    run("invalid-imported-atoms", invalid_imported_atoms);
    run("imported-marks-share-future-capacity", imported_marks_share_future_capacity);
    run("retained-mark-density", retained_mark_density);
    run("exhausted-mark-write", exhausted_mark_write_preserves_retained_width);
    for (const auto entry : {
        std::pair{InvalidSource::orphan_trail, "orphan-trail"},
        std::pair{InvalidSource::missing_trail, "missing-trail"},
        std::pair{InvalidSource::nonempty_trail, "nonempty-trail"},
        std::pair{InvalidSource::marked_trail, "marked-trail"},
        std::pair{InvalidSource::lead_at_end, "lead-at-end"},
        std::pair{InvalidSource::overlong_text, "multiple-base-scalars"},
        std::pair{InvalidSource::clipped, "candidate-clipped"},
        std::pair{InvalidSource::fragment, "candidate-fragment"},
        std::pair{InvalidSource::spacer, "candidate-spacer"}})
        run(entry.second, [&] { invalid_imported_source(entry.first); });
    std::cout << "Unicode display projection engineering checks: " << passed << '/' << passed + failed
              << " cases passed (no original resize, remaining-column, attachment or Qt claim)\n";
    return failed ? 1 : 0;
}
