// Model just the Win32 read sequence. The Qt test exercises the real queue.
#include "upstream/termforge_resize_ack.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using termforge::conpty::ResizeAcknowledgement;
using termforge::conpty::WindowSize;

constexpr WindowSize target{60, 12};
constexpr WindowSize both[] = {{60, 24}, target};
constexpr WindowSize other[] = {{60, 20}, target};
constexpr int client = 1, different_client = 2;

void require(bool value, const char* detail) {
    if (!value) throw std::runtime_error(detail);
}

void read(ResizeAcknowledgement& state, const WindowSize* sizes, std::size_t count,
          std::size_t limit, bool peek) {
    require(!state.take(&client, limit, peek, !peek, true), "substituted an ordinary read");
    state.observed(&client, limit, peek, !peek, sizes, count);
}

ResizeAcknowledgement snapshot(const WindowSize* sizes, std::size_t count) {
    ResizeAcknowledgement state;
    state.arm(target);
    state.setting_mode(true);
    read(state, sizes, 1, 1, true);
    read(state, sizes, count, 2048, true);
    return state;
}

ResizeAcknowledgement drain(const WindowSize* sizes, std::size_t count) {
    auto state = snapshot(sizes, count);
    state.queried(target);
    read(state, sizes, count, 2176, false);
    for (std::size_t i = 0; i < count; ++i) state.queried(target);
    return state;
}

void verify() {
    for (const auto count : {1u, 2u}) {
        const auto* sizes = both + (2 - count);
        auto state = drain(sizes, count);
        require(state.take(&client, 1, false, true, true) == sizes[0], "missing first resize");
        require(!state.take(&client, 1, false, true, true), "duplicate acknowledgement");
    }
    auto no_ack = [](ResizeAcknowledgement state) {
        require(!state.take(&client, 1, false, true, true), "unrelated read was redirected");
    };
    auto expect_abandoned = [&](auto interrupt) {
        auto state = drain(both, 2);
        interrupt(state);
        no_ack(state);
    };
    expect_abandoned([](auto& state) { state.reset(); });
    expect_abandoned([](auto& state) { state.setting_mode(true); });
    expect_abandoned([](auto& state) { state.setting_mode(false); });
    expect_abandoned([](auto& state) { state.arm({90, 50}); });
    expect_abandoned([](auto& state) { state.queried(target); });
    expect_abandoned([](auto& state) { state.queried({90, 50}); });
    expect_abandoned([](auto& state) { require(!state.take(&different_client, 1, false, true, true), "handle"); });
    expect_abandoned([](auto& state) { require(!state.take(&client, 1, true, false, true), "peek"); });
    expect_abandoned([](auto& state) { require(!state.take(&client, 1, false, false, true), "nowait"); });
    expect_abandoned([](auto& state) { require(!state.take(&client, 1, false, true, false), "ANSI"); });
    expect_abandoned([](auto& state) { require(!state.take(&client, 2, false, true, true), "bulk"); });
    auto seen = snapshot(both, 2);
    auto missing_query = seen;
    read(missing_query, both, 2, 2176, false);
    missing_query.queried(target);
    missing_query.queried(target);
    no_ack(missing_query);
    seen.queried(target);
    no_ack(seen);
    for (const auto& wrong : {32u, 2047u, 2049u}) {
        ResizeAcknowledgement state;
        state.arm(target);
        read(state, both, 1, 1, true);
        read(state, both, 2, wrong, true);
        state.queried(target);
        read(state, both, 2, 2176, false);
        state.queried(target);
        state.queried(target);
        no_ack(state);
    }
    for (const auto& wrong : {32u, 2048u, 2175u, 2177u}) {
        auto state = seen;
        read(state, both, 2, wrong, false);
        state.queried(target);
        state.queried(target);
        no_ack(state);
    }
    auto changed = seen;
    read(changed, other, 2, 2176, false);
    changed.queried(target);
    changed.queried(target);
    no_ack(changed);
    read(seen, both, 2, 2176, false);
    seen.queried(target);
    no_ack(seen);
}
}

int main() {
    try {
        verify();
        std::cout << "Mapped resize acknowledgement and ordinary reads passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
