// Bounded queues: output applies backpressure; UI input rejects visibly when full.
#pragma once
#include "../conpty/session.hpp"
#include "paste.hpp"
#include <deque>
#include <memory>
#include <optional>

class OutputQueue {
    mutable std::mutex mutex_;
    std::condition_variable room_;
    std::deque<std::string> chunks_;
    size_t bytes_ = 0;
    bool stopped_ = false;
public:
    struct Snapshot {
        size_t queued_bytes = 0, high_water_bytes = 0;
        bool stopped = false;
    };
    static constexpr size_t capacity = 256 * 1024;
    // Legacy counters are safe to read only after the producer has joined.
    size_t high_water = 0;
    Snapshot snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return {bytes_, high_water, stopped_};
    }
    void push(std::string_view bytes) {
        if (bytes.size() > 65536) throw std::runtime_error("output chunk too large");
        std::unique_lock<std::mutex> lock(mutex_);
        room_.wait(lock, [&] { return stopped_ || bytes_ + bytes.size() <= capacity; });
        if (stopped_) return;
        chunks_.emplace_back(bytes); bytes_ += bytes.size();
        high_water = (std::max)(high_water, bytes_);
    }
    std::string take(size_t budget) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string out;
        while (!chunks_.empty() && out.size() < budget) {
            auto& first = chunks_.front();
            const auto n = (std::min)(budget - out.size(), first.size());
            out.append(first, 0, n); first.erase(0, n); bytes_ -= n;
            if (first.empty()) chunks_.pop_front();
        }
        room_.notify_one(); return out;
    }
    void stop() {
        std::lock_guard<std::mutex> lock(mutex_); stopped_ = true; room_.notify_all();
    }
};

class InputQueue {
    tf_conpty::Session& session_;
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    // A disengaged entry is an out-of-band clear. Charge one queue slot
    // against the input byte budget. No sequence of user bytes encodes it.
    std::deque<std::optional<std::string>> chunks_;
    bool awaiting_clear_ = false;
    size_t bytes_ = 0;
    size_t in_flight_bytes_ = 0;
    bool stopping_ = false, started_ = false, joined_ = false;
    std::exception_ptr error_;
    std::thread writer_;
    std::shared_ptr<tf_shell::PasteTransfer> paste_;
    // When later input may queue, only the chunks already present precede the paste.
    std::optional<size_t> before_paste_;
public:
    struct Snapshot {
        size_t queued_bytes = 0, in_flight_bytes = 0, high_water_bytes = 0, rejected = 0;
        bool stopping = false, started = false, joined = false, failed = false;
    };
    // Opt-in trace of input acceptance and of the bytes that reached the
    // session, used to tell a stalled input path from a stalled output path.
    using TraceHook = void (*)(const void* owner, bool written, std::string_view bytes, bool accepted);
    static constexpr size_t capacity = 16 * 1024;
    // The legacy high water is max(queued keystroke bytes, individual paste
    // chunk bytes); it is not queued + in-flight or a total retained budget.
    // Legacy counters are safe to read only after the writer has joined.
    size_t high_water = 0, rejected = 0;
    TraceHook trace_hook_ = nullptr;
    explicit InputQueue(tf_conpty::Session& session) : session_(session) {}
    ~InputQueue() { stop(); }
    Snapshot snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        // in_flight_bytes is the worker-owned string payload, not the bytes
        // remaining in WriteFile or any hidden console/kernel pipe buffering.
        return {bytes_, in_flight_bytes_, high_water, rejected, stopping_, started_, joined_, error_ != nullptr};
    }
    void start() {
        std::lock_guard<std::mutex> starting(mutex_);
        writer_ = std::thread([this] {
            std::shared_ptr<tf_shell::PasteTransfer> writing_paste;
            try {
                for (;;) {
                    std::unique_lock<std::mutex> lock(mutex_);
                    ready_.wait(lock, [&] { return stopping_ || !chunks_.empty() ||
                        (paste_ && !tf_shell::paste_terminal(paste_->progress().state)); });
                    if (stopping_) break;
                    std::string bytes;
                    writing_paste.reset();
                    const bool paste_first = before_paste_ == 0 && !tf_shell::paste_terminal(paste_->progress().state);
                    if (!chunks_.empty() && !paste_first) {
                        if (before_paste_ && *before_paste_) --*before_paste_;
                        auto command = std::move(chunks_.front());
                        chunks_.pop_front();
                        if (!command) {
                            --bytes_;
                            awaiting_clear_ = true;
                            lock.unlock();
                            session_.clear_screen();
                            // The signal pipe and input pipe are independent.
                            // Do not let the next key overtake a pending clear.
                            lock.lock();
                            ready_.wait(lock, [&] { return stopping_ || !awaiting_clear_; });
                            continue;
                        }
                        bytes = std::move(*command);
                        bytes_ -= bytes.size();
                    } else {
                        writing_paste = paste_; bytes = writing_paste->take_chunk();
                        high_water = (std::max)(high_water, bytes.size());
                    }
                    in_flight_bytes_ = bytes.size();
                    lock.unlock();
                    if (bytes.empty()) continue; // Cancelled between the predicate and take.
                    if (writing_paste) {
                        session_.send(bytes, [&](size_t written) { writing_paste->acknowledge_written(written); });
                        writing_paste->finish_chunk();
                    } else session_.send(bytes);
                    if (trace_hook_) trace_hook_(this, true, bytes, true);
                    bytes.clear(); // Payload is released; string allocation is not measured here.
                    lock.lock(); in_flight_bytes_ = 0;
                }
            } catch (const std::exception& error) {
                if (writing_paste) writing_paste->fail(error.what());
                std::lock_guard<std::mutex> lock(mutex_);
                in_flight_bytes_ = 0;
                if (!stopping_) error_ = std::current_exception();
                if (paste_) paste_->fail(error.what());
            } catch (...) {
                if (writing_paste) writing_paste->fail("unknown input writer failure");
                std::lock_guard<std::mutex> lock(mutex_);
                in_flight_bytes_ = 0;
                if (!stopping_) error_ = std::current_exception();
                if (paste_) paste_->fail("unknown input writer failure");
            }
        });
        started_ = true;
    }
    void set_trace_hook(TraceHook hook) { trace_hook_ = hook; }
    bool clear_screen() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (error_) std::rethrow_exception(error_);
        if (stopping_ || bytes_ >= capacity ||
            (paste_ && !before_paste_ && !tf_shell::paste_terminal(paste_->progress().state))) {
            ++rejected;
            return false;
        }
        chunks_.emplace_back(std::nullopt);
        ++bytes_;
        high_water = (std::max)(high_water, bytes_);
        ready_.notify_one();
        return true;
    }
    void complete_clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!awaiting_clear_) throw std::runtime_error("Unexpected ConPTY clear acknowledgment");
        awaiting_clear_ = false;
        ready_.notify_one();
    }
    enum class SendStatus { accepted, rejected, stopped };
    // Observe the reason at admission. A later snapshot can already say
    // stopping even when this particular submission hit the live byte limit.
    SendStatus try_send(const std::string& bytes) {
        auto status = SendStatus::rejected;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (error_) std::rethrow_exception(error_);
            if (stopping_) {
                status = SendStatus::stopped;
            } else if (!bytes.empty() && bytes.size() <= 1024 && bytes_ + bytes.size() <= capacity &&
                       (!paste_ || before_paste_ || tf_shell::paste_terminal(paste_->progress().state))) {
                chunks_.push_back(bytes); bytes_ += bytes.size(); high_water = (std::max)(high_water, bytes_);
                ready_.notify_one();
                status = SendStatus::accepted;
            }
            if (status != SendStatus::accepted) ++rejected;
        }
        if (trace_hook_) trace_hook_(this, false, bytes, status == SendStatus::accepted);
        return status;
    }
    bool send(const std::string& bytes) { return try_send(bytes) == SendStatus::accepted; }
    // The queue is already bound to one Session. The UI retains the transfer
    // handle and target identity; later tab switches never retarget this queue.
    // Preceding keys drain first. Following input is either rejected or queued behind the transfer.
    bool begin_paste(const std::shared_ptr<tf_shell::PasteTransfer>& paste, bool queue_following_input = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (error_) std::rethrow_exception(error_);
        if (stopping_ || !paste || (paste_ && !tf_shell::paste_terminal(paste_->progress().state)) || !paste->claim_writer()) return false;
        before_paste_ = queue_following_input ? std::optional<size_t>(chunks_.size()) : std::nullopt;
        paste_ = paste; ready_.notify_one(); return true;
    }
    void stop() noexcept {
        { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; chunks_.clear(); bytes_ = 0;
          if (paste_) paste_->cancel(); ready_.notify_all(); }
        if (writer_.joinable()) {
            // Retry covers the race where cancellation runs just before WriteFile.
            const auto worker = tf_conpty::thread_handle(writer_);
            while (WaitForSingleObject(worker, 10) == WAIT_TIMEOUT)
                CancelSynchronousIo(worker);
            writer_.join();
            std::lock_guard<std::mutex> lock(mutex_); joined_ = true;
        }
    }
};
