// Acknowledge a resize already consumed by a competing console reader. MIT.
#pragma once
#include <cstddef>
#include <optional>

namespace termforge::conpty {

struct WindowSize {
    short columns = 0;
    short rows = 0;
    bool operator==(WindowSize other) const noexcept {
        return columns == other.columns && rows == other.rows;
    }
};

// Only the mapped alternate screen arms this state, under the console lock.
// A selector peeks at one record and then at a batch. It can release its
// input mutex to deliver SIGWINCH between querying the size and discarding
// the first record. The other reader can drain the entire batch meanwhile.
// Keep just the sizes. Never save or reinsert any keyboard or mouse input.
class ResizeAcknowledgement {
    enum class Phase { off, armed, head, snapshot, queried, drained };
    Phase phase_ = Phase::off;
    WindowSize final_{}, head_{};
    const void* reader_ = nullptr;
    std::size_t records_ = 0, queries_ = 0;

public:
    void reset() noexcept { *this = {}; }
    bool active() const noexcept { return phase_ != Phase::off; }

    // The selector restores the current console mode just before looking at
    // the queue. A change (including the private flags), or any mode request
    // after the first peek, invalidates the observation.
    void setting_mode(bool same) noexcept {
        if (!same || phase_ != Phase::armed) reset();
    }

    void arm(WindowSize target) noexcept {
        reset();
        final_ = target;
        phase_ = Phase::armed;
    }

    void queried(WindowSize size) noexcept {
        if (!active()) return;
        if (size == final_) {
            if (phase_ == Phase::armed) return;
            if (phase_ == Phase::snapshot) {
                phase_ = Phase::queried;
                return;
            }
            if (phase_ == Phase::drained && queries_ < records_) {
                ++queries_;
                return;
            }
        }
        reset();
    }

    // Called before the real read. The competing drain must have been
    // followed by one matching buffer query per removed size. A different
    // handle, another peek, a nonblocking read or a new resize ends the claim.
    std::optional<WindowSize> take(const void* reader, std::size_t limit, bool peek,
                                   bool wait, bool unicode) noexcept {
        if (!active()) return {};
        if (!unicode || !reader || (reader_ && reader != reader_)) {
            reset();
            return {};
        }
        if (phase_ != Phase::drained) return {};
        const auto result = !peek && wait && limit == 1 && queries_ == records_
            ? std::optional<WindowSize>{head_} : std::nullopt;
        reset();
        return result;
    }

    // The adapter rejects mixed and larger batches. The only supported pair
    // is the width and height notifications from one mapped resize.
    void observed(const void* reader, std::size_t limit, bool peek, bool wait,
                  const WindowSize* sizes, std::size_t count) noexcept {
        if (!active()) return;
        if (reader && sizes && count && count <= 2 && count <= limit) {
            if (phase_ == Phase::armed && peek && limit == 1) {
                reader_ = reader;
                head_ = sizes[0];
                phase_ = Phase::head;
                return;
            }
            if (reader == reader_ && sizes[0] == head_ && sizes[count - 1] == final_) {
                // Use the two capacities observed in the pinned MSYS runtime.
                // A generic reader with a larger second buffer is insufficient.
                if (phase_ == Phase::head && peek && limit == 2048) {
                    records_ = count;
                    phase_ = Phase::snapshot;
                    return;
                }
                if (phase_ == Phase::queried && !peek && wait && limit == 2176 && count == records_) {
                    phase_ = Phase::drained;
                    return;
                }
            }
        }
        reset();
    }
};

} // namespace termforge::conpty
