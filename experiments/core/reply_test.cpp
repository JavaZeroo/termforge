#include "terminal.hpp"
#include "history_view.hpp"
#include <cstdio>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void literal_attributes() {
    using namespace termforge;
    for (const std::string_view form : {"1", "02", "9", "0;1", "1;0", "1;2;3", "123", "99;88;77",
                                       "00", "0000000", "0;0", "0;", ";", ";0", ";1", "1;", "01",
                                       "0;01", ">1", ">0;1", ">00", ">2", "0:0", "0;0;0", "001;2",
                                       "99999:99999", ";;;;;;;;;;;;;;;", "0000000000000000000000000000000"}) {
        const auto source = "\x1b[" + std::string(form) + 'c';
        const auto expected = "A" + source + "|Z";
        const auto input = expected + "\x1b[6n";
        for (size_t split = 0; split <= input.size(); ++split) {
            Parser parser(2, 48, 2, ParseMode::recovery);
            parser.feed(std::string_view(input).substr(0, split));
            parser.feed(std::string_view(input).substr(split));
            parser.finish();
            const auto replies = parser.take_replies();
            require(replies.size() == 1 && replies[0] == "\x1b[1;" + std::to_string(expected.size() + 1) + "R",
                    "literal device query replied or consumed the wrong number of cells");
            HistoryViewport view;
            auto page = view.snapshot(parser.screen);
            for (size_t i = 0; i < expected.size(); ++i)
                require(page.lines[0][i].text == expected.substr(i, 1), "lost literal spelling in viewport");
        }
    }
    for (const std::string_view plain : {"\x1b[c", "\x1b[0c", "\x1b[>c", "\x1b[>0c", "\x1b[?0c",
                                        "\x1b[>2n", "\x1b[38:5:42m", "\x1b[1\a2c",
                                        "\x1b[00000000000000000000000000000000c", "\x1b[100000c",
                                        "\x1b[;;;;;;;;;;;;;;;;c", "\x1b[::::::::::::::::c"}) {
        Parser parser(2, 48, 0, ParseMode::recovery);
        for (const char c : plain) parser.feed(std::string_view(&c, 1));
        parser.finish();
        require(parser.screen.column == 0, "a non-literal control entered the display grid");
    }
    Parser wrapped(2, 5, 2, ParseMode::recovery);
    wrapped.feed("\x1b[00cAB\r\nZ");
    HistoryViewport view;
    view.scroll_to(wrapped.screen, 0);
    const auto page = view.snapshot(wrapped.screen);
    require(page.lines[0][0].text == "\x1b" && page.lines[0][4].text == "c" &&
            page.lines[1][0].text == "A", "history lost a wrapped literal request");
}
}  // namespace

int main() {
    using termforge::ParseMode;
    using termforge::Parser;
    literal_attributes();
    Parser parser(5, 10, 10, ParseMode::recovery);
    require(parser.take_replies().empty(), "no replies before any query");
    parser.feed("ab");
    parser.feed("\x1b[6n");
    const auto replies = parser.take_replies();
    require(replies.size() == 1 && replies[0] == "\x1b[1;3R", "cursor report mismatch");
    require(parser.take_replies().empty(), "replies were not drained");
    parser.feed("\x1b[2;7H");
    parser.feed("\x1b[6n");
    const auto moved = parser.take_replies();
    require(moved.size() == 1 && moved[0] == "\x1b[2;7R", "moved cursor report mismatch");
    // An unimplemented report must stay unimplemented instead of being faked.
    parser.feed("\x1b[7n");
    require(parser.take_replies().empty(), "unsupported report produced a reply");
    for (const auto mode : {ParseMode::strict, ParseMode::recovery}) {
        Parser status(10, 20, 0, mode);
        status.feed("\x1b[5;9H\x1b[5");
        require(status.take_replies().empty(), "incomplete status query produced a reply");
        status.feed("n\x1b[6n");
        const auto pair = status.take_replies();
        require(pair.size() == 2 && pair[0] == "\x1b[0n" && pair[1] == "\x1b[5;9R",
                "device status or following cursor report differs");
    }
    for (const auto mode : {ParseMode::strict, ParseMode::recovery}) {
        Parser attributes(10, 20, 0, mode);
        for (const auto query : {"\x1b[>c", "\x1b[>0c"}) {
            attributes.feed("\x1b[4;8H");
            for (const char byte : std::string_view(query)) {
                require(attributes.take_replies().empty(), "premature secondary device attributes");
                attributes.feed(std::string_view(&byte, 1));
            }
            attributes.feed("\x1b[6n");
            const auto replies = attributes.take_replies();
            require(replies.size() == 2 && replies[0] == "\x1b[>65;330;0c" && replies[1] == "\x1b[4;8R",
                    "secondary device attributes or following cursor report differs");
        }
    }
    parser.feed("\x1b[>1c\x1b[>0;0c\x1b[>6n\x1b[>?25l\x1b[>\x18" "c");
    require(parser.take_replies().empty() && parser.cursor_visible(), "unsupported or cancelled CSI took effect");
    for (const auto mode : {ParseMode::strict, ParseMode::recovery}) {
        Parser colors(5, 10, 0, mode);
        colors.feed("\x1b[31;44;7m");
        for (const std::string_view query : {"\x1b]10;?\a", "\x1b]11;?\a", "\x1b]10;?\x1b\\", "\x1b]11;?\x1b\\"}) {
            for (const char byte : query) {
                require(colors.take_replies().empty(), "color reply before terminator");
                colors.feed(std::string_view(&byte, 1));
            }
            const auto reply = colors.take_replies();
            require(reply.size() == 1 && reply[0] == (query[3] == '0' ?
                    "\x1b]10;rgb:f8/f8/f2\x1b\\" : "\x1b]11;rgb:1c/1c/1c\x1b\\"), "wrong default color");
        }
        require(colors.diagnostics().ignored_sequences == 0, "color query counted as ignored");
    }
    parser.feed("\x1b]10;?;?\a\x1b]11;?\x1b\a\x1b]10;rgb:00/00/00\a\x1b]12;?\a");
    parser.feed("\x1b]0;\x1b]10;?\a\x1bP11;?\x1b\\\x1b]10;?\x18\x1b]11;?\x1b");
    parser.finish();
    require(parser.take_replies().empty(), "malformed, nested, or incomplete color query produced a reply");
    parser.feed("\x1b]10;?\a");
    require(parser.take_replies() == std::vector<std::string>{"\x1b]10;rgb:f8/f8/f2\x1b\\"},
            "default color changed after an unsupported setter or truncated query");

    // Raw DA1 includes ConPTY's startup packet. The product answers only
    // ordered application queries identified by its transport.
    parser.feed("\x1b[c");
    require(parser.take_replies().empty(), "recovery DA1 produced a reply");
    {
        Parser strict_parser(3, 10, 10, ParseMode::strict);
        strict_parser.feed("\x1b[c");
        const auto da1 = strict_parser.take_replies();
        require(da1.size() == 1 && da1[0] == "\x1b[?6c", "strict DA1 reply mismatch");
    }
    // DECCKM and DECTCEM are state-only modes; strict parsing must accept them.
    {
        Parser strict_parser(3, 10, 10, ParseMode::strict);
        require(strict_parser.cursor_visible() && !strict_parser.application_cursor_keys(),
                "default mode bits mismatch");
        strict_parser.feed("\x1b[?1h\x1b[?25l");
        require(strict_parser.application_cursor_keys() && !strict_parser.cursor_visible(),
                "mode bits were not applied");
        strict_parser.feed("\x1b[?1l\x1b[?25h");
        require(!strict_parser.application_cursor_keys() && strict_parser.cursor_visible(),
                "mode bits were not cleared");
    }
    std::puts("cursor reply contracts passed");
    return 0;
}
