#include "terminal.hpp"
#include "history_view.hpp"
#include "text_selection.hpp"
#include <cstdio>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
std::string row_text(const termforge::Screen& screen, int row) {
    std::string text;
    for (const auto& cell : screen.visible_lines()[static_cast<size_t>(row)]) text += cell.text;
    while (!text.empty() && text.back() == ' ') text.pop_back();
    return text;
}

void check_selective_erase(termforge::ParseMode mode) {
    using namespace termforge;
    const std::string protect = "\x1b[1\"q", normal = "\x1b[0\"q";
    const std::string source = "F" + protect + "X" + normal + "!\x1b[6;1HA" + protect + "BC" + normal +
                               "YZ\x1b[12;1HTail\x1b[6;3H";
    for (int line = 0; line <= 1; ++line) {
        const auto command = [&](int n) {
            return "\x1b[?" + std::to_string(n) + (line ? "K" : "J");
        };
        Parser p(12, 15, 25, mode, EraseHistory::archive_primary);
        p.feed(source);
        p.feed(command(1));
        require(row_text(p.screen, 0) == (line ? "FX!" : " X") && row_text(p.screen, 5) == " BCYZ" &&
                row_text(p.screen, 11) == "Tail", "selective prefix lost protected cells or crossed a row");
        p.feed(command(0));
        require(row_text(p.screen, 5) == " BC" && row_text(p.screen, 11) == (line ? "Tail" : ""),
                "selective suffix did not stop at the right boundary");
        p.feed(command(2) + "\x1b[6n");
        require(row_text(p.screen, 5) == " BC" && !p.screen.scrollback_lines() &&
                p.take_replies() == std::vector<std::string>{"\x1b[6;3R"}, "DECSED archived a page or moved CPR");
    }

    Parser p(4, 16, 5, mode, EraseHistory::archive_primary);
    const auto send = [&](const std::string& input) {
        for (char ch : input) p.feed(std::string_view(&ch, 1));
    };
    send("\x1b[42mA" + protect + "BC\x1b[0mD\x1b[2\"qEF\x1b[?2K");
    const auto& row = p.screen.visible_lines().front();
    require(row_text(p.screen, 0) == " BCD" && row[0].style.bg == 2 && row[1].style.bg == 2 &&
            row[3].style.protected_text && row[3].style.bg == -1 && !row[4].style.protected_text,
            "protection and rendition did not vary independently");
    send("\x1b[3GX\x1b[?2J");
    require(row_text(p.screen, 0) == " B D", "overwrite left previous protection in place");
    send("\x1b[H\x1b[2KA" + protect + "\xe4\xb8\xad\xcc\x81" + normal + "Z\x1b[3G\x1b[?K\x1b[?1K");
    require(row_text(p.screen, 0) == " \xe4\xb8\xad\xcc\x81" && row[1].width == 2 && !row[2].width &&
            row[2].style.protected_text, "selective erase split a protected wide glyph");
    send("\x1b[H\x1b[2K\xe4\xb8\xad!\x1b[2G\x1b[?K");
    require(row_text(p.screen, 0).empty() && row[0].width == 1 && row[1].width == 1,
            "selective erase left a half glyph");
    for (const bool from_trail : {false, true}) {
        Parser narrow(3, 12, 5, mode);
        narrow.feed("P\xe4\xb8\xadZ");
        narrow.screen.resize_columns_preserving(3);
        narrow.feed(from_trail ? "\x1b[3G\x1b[?K" : "\x1b[2G\x1b[?1K");
        const auto& line = narrow.screen.visible_lines().front();
        require(project_line(line).text == (from_trail ? "P" : "") &&
                line.content_columns == (from_trail ? 1u : 0u),
                "selective erase left a phantom space at a clipped wide boundary");
    }
    Parser solid(3, 4, 5, mode);
    solid.feed(protect + "ABCD");
    const auto version = solid.screen.visible_lines().front().version;
    solid.feed("\x1b[?2K");
    require(solid.screen.visible_lines().front().version == version && row_text(solid.screen, 0) == "ABCD",
            "selective erase invalidated a completely protected row");
    send("\x1b[H" + protect + "XY\x1b[?1049hXY\x1b[?2K");
    require(row_text(p.screen, 0).empty(), "primary protection escaped into alternate");
    send("\x1b[?1049lZ\x1b[?2K");
    require(row_text(p.screen, 0) == "XYZ", "alternate return lost primary protection");
    send("\x1b[\"q\x1b[HABC\x1b[?J\x1b[?2K");
    require(row_text(p.screen, 0).empty(), "omitted DECSCA did not reset protection");
    send(protect + "\x1b" "cTEST\x1b[?2K");
    require(!p.screen.style.protected_text && row_text(p.screen, 0).empty(), "RIS did not reset protection");
    if (mode == ParseMode::recovery) {
        Parser negative(4, 16, 5, mode, EraseHistory::archive_primary);
        negative.feed("old\x1b[2Jlive\x1b[?3J\x1b[?2;0J\x1b[1\"2q\x1b[1;2\"q\x1b[9\"q\x1b[1\"K");
        require(negative.screen.scrollback_lines() == 1 && row_text(negative.screen, 0) == "   live" &&
                !negative.screen.style.protected_text && negative.diagnostics().ignored_sequences == 6,
                "malformed protection or erase changed the page");
    }
}

void check_edit_mark_attachment(termforge::ParseMode mode) {
    const std::string acute = "\xcc\x81";
    const std::string cedilla = "\xcc\xa7";
    const std::string wide = "\xe7\x95\x8c";
    std::string full;
    for (size_t i = 0; i < 4096; ++i) full += acute;
    for (const auto edit : {"\x1b[K", "\x1b[1X", "\x1b[1P", "\x1b[1@"}) {
        for (const auto& base : {std::string("e"), std::string(" "), wide}) {
            const int columns = base == wide ? 2 : 1;
            termforge::Parser p(2, 12, 4, mode);
            p.feed(base + edit + acute + "X\x1b[6n");
            const auto& line = p.screen.visible_lines()[0];
            require(line[0].text == base + acute && line[0].marks == 1 &&
                    line[columns].text == "X" && p.diagnostics().replaced_scalars == 0,
                    "a horizontal edit lost the surviving base of a mark");
            require(p.take_replies() == std::vector<std::string>{"\x1b[1;" + std::to_string(columns + 2) + "R"},
                    "a mark on the preceding base advanced the cursor");
            p.feed("\x1b[2J\x1b[H" + base + full + edit + cedilla + "X\x1b[6n");
            const auto& saturated = p.screen.visible_lines()[0];
            require(saturated[0].text == base + full && saturated[columns].grapheme_fragment &&
                    saturated[columns].text == cedilla && saturated[columns + 1].text == "X" &&
                    p.grapheme_overflows() == 1 && p.diagnostics().replaced_scalars == 0,
                    "a mark after editing a full base lost its source or continuation");
            require(p.take_replies() == std::vector<std::string>{"\x1b[1;" + std::to_string(columns + 3) + "R"},
                    "a continuation after editing used the wrong column");
        }
        {
            termforge::Parser p(2, 12, 4, mode);
            p.feed(std::string("\x1b[H") + edit);
            bool rejected = false;
            try { p.feed(acute); }
            catch (const termforge::InputError&) { rejected = true; }
            require(rejected == (mode == termforge::ParseMode::strict),
                    "an edit without a surviving predecessor did not keep the orphan policy");
        }
        {
            termforge::Parser p(2, 12, 4, mode);
            p.feed(wide + "\x1b[1;2H" + edit + acute + "X\x1b[6n");
            const auto& line = p.screen.visible_lines()[0];
            require(line[0].text == " " + acute && line[0].width == 1 && line[0].marks == 1 &&
                    line[1].text == "X" && p.diagnostics().replaced_scalars == 0 &&
                    p.take_replies() == std::vector<std::string>{"\x1b[1;3R"},
                    "a mark after a wide-tail edit missed the preceding blank");
        }
    }
    for (const auto edit : {"\x1b[1K", "\x1b[2K"}) {
        termforge::Parser p(2, 12, 4, mode);
        p.feed(std::string("e") + edit + acute + "X\x1b[6n");
        const auto& cells = p.screen.visible_lines()[0];
        require(cells[0].text == " " + acute && cells[0].marks == 1 && cells[1].text == "X" &&
                p.diagnostics().replaced_scalars == 0 &&
                p.take_replies() == std::vector<std::string>{"\x1b[1;3R"},
                "a mark after EL1/EL2 did not attach to the erased blank");
    }
}

void check_vertical_mark_attachment(termforge::ParseMode mode) {
    using namespace termforge;
    const std::string acute = "\xcc\x81", wide = "\xe7\x95\x8c";
    for (const auto& base : {std::string(" "), std::string("f"), wide}) {
        Parser p(3, 12, 4, mode);
        const bool two = base == wide;
        p.feed("\x1b[2;1H" + base + "\x1b[H" + (two ? "ed" : "e") + "\n");
        p.feed(acute + "X\x1b[6n");
        require(row_text(p.screen, 0) == (two ? "ed" : "e") &&
                row_text(p.screen, 1) == base + acute + "X" &&
                p.take_replies() == std::vector<std::string>{two ? "\x1b[2;4R" : "\x1b[2;3R"},
                "LF did not resolve the base on the destination row");
    }
    for (const bool region : {false, true}) {
        Parser p(4, 12, 4, mode);
        p.feed(region ? "\x1b[2;3r\x1b[3;1He\n" : "\x1b[4;1He\n");
        p.feed(acute + "X\x1b[6n");
        const int row = region ? 2 : 3;
        require(row_text(p.screen, row - 1) == "e" && row_text(p.screen, row) == " " + acute + "X" &&
                p.take_replies() == std::vector<std::string>{region ? "\x1b[3;3R" : "\x1b[4;3R"},
                "LF reused a stale base after scrolling");
    }
    for (const auto edit : {"\x1b[L", "\x1b[1L", "\x1b[M", "\x1b[1M"}) {
        Parser p(3, 12, 4, mode);
        p.feed(std::string("\x1b[2;1Hfred\x1b[He") + edit + "\x1b[6n");
        require(p.take_replies() == std::vector<std::string>{"\x1b[1;1R"}, "IL/DL did not return to column one");
        if (mode == ParseMode::strict) continue;
        p.feed(acute + "X\x1b[6n");
        const bool insert = std::string_view(edit).back() == 'L';
        require(row_text(p.screen, 0) == acute + (insert ? "X" : "Xed") &&
                row_text(p.screen, 1) == (insert ? "e" : "") && p.diagnostics().replaced_scalars == 0 &&
                p.take_replies() == std::vector<std::string>{"\x1b[1;3R"},
                "IL/DL did not use the isolated mark policy at the new column");
    }
}

void check_isolated_nonspacing_marks() {
    using namespace termforge;
    const std::string acute = "\xcc\x81";
    for (const auto& mark : {std::string("\xcc\x80"), acute, std::string("\xcc\xa7")}) {
        Parser p(2, 8, 4, ParseMode::recovery);
        p.feed(mark + mark + "X\x1b[6n");
        const auto& cells = p.screen.visible_lines()[0];
        require(cells[0].text == mark + mark && cells[0].grapheme_fragment &&
                cells[0].width == 1 && cells[0].marks == 2 && cells[1].text == "X" &&
                p.grapheme_overflows() == 0 && p.diagnostics().replaced_scalars == 0 &&
                p.take_replies() == std::vector<std::string>{"\x1b[1;3R"},
                "an isolated visible mark lost its exact scalar or physical column");
        p.feed("\b\bY");
        require(row_text(p.screen, 0) == "YX", "backspace overwrote more than the isolated mark cell");
    }
    for (const auto cp : {0x034f, 0x17b4, 0x180b, 0x180f, 0xfe0f, 0xe0100, 0x200d})
        require(!supports_isolated_nonspacing_mark(cp), "a default-ignorable scalar received a presentation base");
    Parser bounded(2, 8, 4, ParseMode::recovery);
    std::string full;
    for (int i = 0; i < 4096; ++i) full += acute;
    bounded.feed(full + "\xcc\xa7X\x1b[6n");
    const auto& row = bounded.screen.visible_lines()[0];
    require(row[0].text == full && row[0].marks == 4096 && row[1].text == "\xcc\xa7" &&
            row[1].grapheme_fragment && row[2].text == "X" && bounded.grapheme_overflows() == 1 &&
            bounded.take_replies() == std::vector<std::string>{"\x1b[1;4R"},
            "an isolated mark did not retain its row budget and lossless overflow");
}

// The last nine columns contain the edit in the 2026-12-02 wide-character-edits fixture.
// Check the document bytes and both halves of each surviving wide cell.
void check_wide_move(termforge::ParseMode mode, int row_number, size_t marks,
                     const std::string& before, const std::string& after,
                     const std::string& edit, int edit_column,
                     const std::string& moved_before, const std::string& moved_after) {
    termforge::Parser parser(25, 91, 4, mode);
    const auto row = std::to_string(row_number);
    const auto prefix = "TF" + std::string(row_number < 10 ? "0" : "") + row + "|" + std::string(77, '.');
    std::string wide = "\xe7\x95\x8c";
    for (size_t i = 0; i < marks; ++i) wide += "\xcc\x81";
    parser.feed("\x1b[" + row + ";1H" + prefix + before + wide + after + "\x1b[6n");
    (void)parser.take_replies(); // The original right-edge CPR is observed separately.
    parser.feed("\x1b[" + row + ";" + std::to_string(edit_column) + "H" + edit + "\x1b[6n");
    require(parser.take_replies() == std::vector<std::string>{"\x1b[" + row + ";" + std::to_string(edit_column) + "R"},
            "editing a wide cell changed the addressed cursor");

    const auto line = static_cast<size_t>(row_number - 1);
    const auto lead = prefix.size() + moved_before.size();
    const auto& cells = parser.screen.visible_lines()[line];
    require(cells[lead].text == wide && cells[lead].marks == marks && cells[lead].width == 2 &&
            cells[lead + 1].width == 0 && cells[lead + 1].text.empty(),
            "a fully shifted wide cell lost its text or its trailing cell");
    const termforge::TextDocument document(parser.screen);
    require(document.line(line).projection.text == prefix + moved_before + wide + moved_after,
            "a shifted wide cell changed adjacent text or its source order");
    termforge::TextSelection selection;
    require(selection.set(document, {*document.position(line, lead), *document.position(line, lead + 2)}),
            "shifted wide cell could not be selected");
    const auto copy = selection.copy(document, wide.size());
    require(copy.status == termforge::SelectionCopyStatus::ok && copy.text == wide,
            "copying the shifted cell changed its UTF-8");
    termforge::HistoryViewport viewport;
    const auto page = viewport.project(parser.screen, 91, 1, {line, 0}, line + 1);
    require(page.snapshot.lines.size() == 1 && page.snapshot.lines[0][lead].text == wide &&
            page.snapshot.lines[0][lead + 1].width == 0,
            "history projection lost the shifted wide pair");
}

void check_insert_clips_wide(termforge::ParseMode mode, int row_number, size_t marks,
                             int cursor, const std::string& command, const std::string& expected_tail,
                             bool query_setup = true) {
    termforge::Parser parser(25, 91, 4, mode);
    const auto row = std::to_string(row_number);
    const auto prefix = "TF" + row + "|" + std::string(77, '.');
    std::string body = "ABCDEFG\xe7\x95\x8c";
    for (size_t i = 0; i < marks; ++i) body += "\xcc\x81";
    parser.feed("\x1b[" + row + ";1H" + prefix + body);
    if (query_setup) { parser.feed("\x1b[6n"); (void)parser.take_replies(); }
    const auto at = row + ";" + std::to_string(cursor);
    parser.feed("\x1b[" + at + "H\x1b[" + command + "\x1b[6n");
    require(parser.take_replies() == std::vector<std::string>{"\x1b[" + at + "R"},
            "ICH changed the addressed cursor at the right edge");

    const auto line = static_cast<size_t>(row_number - 1);
    const auto expected = prefix + expected_tail;
    const termforge::TextDocument document(parser.screen);
    const auto projected = document.line(line).projection;
    require(projected.text == expected && projected.spans.size() == expected.size(),
            "ICH lost inserted spaces or retained a truncated wide cell");
    termforge::TextSelection selection;
    require(selection.set(document, {*document.position(line, prefix.size()), *document.position(line, 91)}),
            "ICH right-edge range could not be selected");
    const auto copy = selection.copy(document, expected_tail.size());
    require(copy.status == termforge::SelectionCopyStatus::ok && copy.text == expected_tail,
            "copying the right edge changed the original trailing space count");
    termforge::HistoryViewport viewport;
    const auto page = viewport.project(parser.screen, 91, 1, {line, 0}, line + 1);
    const auto boundary = page.snapshot.mapping.hit(document, 0, 91, termforge::ViewAffinity::trailing,
                                                   viewport.layout_revision());
    require(boundary == document.position(line, expected.size()),
            "history projection mapped unused right-edge padding as source text");
    for (const auto& cell : page.snapshot.lines.at(0))
        require(cell.width == 1 && !cell.marks && !cell.clipped, "ICH left a partial wide cell at the margin");
}

void fully_shifted_wide_cells() {
    for (const auto mode : {termforge::ParseMode::strict, termforge::ParseMode::recovery}) {
        int index = 0;
        for (const size_t marks : {0, 17, 4096}) {
            check_wide_move(mode, 3 + index, marks, "A", "Z", "\x1b[@", 84, "A ", "Z");
            check_wide_move(mode, 6 + index, marks, "A", "Z", "\x1b[P", 83, "", "Z");
            ++index;
        }
        check_wide_move(mode, 17, 17, "ABCDEFG", "", "\x1b[P", 83, "BCDEFG", "");
        check_wide_move(mode, 13, 17, "ABCDEF", "Z", "\x1b[@", 83, " ABCDEF", "");
        check_wide_move(mode, 3, 0, "ABCDEFG", "", "\x1b[2P", 83, "CDEFG", "");
        check_wide_move(mode, 4, 17, "ABCDEFG", "", "\x1b[2P", 83, "CDEFG", "");
        check_wide_move(mode, 9, 0, "A", "Z", "\x1b[@", 85, "A ", "Z");
        check_insert_clips_wide(mode, 14, 17, 83, "@", " ABCDEFG");
        check_insert_clips_wide(mode, 15, 0, 83, "2@", "  ABCDEFG");
        check_insert_clips_wide(mode, 16, 0, 91, "@", "ABCDEFG ");
        // Supplemental WindTerm rows use an explicit parameter and only the
        // post-edit DSR. The cursor on the last column can insert one blank.
        int row = 17;
        for (const int at : {90, 91}) {
            for (const int count : {1, 2, 9, 99}) {
                const auto tail = at == 90 && count > 1 ? "ABCDEFG  " : "ABCDEFG ";
                check_insert_clips_wide(mode, row++, 0, at, std::to_string(count) + "@", tail, false);
            }
        }
    }
}
}  // namespace

int main() {
    try {
    using termforge::Parser;
    fully_shifted_wide_cells();
    Parser parser(3, 10, 10, termforge::ParseMode::recovery);
    parser.feed("abcdef");
    require(row_text(parser.screen, 0) == "abcdef", "baseline text mismatch");

    // ICH 2 at column 3 (0-based 2) shifts the tail right and blanks the hole.
    parser.feed("\x1b[1;3H");
    parser.feed("\x1b[2@");
    require(row_text(parser.screen, 0) == "ab  cdef", "ICH did not open a gap");
    require(parser.screen.column == 2, "ICH moved the cursor");

    // DCH 3 from the same column deletes the gap and the following cell.
    parser.feed("\x1b[3P");
    require(row_text(parser.screen, 0) == "abdef", "DCH did not close the gap");

    // The count defaults to one when omitted.
    parser.feed("\x1b[1;1H");
    parser.feed("\x1b[@");
    require(row_text(parser.screen, 0) == " abdef", "default ICH count mismatch");
    parser.feed("\x1b[P");
    require(row_text(parser.screen, 0) == "abdef", "default DCH count mismatch");

    // Inserting past the right edge only shifts what fits.
    parser.feed("\x1b[1;1H");
    parser.feed("\x1b[99@");
    require(row_text(parser.screen, 0).empty(), "over-wide ICH should clear the row");

    // IL opens blank rows at the cursor and lets the bottom rows fall off.
    Parser lines(4, 10, 10, termforge::ParseMode::recovery);
    lines.feed("a\r\nb\r\nc\r\nd");
    lines.feed("\x1b[1;1H");
    lines.feed("\x1b[2L");
    require(row_text(lines.screen, 0).empty() && row_text(lines.screen, 1).empty() &&
            row_text(lines.screen, 2) == "a" && row_text(lines.screen, 3) == "b",
            "IL did not open blank rows");
    require(lines.screen.row == 0 && lines.screen.column == 0, "IL moved the cursor");

    // DL closes rows from the cursor and appends blanks at the bottom.
    lines.feed("\x1b[M");
    require(row_text(lines.screen, 0).empty() && row_text(lines.screen, 1) == "a" &&
            row_text(lines.screen, 2) == "b" && row_text(lines.screen, 3).empty(),
            "DL did not close a row");

    // A count past the bottom only removes what remains.
    lines.feed("\x1b[99L");
    require(row_text(lines.screen, 0).empty() && row_text(lines.screen, 1).empty() &&
            row_text(lines.screen, 2).empty() && row_text(lines.screen, 3).empty(),
            "over-large IL should clear the screen");
    // DECSTBM: rows 2..3 (1-based) scroll on their own; other rows stay put.
    Parser region(4, 10, 10, termforge::ParseMode::recovery);
    region.feed("a\r\nb\r\nc\r\nd");
    region.feed("\x1b[2;3r");
    require(region.screen.row == 0 && region.screen.column == 0, "DECSTBM did not home the cursor");
    // Two feeds only walk to the bottom margin; the third scrolls the region.
    region.feed("\n\n\n");
    require(row_text(region.screen, 0) == "a" && row_text(region.screen, 1) == "c" &&
            row_text(region.screen, 2).empty() && row_text(region.screen, 3) == "d",
            "region scroll changed rows outside the margins");
    require(region.screen.row == 2, "region scroll moved the cursor past the margin");

    // IL/DL respect the margins: rows outside the region never move.
    Parser margin(4, 10, 10, termforge::ParseMode::recovery);
    margin.feed("a\r\nb\r\nc\r\nd");
    margin.feed("\x1b[2;3r");
    margin.feed("\x1b[2;1H");
    margin.feed("\x1b[L");
    require(row_text(margin.screen, 0) == "a" && row_text(margin.screen, 1).empty() &&
            row_text(margin.screen, 2) == "b" && row_text(margin.screen, 3) == "d",
            "IL ignored the scroll margins");
    margin.feed("\x1b[M");
    require(row_text(margin.screen, 0) == "a" && row_text(margin.screen, 1) == "b" &&
            row_text(margin.screen, 2).empty() && row_text(margin.screen, 3) == "d",
            "DL ignored the scroll margins");

    // Alternate entry starts with full-height margins. Returning restores the primary region.
    {
        Parser buffers(4, 10, 10, termforge::ParseMode::recovery);
        buffers.feed("\x1b[2;3r");
        require(buffers.screen.region_top() == 1 && buffers.screen.region_bottom() == 2,
                "primary region was not set");
        buffers.feed("\x1b[?1049h");
        require(buffers.screen.region_top() == 0 && buffers.screen.region_bottom() == 3,
                "alternate buffer inherited the primary region");
        buffers.feed("\x1b[1;2r");
        require(buffers.screen.region_top() == 0 && buffers.screen.region_bottom() == 1,
                "alternate region was not set");
        buffers.feed("\x1b[?1049l");
        require(buffers.screen.region_top() == 1 && buffers.screen.region_bottom() == 2,
                "primary region was lost across the switch");
    }
    // A resize drops the margins: scrolling afterwards reaches history again.
    {
        Parser resized(4, 10, 10, termforge::ParseMode::recovery);
        resized.feed("a\r\nb\r\nc\r\nd");
        resized.feed("\x1b[2;3r");
        require(resized.screen.region_bottom() == 2, "test setup lost the region");
        resized.screen.resize(4, 12);
        require(resized.screen.region_bottom() == 3, "resize kept the stale region bottom");
        resized.feed("\x1b[4;1H");
        resized.feed("\n");
        require(resized.screen.scrollback_lines() > 0,
                "full-screen scrolling after resize did not reach history");
    }
    // ED3 empties the scrollback without touching the visible rows.
    {
        Parser scrollback(2, 6, 10, termforge::ParseMode::recovery);
        scrollback.feed("a\r\nb\r\nc");
        require(scrollback.screen.scrollback_lines() > 0, "no scrollback was produced");
        scrollback.feed("\x1b[3J");
        require(scrollback.screen.scrollback_lines() == 0, "ED3 left scrollback behind");
        require(row_text(scrollback.screen, 0) == "b" && row_text(scrollback.screen, 1) == "c",
                "ED3 changed the visible screen");
    }
    // RIS returns attributes, cursor and modes to their start state.
    {
        Parser reset(2, 6, 10, termforge::ParseMode::recovery);
        reset.feed("\x1b[31;1mX\x1b[?25l\x1b[?1h");
        require(!reset.screen.visible_lines()[0][0].style.plain(), "test setup lost the style");
        reset.feed("\x1b" "c");
        require(reset.screen.row == 0 && reset.screen.column == 0, "RIS did not home the cursor");
        require(reset.cursor_visible() && !reset.application_cursor_keys(), "RIS did not reset the modes");
        require(row_text(reset.screen, 0).empty(), "RIS did not clear the screen");
        for (const auto& line : reset.screen.visible_lines()) for (const auto& cell : line)
            require(cell.style.plain(), "RIS blank inherited the pre-reset pen");
        reset.feed("Y");
        require(reset.screen.visible_lines()[0][0].style.plain() &&
                reset.screen.visible_lines()[0][0].style.fg == -1, "RIS did not reset attributes");
    }
    {
        Parser reset(2, 6, 10, termforge::ParseMode::strict);
        reset.feed("\x1b[33;44mX\x1b[?1049h\x1b[4mA\x1b" "c\x1b[2;1HY");
        require(reset.screen.visible_lines()[0][0].style.bg == 4 &&
                reset.screen.visible_lines()[1][0].style.plain(),
                "alternate RIS must keep old primary cells and reset the pen for new writes");
    }
    // Editing cells cancels a pending delayed wrap, so the next glyph stays on
    // the current row instead of starting a new one.
    {
        Parser wrap(2, 5, 10, termforge::ParseMode::recovery);
        wrap.feed("abcde");
        require(wrap.screen.wrap_pending, "test setup did not arm the delayed wrap");
        wrap.feed("\x1b[P");
        require(!wrap.screen.wrap_pending, "DCH left the delayed wrap armed");
        wrap.feed("Z");
        require(row_text(wrap.screen, 0) == "abcdZ" && row_text(wrap.screen, 1).empty(),
                "text after a cancelled wrap did not stay on the row");

        Parser insert(2, 5, 10, termforge::ParseMode::recovery);
        insert.feed("abcde");
        require(insert.screen.wrap_pending, "test setup did not arm the delayed wrap");
        insert.feed("\x1b[@");
        require(!insert.screen.wrap_pending, "ICH left the delayed wrap armed");
        insert.feed("Q");
        require(row_text(insert.screen, 0) == "abcdQ" && row_text(insert.screen, 1).empty(),
                "text after a cancelled ICH wrap did not stay on the row");
    }
    // The 175-byte margin source from experiments/shell/margin_checks.py, with
    // its lone line feeds translated to CRLF the way a console does on output.
    // The core must land on the "required" screen, not the ConPTY "observed" one.
    {
        Parser margin(24, 80, 100, termforge::ParseMode::recovery);
        margin.feed("\x1b[2J\x1b[HTOP_FIXED\r\nREGION_A\r\nREGION_B\r\nBOTTOM_FIXED\r\n\x1b[2;3r");
        margin.feed("\x1b[?1049hALT_OUTSIDE\r\n\x1b[4;1HALT_A\r\nALT_B\x1b[4;5r\x1b[5;1H\r\nALT_C\r\nALT_D");
        margin.feed("\x1b[?1049l");
        margin.feed("\x1b[3;1H\r\nREGION_C\r\nREGION_D\x1b[6;1HTF_MARGIN_DONE\r\n");
        const std::string expected[] = {"TOP_FIXED", "REGION_C", "REGION_D", "BOTTOM_FIXED", "",
                                         "TF_MARGIN_DONE"};
        for (int index = 0; index < 6; ++index)
            require(row_text(margin.screen, index) == expected[index],
                    "margin source produced the ConPTY-observed screen");
        require(margin.screen.row == 6 && margin.screen.column == 0,
                "margin source cursor mismatch");
    }
    // SGR 2 sets faint and SGR 22 clears bold and faint together.
    {
        Parser intensity(2, 10, 10, termforge::ParseMode::recovery);
        intensity.feed("\x1b[1;2mA\x1b[22mB");
        require(intensity.screen.visible_lines()[0][0].style.bold &&
                intensity.screen.visible_lines()[0][0].style.dim, "SGR 1;2 was not applied");
        const auto& normal = intensity.screen.visible_lines()[0][1].style;
        require(!normal.bold && !normal.dim, "SGR 22 did not clear bold and faint together");
    }
    // SGR 53/55 toggle an overline without touching the other decorations.
    {
        Parser over(2, 10, 10, termforge::ParseMode::recovery);
        over.feed("\x1b[53;4mA\x1b[55mB");
        require(over.screen.visible_lines()[0][0].style.overline &&
                over.screen.visible_lines()[0][0].style.underline, "SGR 53;4 was not applied");
        const auto& cleared = over.screen.visible_lines()[0][1].style;
        require(!cleared.overline && cleared.underline, "SGR 55 did not clear only the overline");
    }
    // SGR 8/28 hide and reveal without discarding the cell text.
    {
        Parser hidden(2, 10, 10, termforge::ParseMode::recovery);
        hidden.feed("\x1b[8mAB\x1b[28mC");
        const auto& line = hidden.screen.visible_lines()[0];
        require(line[0].style.hidden && line[1].style.hidden, "SGR 8 was not applied");
        require(!line[2].style.hidden, "SGR 28 did not clear hidden");
        require(line[0].text == "A", "hidden text was discarded from the model");
    }
    // SGR 9/29 toggle strikethrough without touching the other attributes.
    {
        Parser strike(2, 10, 10, termforge::ParseMode::recovery);
        strike.feed("\x1b[9mA\x1b[29mB");
        require(strike.screen.visible_lines()[0][0].style.strikethrough, "SGR 9 was not applied");
        require(!strike.screen.visible_lines()[0][1].style.strikethrough, "SGR 29 did not clear strikethrough");
        std::ostringstream json; strike.screen.visible_lines()[0][1].style.json(json);
        require(json.str() == "{\"fg\":-1,\"bg\":-1,\"bold\":false}",
                "cleared strikethrough leaked into the style JSON");
    }
    // SGR 4/24 and 7/27 toggle underline and reverse independently.
    {
        Parser attrs(2, 10, 10, termforge::ParseMode::recovery);
        attrs.feed("\x1b[4;7mA");
        const auto& first = attrs.screen.visible_lines()[0][0].style;
        require(first.underline && first.reverse, "SGR 4;7 was not applied");
        attrs.feed("\x1b[24mB");
        const auto& second = attrs.screen.visible_lines()[0][1].style;
        require(!second.underline && second.reverse, "SGR 24 did not clear underline alone");
        attrs.feed("\x1b[27mC");
        require(attrs.screen.visible_lines()[0][2].style.plain(), "SGR 27 did not clear reverse");
        // The JSON keeps the old shape while nothing extra is set.
        std::ostringstream plain_json; attrs.screen.visible_lines()[0][2].style.json(plain_json);
        require(plain_json.str() == "{\"fg\":-1,\"bg\":-1,\"bold\":false}",
                "default style JSON shape changed");
    }
    check_isolated_nonspacing_marks();
    check_selective_erase(termforge::ParseMode::strict);
    check_selective_erase(termforge::ParseMode::recovery);
    check_edit_mark_attachment(termforge::ParseMode::strict);
    check_edit_mark_attachment(termforge::ParseMode::recovery);
    check_vertical_mark_attachment(termforge::ParseMode::strict);
    check_vertical_mark_attachment(termforge::ParseMode::recovery);
    std::puts("edit csi contracts passed");
    return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "edit csi contract failed: %s\n", error.what());
        return 1;
    }
}
