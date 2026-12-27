// Session and per-request records emitted by the fixed host inside its ordered output.
#pragma once
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace tf_conpty {
inline std::string native_metadata_prefix(std::string_view channel, const std::array<uint8_t, 16>& token) {
    constexpr char hex[] = "0123456789abcdef";
    std::string prefix(channel);
    for (const auto byte : token) {
        prefix.push_back(hex[byte >> 4]);
        prefix.push_back(hex[byte & 15]);
    }
    prefix.push_back(';');
    return prefix;
}

inline size_t native_metadata_overlap(std::string_view bytes, std::string_view prefix) {
    if (bytes.size() >= prefix.size()) bytes.remove_prefix(bytes.size() - prefix.size() + 1);
    const auto esc = bytes.rfind('\x1b');
    if (esc == std::string_view::npos) return 0;
    const auto tail = bytes.substr(esc);
    return tail == prefix.substr(0, tail.size()) ? tail.size() : 0;
}

// Application queries and the completion of a local clear are ordered with
// visible output. ConPTY's startup request carries no application record.
enum class NativeQuery { focus_enabled, focus_disabled, primary_attributes, clear_completed };

class NativeQueryReports {
    std::string prefix_;
    std::string pending_;
public:
    explicit NativeQueryReports(const std::array<uint8_t, 16>& token)
        : prefix_(native_metadata_prefix("\x1b]633;TermForgeQuery;1;", token)) {}

    template<class Output, class Report>
    void feed(std::string_view bytes, Output&& output, Report&& report) {
        // Ordinary complete chunks are forwarded directly. Only a frame split at
        // a pipe boundary needs a copy, and only its incomplete tail is retained.
        std::string joined;
        if (!pending_.empty()) {
            joined.swap(pending_);
            joined.append(bytes);
            bytes = joined;
        }
        while (!bytes.empty()) {
            const auto start = bytes.find(prefix_);
            if (start == std::string_view::npos) {
                const size_t complete = bytes.size() - native_metadata_overlap(bytes, prefix_);
                if (complete) output(bytes.substr(0, complete));
                pending_.assign(bytes.substr(complete));
                return;
            }
            if (start) output(bytes.substr(0, start));
            bytes.remove_prefix(start);
            if (bytes.size() < prefix_.size() + 3) {
                pending_.assign(bytes);
                return;
            }
            bytes.remove_prefix(prefix_.size());
            if (bytes.substr(1, 2) != "\x1b\\")
                throw std::runtime_error("Invalid fixed ConPTY query terminator");
            switch (bytes[0]) {
            case '1': report(NativeQuery::focus_enabled); break;
            case '2': report(NativeQuery::focus_disabled); break;
            case 'A': report(NativeQuery::primary_attributes); break;
            case 'L': report(NativeQuery::clear_completed); break;
            default: throw std::runtime_error("Unknown fixed ConPTY query record");
            }
            bytes.remove_prefix(3);
        }
    }

    template<class Output> void finish(Output&& output) {
        if (pending_.size() >= prefix_.size())
            throw std::runtime_error("ConPTY output ended inside an authenticated query record");
        if (!pending_.empty()) output(pending_);
        pending_.clear();
    }
};
} // namespace tf_conpty
