// Hand-authored content/identity/viewport expectations; not a second parser.
#include "terminal.hpp"
#include "history_view.hpp"
#include "text_projection.hpp"
#include <iostream>
#include <limits>
#include <sstream>
#include <set>
using namespace termforge;
static void check(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }
static std::string text(const Line& line) { return project_line(line).text; }
static std::string metadata(const Screen& screen) {
    std::ostringstream out; screen.json(out);
    for (size_t i = 0; i < screen.retained_size(); ++i) {
        const auto& line = screen.retained_line(i);
        out << '/' << line.id << ':' << line.version << ':' << static_cast<int>(line.ending)
            << ':' << line.next_id << ':' << line.wrap_columns << ':' << line.cropped;
        for (const auto& cell : line) out << cell.written;
    }
    return out.str();
}
static void identity_and_versions() {
    Parser p(2, 6, 2);
    const auto first = p.screen.visible_lines()[0].id, second = p.screen.visible_lines()[1].id;
    check(first != 0 && second > first, "initial identities");
    auto version = p.screen.visible_lines()[0].version;
    p.feed("abc"); check(p.screen.visible_lines()[0].version > version, "writes update version");
    version = p.screen.visible_lines()[0].version;
    p.feed("\rX"); check(text(p.screen.visible_lines()[0]) == "Xbc" && p.screen.visible_lines()[0].version > version,
                           "CR overwrite invalidates old text without replacing row identity");
    check(p.screen.visible_lines()[0].id == first, "overwrite preserves identity");
    version = p.screen.visible_lines()[0].version;
    p.feed("\x1b[K"); check(text(p.screen.visible_lines()[0]) == "X" && p.screen.visible_lines()[0].version > version,
                           "erase updates text version");
    p.feed("e"); version = p.screen.visible_lines()[0].version;
    p.feed("\xcc\x81"); check(p.screen.visible_lines()[0].version > version, "combining mark updates base row");
    p.feed("\r\nB\r\nC");
    check(p.screen.history_lines()[0].id == first && p.screen.visible_lines()[0].id == second,
          "scroll keeps existing row identities");
    const auto moved_version = p.screen.history_lines()[0].version;
    p.feed("\r\nD");
    check(p.screen.history_lines()[0].version == moved_version, "move into history never edits content");
    p.feed("\r\nE");
    check(p.screen.find_line(first) == nullptr && p.screen.history_lines()[0].id == second,
          "evicted ids are absent and not recycled");
    const auto last = p.screen.visible_lines().back().id;
    p.screen.move(0, 0); p.screen.resize(1, 6); p.screen.resize(3, 6);
    check(p.screen.visible_lines()[1].id > last && p.screen.visible_lines()[2].id > p.screen.visible_lines()[1].id,
          "bottom-row clipping and growth never reuse identities");
}
static void endings_and_projection() {
    Parser full(2, 4, 2); full.feed("abcd");
    check(full.screen.wrap_pending && full.screen.visible_lines()[0].ending == LineEnding::none,
          "full row with delayed wrap is not a soft line ending");
    full.feed("\r\n");
    check(full.screen.visible_lines()[0].ending == LineEnding::hard_break && !continues_into(full.screen.visible_lines()[0], full.screen.visible_lines()[1]),
          "explicit CRLF after full row is hard newline");
    Parser soft(3, 4, 2); soft.feed("abcdE");
    check(continues_into(soft.screen.visible_lines()[0], soft.screen.visible_lines()[1]) && soft.screen.visible_lines()[0].wrap_columns == 4,
          "actual delayed wrap records successor and used cells");
    check(text(soft.screen.visible_lines()[0]) + text(soft.screen.visible_lines()[1]) == "abcdE", "soft row projection");
    Parser wide(2, 4, 2); wide.feed("abc\xe4\xb8\xad" "e\xcc\x81 ");
    check(wide.screen.visible_lines()[0].ending == LineEnding::soft_wrap && wide.screen.visible_lines()[0].wrap_columns == 3,
          "wide scalar wraps before unused final cell");
    auto projected = project_line(wide.screen.visible_lines()[1]);
    check(text(wide.screen.visible_lines()[0]) == "abc" && projected.text == "\xe4\xb8\xad" "e\xcc\x81 ",
          "explicit trailing spaces survive while wide-wrap gap is omitted");
    check(projected.spans.size() == 3 && projected.spans[0].column_begin == 0 && projected.spans[0].column_end == 2 &&
          projected.spans[0].byte_end == 3 && projected.spans[1].byte_begin == 3 && projected.spans[1].byte_end == 6,
          "UTF8 offsets map wide and combining text to whole cells");
    Parser erased(2, 4); erased.feed("abcdE\x1b[1;1H\x1b[2K");
    check(erased.screen.visible_lines()[0].ending == LineEnding::none && text(erased.screen.visible_lines()[0]).empty(),
          "erasing row end invalidates continuation");
    const auto identity = soft.screen.visible_lines()[0].id, version = soft.screen.visible_lines()[0].version;
    soft.screen.resize(3, 3);
    check(soft.screen.visible_lines()[0].cropped && soft.screen.visible_lines()[0].id == identity && soft.screen.visible_lines()[0].version > version &&
          !continues_into(soft.screen.visible_lines()[0], soft.screen.visible_lines()[1]), "resize clipping explicitly breaks logical continuity");
    soft.screen.resize(3, 8);
    check(text(soft.screen.visible_lines()[0]) == "abc" && soft.screen.visible_lines()[0].cropped, "growth cannot restore cropped bytes");
    Line unrelated = soft.screen.visible_lines()[1]; unrelated.id += 1000;
    check(!continues_into(soft.screen.visible_lines()[0], unrelated), "continuation requires exact successor");
}
static void overwritten_wrap_gap() {
    Parser p(2, 4, 2);
    p.feed("abc\xe4\xb8\xad");
    const auto identity = p.screen.visible_lines()[0].id, version = p.screen.visible_lines()[0].version;
    p.feed("\x1b[1;4HX");
    check(text(p.screen.visible_lines()[0]) == "abcX" && text(p.screen.visible_lines()[1]) == "\xe4\xb8\xad",
          "writing the former wide-wrap gap must remain visible in text projection");
    check(p.screen.visible_lines()[0].id == identity && p.screen.visible_lines()[0].version > version &&
          continues_into(p.screen.visible_lines()[0], p.screen.visible_lines()[1]),
          "cursor-addressed edits change content without inventing or removing a wrap event");
    const auto projected = project_line(p.screen.visible_lines()[0]);
    check(projected.spans.size() == 4 && projected.spans[3].column_begin == 3 &&
          projected.spans[3].column_end == 4 && projected.spans[3].byte_begin == 3 &&
          projected.spans[3].byte_end == 4, "rewritten gap retains its byte-to-cell mapping");
}
static void wrap_projection_across_chunks() {
    struct Case {
        const char* input;
        const char* first;
        const char* untrimmed;
        bool continues;
    };
    // Literal expectations include spaces that are visible or explicitly
    // written. They do not reuse another parser/projection as an oracle.
    const Case cases[] = {
        {"abc\xe4\xb8\xad", "abc", "abc", true},
        {"abc\xe4\xb8\xad\x1b[1;4HX", "abcX", "abcX", true},
        {"abc\xe4\xb8\xad\x1b[1;4H ", "abc ", "abc ", true},
        {"abc\xe4\xb8\xad\x1b[1;3H\xe7\x95\x8c\xcc\x81",
         "ab\xe7\x95\x8c\xcc\x81", "ab\xe7\x95\x8c\xcc\x81", true},
        {"abcd\x1b[1;4H\xe4\xb8\xad", "abcd", "abcd", true},
        {"abc\xe4\xb8\xad\x1b[1;4HX\x1b[1;2H\x1b[1K", "  cX", "  cX", true},
        {"abc\xe4\xb8\xad\x1b[1;4HX\x1b[1;4H\x1b[K", "abc", "abc ", false},
        {"abc\xe4\xb8\xad\x1b[1;4HX\x1b[2K", "", "    ", false},
        {"abc\xe4\xb8\xad\x1b[1;4HX\r\n", "abcX", "abcX", false},
    };
    for (const auto& item : cases) for (const auto mode : {ParseMode::strict, ParseMode::recovery}) {
        const std::string_view input(item.input);
        for (size_t chunk = 1; chunk <= input.size(); ++chunk) {
            Parser p(2, 4, 2, mode);
            for (size_t i = 0; i < input.size(); i += chunk) p.feed(input.substr(i, chunk));
            p.finish();
            check(text(p.screen.visible_lines()[0]) == item.first &&
                  project_line(p.screen.visible_lines()[0], false).text == item.untrimmed &&
                  text(p.screen.visible_lines()[1]) == "\xe4\xb8\xad",
                  "wrap/edit/erase projection differs from literal text across input chunks");
            check(continues_into(p.screen.visible_lines()[0], p.screen.visible_lines()[1]) == item.continues,
                  "partial erase preserves continuation; end erase or explicit LF removes it");
        }
    }
}
static void resized_wrap_projection() {
    Parser grown(2, 4, 2); grown.feed("abc\xe4\xb8\xad");
    const auto before = metadata(grown.screen);
    grown.screen.resize(2, 4);
    check(metadata(grown.screen) == before, "no-op resize preserves wrap metadata");
    grown.screen.resize(2, 7);
    check(project_line(grown.screen.visible_lines()[0], false).text == "abc" &&
          continues_into(grown.screen.visible_lines()[0], grown.screen.visible_lines()[1]),
          "growth adds padding without changing the observed wrap boundary");
    grown.feed("\x1b[1;7HZ");
    check(text(grown.screen.visible_lines()[0]) == "abc   Z" && text(grown.screen.visible_lines()[1]) == "\xe4\xb8\xad" &&
          continues_into(grown.screen.visible_lines()[0], grown.screen.visible_lines()[1]),
          "writing beyond a former row width stays visible without reflow");
    grown.feed("\x1b[1;7H ");
    check(text(grown.screen.visible_lines()[0]) == "abc    ", "explicit spaces in grown columns survive projection");
    grown.feed("\x1b[1;7H\x1b[K");
    check(text(grown.screen.visible_lines()[0]) == "abc" && !continues_into(grown.screen.visible_lines()[0], grown.screen.visible_lines()[1]),
          "erasing the grown row end drops the continuation and unused padding");

    Parser clipped(2, 4, 2); clipped.feed("abc\xe4\xb8\xad\x1b[1;3H\xe7\x95\x8c");
    clipped.screen.resize(2, 3);
    check(text(clipped.screen.visible_lines()[0]) == "ab" && project_line(clipped.screen.visible_lines()[0], false).text == "ab " &&
          !continues_into(clipped.screen.visible_lines()[0], clipped.screen.visible_lines()[1]),
          "physical clipping removes the whole wide glyph and invalidates continuation");
    clipped.screen.resize(2, 6); clipped.feed("\x1b[1;6HY");
    check(text(clipped.screen.visible_lines()[0]) == "ab   Y" && text(clipped.screen.visible_lines()[1]) == "\xe4\xb8\xad" &&
          !continues_into(clipped.screen.visible_lines()[0], clipped.screen.visible_lines()[1]),
          "growth and later writes neither restore cropped text nor infer continuity");

    Parser partial(2, 4, 2); partial.feed("abc\xe4\xb8\xad\x1b[1;");
    partial.screen.resize(2, 6); partial.feed("5H\xe7");
    partial.screen.resize(2, 7); partial.feed("\x95\x8c"); partial.finish();
    const auto projected = project_line(partial.screen.visible_lines()[0]);
    check(projected.text == "abc \xe7\x95\x8c" && projected.spans.size() == 5 &&
          projected.spans.back().column_begin == 4 && projected.spans.back().column_end == 6 &&
          projected.spans.back().byte_begin == 4 && projected.spans.back().byte_end == 7 &&
          continues_into(partial.screen.visible_lines()[0], partial.screen.visible_lines()[1]),
          "resize during partial CSI/UTF8 preserves edited wide text and coordinate spans");
}
static void viewport_content() {
    Parser p(3, 6, 4); HistoryViewport view, hidden;
    for (int i = 0; i < 6; ++i) p.feed("L" + std::to_string(i) + "\r\n");
    auto live = view.snapshot(p.screen);
    check(live.viewport.top == 4 && live.viewport.total == 7 && live.viewport.page == 3 &&
          live.viewport.following && text(live.lines[0]) == "L4" && text(live.lines[1]) == "L5" &&
          text(live.lines[2]).empty() && live.cursor_row == 2, "live snapshot content and scroll range");
    view.scroll_by(p.screen, -2); hidden.scroll_to(p.screen, 3);
    const auto anchor = view.anchor(), hidden_anchor = hidden.anchor();
    auto reading = view.snapshot(p.screen);
    check(text(reading.lines[0]) == "L2" && text(reading.lines[2]) == "L4" && reading.cursor_row == -1,
          "historical viewport has correct lines and no unrelated caret");
    p.feed("L6\r\n");
    reading = view.snapshot(p.screen);
    check(reading.viewport.top == 1 && reading.viewport.anchor == anchor && text(reading.lines[0]) == "L2",
          "new output preserves reading anchor as deque indices shift");
    check(hidden.reconcile(p.screen).anchor == hidden_anchor && text(hidden.snapshot(p.screen).lines[0]) == "L3",
          "hidden session view reconciles from independent saved identity");
    p.feed("L7\r\nL8\r\n");
    reading = view.snapshot(p.screen);
    check(reading.viewport.top == 0 && reading.viewport.anchor != anchor && text(reading.lines[0]) == "L3" &&
          !reading.viewport.following, "evicted reading anchor clamps oldest retained line and stays paused");
    check(text(live.lines[0]) == "L4", "snapshot owns immutable copy across output and eviction");
    auto state = view.scroll_by(p.screen, (std::numeric_limits<int64_t>::max)());
    check(state.following && state.top == state.maximum_top, "scroll down saturates and resumes follow");
    state = view.scroll_by(p.screen, (std::numeric_limits<int64_t>::min)());
    check(!state.following && state.top == 0, "scroll up saturates without signed overflow");
    const auto resize_anchor = state.anchor;
    p.screen.resize(2, 4); reading = view.snapshot(p.screen);
    check(reading.lines.size() == 2 && reading.lines.front().size() == 4 && text(reading.lines[0]) == "L4" &&
          reading.viewport.anchor != resize_anchor, "resize scroll and eviction choose surviving anchor");
    p.screen.resize(5, 9); reading = view.snapshot(p.screen);
    check(reading.lines.size() == 5 && text(reading.lines[0]) == "L4", "row and column growth preserve surviving anchor");
    view.bottom(p.screen); reading = view.snapshot(p.screen);
    check(reading.viewport.following && reading.viewport.top == p.screen.history_lines().size() && reading.cursor_row == p.screen.row,
          "explicit bottom returns live cursor and latest viewport");
    Parser no_history(1, 3, 0); HistoryViewport empty;
    no_history.feed("A\r\nB");
    check(empty.scroll_by(no_history.screen, -100).following && text(empty.snapshot(no_history.screen).lines[0]) == "B",
          "empty history always has valid live page");
}
static void boundaries() {
    const std::string bytes = "ABCDE\xe4\xb8\xad" "e\xcc\x81\rX\x1b[K\r\nrow2\r\nrow3\r\nrow4\r\nlast";
    Parser expected(3, 5, 2); expected.feed(bytes); expected.finish();
    for (size_t chunk = 1; chunk <= bytes.size() + 1; ++chunk) {
        Parser actual(3, 5, 2);
        for (size_t i = 0; i < bytes.size(); i += chunk) actual.feed(std::string_view(bytes).substr(i, chunk));
        actual.finish(); check(metadata(actual.screen) == metadata(expected.screen), "metadata depends on byte chunk boundaries");
    }
    Parser recovery(3, 5, 2, ParseMode::recovery); recovery.feed(bytes); recovery.finish();
    check(metadata(recovery.screen) == metadata(expected.screen), "common subset recovery changes history metadata");
    Parser bounded(2, 12, 7); HistoryViewport view;
    for (int i = 0; i < 5000; ++i) {
        bounded.feed(std::to_string(i) + "\r\n");
        if (i == 5) view.scroll_to(bounded.screen, 0);
        const auto state = view.reconcile(bounded.screen);
        check(bounded.screen.history_lines().size() <= 7 && state.total <= 9 && state.top <= state.maximum_top,
              "bounded retention and viewport range under continuous output");
    }
    std::set<uint64_t> identities;
    for (size_t i = 0; i < bounded.screen.retained_size(); ++i) {
        const auto& line = bounded.screen.retained_line(i);
        check(identities.insert(line.id).second && line.id > 4990, "no identity reuse after sustained eviction");
    }
    check(text(bounded.screen.history_lines().front()) == "4992" && text(bounded.screen.visible_lines().front()) == "4999",
          "independent retained-number oracle");
    const auto before = metadata(bounded.screen);
    bool rejected = false; try { bounded.screen.resize(0, 1); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && before == metadata(bounded.screen), "invalid resize leaves metadata unchanged");
}
static void application_clear() {
    const std::string sparse = "A\x1b[5;4HHello\x1b[11;2HTail\x1b[4;3H";
    const std::string action = sparse + "\x1b[2J\x1b[6nZ\x1b[2JY\x1b[6n";
    Parser whole(25, 91, 100, ParseMode::recovery, EraseHistory::archive_primary);
    whole.feed(action);
    const auto& screen = whole.screen;
    const auto& saved = screen.history_lines();
    check(saved.size() == 15 && text(saved.front()) == "A" && text(saved[4]) == "   Hello" &&
          text(saved[10]) == " Tail" && text(saved[14]) == "  Z" &&
          text(screen.visible_lines()[3]) == "   Y" && screen.discarded == 0,
          "ED2 lost text below the cursor or changed the caret");
    const auto replies = whole.take_replies();
    check(replies == std::vector<std::string>{"\x1b[4;3R", "\x1b[4;5R"}, "ED2 changed CPR");
    const auto expected = metadata(screen);
    for (size_t i = 0; i <= action.size(); ++i) {
        Parser p(25, 91, 100, ParseMode::recovery, EraseHistory::archive_primary);
        p.feed(action.substr(0, i));
        p.feed(action.substr(i));
        check(metadata(p.screen) == expected && p.take_replies() == replies, "ED2 split changed the page");
    }
    whole.feed("\x1b[3J");
    check(saved.empty() && text(screen.visible_lines()[3]) == "   Y", "ED3 discarded live text");
    whole.feed("\x1b[2J\x1b[2J\x1b[10;1H   \x1b[44m  \x1b[2J");
    check(saved.size() == 4 && text(saved.back()) == "   Y" && screen.visible_lines()[0][0].style.bg == 4,
          "ED2 archived a space-only page or lost the erase background");
    whole.feed("\x1b[HMain\x1b[?1049hAlt\x1b[2J!\x1b[?1049l");
    check(saved.size() == 4 && text(screen.visible_lines()[0]) == "Main", "ED2 escaped the alternate frame");
    whole.feed("\x1b[3;8r\x1b[?6h\x1b[2;2HX\x1b[2J\x1b[6nZ");
    check(whole.take_replies() == std::vector<std::string>{"\x1b[2;3R"} && screen.row == 3 &&
          screen.region_top() == 2 && screen.region_bottom() == 7 && text(screen.visible_lines()[3]) == "  Z",
          "ED2 lost the margins or origin mode");

    for (const size_t limit : {0u, 1u, 2u, 3u}) {
        Parser p(3, 6, limit, ParseMode::recovery, EraseHistory::archive_primary);
        p.feed("One\r\nTwo\r\nThree\r\nX");
        const auto key = p.screen.visible_lines()[2].id;
        p.feed("\x1b[2J\x1b[2J");
        check(p.screen.scrollback_lines() == limit && p.screen.discarded == 4 - limit &&
              (limit ? p.screen.history_lines().back().id == key : !p.screen.find_line(key)),
              "ED2 failed to bound retained identities");
        p.feed("\x1b[3J");
        check(!p.screen.scrollback_lines() && !p.screen.discarded, "ED3 did not reset bounded history");
    }
    Parser wrap(4, 6, 6, ParseMode::recovery, EraseHistory::archive_primary);
    wrap.feed("abcdefg\x1b[2J");
    const auto& pair = wrap.screen.history_lines();
    check(pair.size() == 2 && pair.front().ending == LineEnding::soft_wrap &&
          pair.front().next_id == pair.back().id && text(pair.back()) == "g", "ED2 split a wrapped row");
    Parser legacy;
    legacy.feed(action);
    check(!legacy.screen.scrollback_lines() && legacy.take_replies() == replies,
          "ED2 changed the strict differential configuration");
}

static void clear_to_history() {
    Parser p(4, 6, 5);
    p.feed("A\x1b[4;3H  \x1b[1;1H");
    const auto first = p.screen.visible_lines()[0].id;
    check(p.screen.can_clear_to_history(), "home with content was considered empty");
    p.screen.clear_to_history();
    check(p.screen.history_lines().size() == 4 && text(p.screen.history_lines()[0]) == "A" &&
          text(p.screen.history_lines()[3]) == "    " && p.screen.history_lines()[0].id == first,
          "local clear lost explicit spaces or content below the cursor");
    check(!p.screen.can_clear_to_history() && text(p.screen.visible_lines()[0]).empty() &&
          p.screen.visible_lines()[0].id > p.screen.history_lines()[3].id, "local clear reused old live rows");
    const auto blank = metadata(p.screen);
    p.screen.clear_to_history();
    check(blank == metadata(p.screen), "repeated local clear added unused padding");
    p.feed("12345678\x1b[4;5H");
    const auto wrapped = p.screen.visible_lines()[0].id;
    p.screen.clear_to_history();
    check(p.screen.history_lines().size() == 5 && !p.screen.find_line(first) && p.screen.discarded == 1 &&
          p.screen.history_lines()[3].id == wrapped && p.screen.history_lines()[3].ending == LineEnding::soft_wrap &&
          p.screen.history_lines()[3].next_id == p.screen.history_lines()[4].id &&
          text(p.screen.history_lines()[4]) == "78", "local clear broke wraps, trimming or cursor-only padding");
    p.feed("\x1b[?1049hABC");
    const auto alternate = metadata(p.screen);
    p.screen.clear_to_history();
    check(!p.screen.can_clear_to_history() && alternate == metadata(p.screen), "local clear erased an alternate page");
    p.feed("\x1b[?1049l\x1b[2;3r\x1b[31m\x1b[?1h\x1b[3;6HX");
    p.screen.clear_to_history();
    p.feed("Y\x1b[6n");
    check(p.take_replies() == std::vector<std::string>{"\x1b[1;2R"} && text(p.screen.visible_lines()[0]) == "Y" &&
          p.screen.region_top() == 1 && p.screen.region_bottom() == 2 && p.application_cursor_keys() &&
          !p.screen.visible_lines()[0][0].style.plain(), "clear lost modes, pen, or home position");
    p.feed("\x1b[?6h\x1b[2;2HZ");
    p.screen.clear_to_history();
    p.feed("\x1b[6nY\x1b[6n");
    check(p.take_replies() == std::vector<std::string>{"\x1b[1;1R", "\x1b[1;2R"} &&
          text(p.screen.visible_lines()[0]) == "Y", "local clear above DECOM region sent a non-positive CPR");
    for (const size_t limit : {0u, 1u, 2u}) {
        Parser small(3, 4, limit);
        small.feed("1\r\n2\r\n3333");
        small.screen.clear_to_history();
        check(small.screen.history_lines().size() == limit && small.screen.discarded == 3 - limit &&
              (!limit || text(small.screen.history_lines().back()) == "3333") &&
              !small.screen.wrap_pending && !small.screen.row && !small.screen.column,
              "bounded local clear retained the wrong tail");
    }
}

static void display_growth() {
    Parser p(3, 8, 8);
    p.feed("A\r\nB\r\nC\r\nD\r\nE\r\nF\r\nG\r\nH");
    HistoryViewport view, independent;
    auto& screen = p.screen;
    check(view.reconcile(screen).maximum_top == 5, "growth fixture history");
    screen.resize_preserving(5, 8);
    const auto source = metadata(screen);
    view.fill_growth_from_history(screen, 2);
    const auto page = view.snapshot(screen);
    check(page.viewport.following && page.viewport.top == 3 && page.viewport.maximum_top == 3 &&
          page.cursor_row == 4 && page.cursor_column == 1 && text(page.lines.front()) == "D" &&
          text(page.lines.back()) == "H", "editor growth must expose the earlier rows and shift the painted caret");
    check(independent.snapshot(screen).viewport.top == 5 && metadata(screen) == source && screen.row == 2,
          "display growth changed the application or another reader");
    const auto hit = page.mapping.hit(TextDocument(screen), 0, 0, ViewAffinity::leading);
    check(hit && hit->line_id == screen.retained_line(3).id, "growth hit was mapped to the native top");
    check(view.scroll_by(screen, -1).top == 2 && !view.following() &&
          view.scroll_by(screen, 1).top == 3 && view.following(), "growth changed the step back to live output");
    p.feed("!");
    const auto after = view.snapshot(screen);
    check(after.viewport.top == 5 && after.cursor_row == 2 && text(after.lines[2]) == "H!",
          "new output did not restore the native bottom");
    view.fill_growth_from_history(screen, 2);
    p.feed("\x1b[4;1H");
    check(view.reconcile(screen).top == 5, "cursor advanced beyond the displayed page");
    p.feed("Y\x1b[1;1H");
    view.fill_growth_from_history(screen, 2);
    check(view.reconcile(screen).top == 4 && text(view.snapshot(screen).lines.back()) == "Y",
          "growth covered written content below the cursor");
    view.scroll_to(screen, 1);
    p.feed("Z");
    check(view.reconcile(screen).top == 1 && !view.following(), "growth unparked a history reader");
    view.bottom(screen);
    p.feed("\x1b[5;1H \x1b[1;1H");
    view.fill_growth_from_history(screen, 2);
    check(view.reconcile(screen).top == 5, "an explicit space was mistaken for allocation padding");
    p.feed("\x1b[?1049h");
    view.fill_growth_from_history(screen, 2);
    check(view.reconcile(screen).top == 0 && view.following(), "growth crossed the alternate-buffer boundary");
    p.feed("\x1b[?1049l");
    check(view.reconcile(screen).top == 5, "growth returned in another buffer epoch");
}

int main() {
    try {
        display_growth();
        clear_to_history();
        application_clear();
        identity_and_versions(); endings_and_projection(); overwritten_wrap_gap();
        wrap_projection_across_chunks(); resized_wrap_projection(); viewport_content(); boundaries();
        std::cout << "history identity, versions, line endings, projection, anchors and bounds passed\n";
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
