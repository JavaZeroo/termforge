// GUI-owned terminal state with bounded, worker-owned ConPTY transport.
#pragma once

#include "../../experiments/core/terminal.hpp"
#include "../../experiments/conpty/resize_map.hpp"
#include "../../experiments/shell/queues.hpp"
#include <QByteArray>
#include <QMetaObject>
#include <QObject>
#include <QString>
#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace termforge::qt {

// One model owns one session. Only its Qt thread reads or modifies
// Parser/Screen; the reader publishes bounded byte chunks, never screen state.
class SessionModel final : public QObject {
public:
    static constexpr int initial_rows = 24;
    static constexpr int initial_columns = 80;
    struct ResizeState {
        int requested_columns, requested_rows;
        int transport_columns, transport_rows;
        unsigned long long requested_revision, transport_revision;
        bool accepting, pending;
        DWORD child_pid;
    };
    std::function<void()> on_changed;

private:
    Parser parser_{initial_rows, initial_columns, 100, ParseMode::recovery, EraseHistory::archive_primary};
    OutputQueue output_;
    std::unique_ptr<tf_conpty::Session> session_;
    std::unique_ptr<InputQueue> input_;
    std::atomic<bool> drain_posted_{false};
    std::thread lifecycle_;
    std::atomic<bool> close_requested_{false};
    std::atomic<bool> cleanup_done_{false};
    struct ResizeRequest { short columns, rows; unsigned long long revision; };
    struct NativeResizeRequest {
        ResizeRequest request;
        std::array<uint8_t, 16> token;
    };
    mutable std::mutex control_mutex_;
    std::optional<ResizeRequest> pending_resize_;
    std::optional<NativeResizeRequest> native_resize_;
    unsigned long long requested_revision_ = 0, transport_revision_ = 0;
    COORD requested_size_{initial_columns, initial_rows};
    COORD transport_size_{};
    bool accepting_resize_ = false;
    struct Completion {
        FILETIME exit_time{};
        DWORD exit_code = STILL_ACTIVE;
        DWORD active_processes = MAXDWORD;
        unsigned long long output_bytes = 0;
        bool cleanup_verified = false;
        bool natural_exit = false;
        bool output_eof = false;
        std::string error;
    } completion_;
    bool started_ = false;
    bool finished_ = false;
    bool parser_failed_ = false;
    bool natural_exit_ = false;
    bool cleanup_verified_ = false;
    DWORD exit_code_ = STILL_ACTIVE;
    QString error_;
    // Opt-in, bounded diagnostic for the explicit Qt resize trace. Disabled by
    // default and never affects parsing, resize or transport behavior.
    size_t transport_capture_limit_ = 0;
    std::string transport_capture_;
    unsigned long long transport_consumed_ = 0;
    std::optional<std::array<uint8_t, 16>> native_map_token_;
    std::optional<tf_conpty::NativeResizeMapObservation> native_map_;
    std::optional<tf_conpty::NativeQueryReports> native_queries_;
    std::optional<unsigned long long> native_reader_revision_;
    bool apply_native_maps_ = false;

    void notify() { if (on_changed) on_changed(); }
    void remember_error(const QString& error) {
        if (error_.isEmpty()) error_ = error;
    }
    static std::array<uint8_t, 16> create_metadata_token() {
        std::array<uint8_t, 16> token{};
        if (BCryptGenRandom(nullptr, token.data(), static_cast<ULONG>(token.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
            throw std::runtime_error("Cannot generate ConPTY metadata identity");
        return token;
    }
    // Only this worker calls resize/wait/cancel/close after startup. The latest
    // bounded request is taken without holding a lock over a native API call.
    // During natural close the Qt thread keeps draining the queue, allowing the
    // ConPTY reader to make progress while ClosePseudoConsole waits for EOF.
    void supervise(bool startup_succeeded) noexcept {
        bool child_exited = false;
        bool map_requested = false;
        try {
            if (startup_succeeded) {
                while (!close_requested_.load(std::memory_order_acquire)) {
                    if (session_->wait_exit(20)) {
                        completion_.exit_time = session_->child_exit_time();
                        child_exited = true;
                        break;
                    }
                    std::optional<ResizeRequest> request;
                    bool native_resize_needed = false;
                    {
                        std::lock_guard<std::mutex> lock(control_mutex_);
                        if (accepting_resize_ && !native_resize_ && !close_requested_.load(std::memory_order_acquire)) {
                            request = std::exchange(pending_resize_, std::nullopt);
                            native_resize_needed = request && (request->columns != transport_size_.X || request->rows != transport_size_.Y);
                        }
                    }
                    if (request) {
                        // A successful call is transport progress, never proof
                        // that the child has observed its new console geometry.
                        if (native_resize_needed && apply_native_maps_) {
                            const auto token = create_metadata_token();
                            {
                                std::lock_guard<std::mutex> lock(control_mutex_);
                                native_resize_ = NativeResizeRequest{*request, token};
                            }
                            session_->resize_with_map(request->columns, request->rows, token);
                            continue;
                        }
                        if (native_resize_needed && native_map_token_ && !map_requested) {
                            session_->resize_with_map(request->columns, request->rows, *native_map_token_);
                            map_requested = true;
                        } else if (native_resize_needed) {
                            session_->resize(request->columns, request->rows);
                        }
                        std::lock_guard<std::mutex> lock(control_mutex_);
                        transport_size_ = {request->columns, request->rows};
                        transport_revision_ = request->revision;
                    }
                }
            }
        } catch (const std::exception& error) {
            close_requested_.store(true, std::memory_order_release);
            completion_.error = error.what();
        } catch (...) {
            close_requested_.store(true, std::memory_order_release);
            completion_.error = "Unknown session supervision failure";
        }

        {
            std::lock_guard<std::mutex> lock(control_mutex_);
            accepting_resize_ = false;
            pending_resize_.reset();
        }

        const bool cancelled = close_requested_.load(std::memory_order_acquire) || !child_exited;
        if (cancelled) {
            output_.stop(); // Release a reader waiting for room before closing.
            if (session_ && session_->pid) {
                try { session_->cancel(); }
                catch (const std::exception& error) {
                    if (completion_.error.empty()) completion_.error = error.what();
                } catch (...) {
                    if (completion_.error.empty()) completion_.error = "Session cancellation failed";
                }
            }
        }
        if (input_) input_->stop();
        if (session_) {
            session_->close();
            completion_.exit_code = session_->exit_code;
            completion_.active_processes = session_->active_after;
            completion_.output_bytes = session_->output_bytes;
            completion_.cleanup_verified = session_->cleanup_complete;
            completion_.output_eof = session_->read_error == ERROR_BROKEN_PIPE || session_->read_error == ERROR_SUCCESS;
            completion_.natural_exit = child_exited && !cancelled && !session_->forced_process_cancel &&
                !session_->forced_reader_cancel && completion_.output_eof;
            try { session_->check_reader(); }
            catch (const std::exception& error) {
                if (completion_.error.empty()) completion_.error = error.what();
            } catch (...) {
                if (completion_.error.empty()) completion_.error = "Session output reader failed";
            }
        } else {
            completion_.active_processes = 0;
            completion_.cleanup_verified = true;
        }
        cleanup_done_.store(true, std::memory_order_release);
        schedule_drain();
    }
    void apply_native_resize(const tf_conpty::NativeResizeMap& map, const ResizeRequest& request) {
        const auto& old = map.old_window;
        const auto& window = map.new_window;
        if (!map.succeeded || old.right - old.left + 1 != parser_.screen.width() ||
            old.bottom - old.top + 1 != parser_.screen.height() ||
            window.right - window.left + 1 != request.columns || window.bottom - window.top + 1 != request.rows)
            throw std::runtime_error("ConPTY resize map does not match the two active viewport sizes");
        parser_.screen.resize_from_host(request.rows, request.columns,
            std::clamp(map.cursor.row - window.top, 0, request.rows - 1),
            std::clamp(map.cursor.column - window.left, 0, request.columns - 1),
            map.viewport_sources(), map.wraps);
        std::lock_guard<std::mutex> lock(control_mutex_);
        if (!native_resize_ || native_resize_->request.revision != request.revision)
            throw std::logic_error("ConPTY resize acknowledgment has no pending request");
        transport_size_ = {request.columns, request.rows};
        transport_revision_ = request.revision;
        native_resize_.reset();
    }
    void feed_output(std::string_view bytes) {
        std::optional<NativeResizeRequest> expected;
        if (apply_native_maps_) {
            std::lock_guard<std::mutex> lock(control_mutex_);
            expected = native_resize_;
        }
        if (expected && native_reader_revision_ != expected->request.revision) {
            native_map_.emplace(expected->token);
            native_reader_revision_ = expected->request.revision;
        }
        if (!native_map_) {
            parser_.feed(bytes);
            return;
        }
        native_map_->feed(bytes, [this](std::string_view output) { parser_.feed(output); },
            [&](const tf_conpty::NativeResizeMap& map) {
                if (expected) apply_native_resize(map, expected->request);
            });
    }
    void send_parser_replies() {
        // All terminal replies share the bounded input queue with keystrokes.
        for (const auto& reply : parser_.take_replies()) {
            if (!running()) break;
            send(reply);
        }
    }
    // Coalesce output and EOF into a single pending event per session. Reset
    // before taking bytes so a producer arriving during the drain wakes us
    // again. The receiver owns the event and joins both workers before its
    // QObject base is destroyed.
    void schedule_drain() {
        if (drain_posted_.exchange(true, std::memory_order_acq_rel)) return;
        QMetaObject::invokeMethod(this, [this] {
            drain_posted_.exchange(false, std::memory_order_acq_rel);
            drain_output();
        }, Qt::QueuedConnection);
    }
    void drain_output() {
        if (finished_) return;
        bool changed = false;
        const auto bytes = output_.take(32 * 1024);
        if (!bytes.empty()) {
            changed = true;
            transport_consumed_ += bytes.size();
            if (transport_capture_.size() < transport_capture_limit_) {
                const size_t room = transport_capture_limit_ - transport_capture_.size();
                transport_capture_.append(bytes.data(), (std::min)(room, bytes.size()));
            }
            if (!parser_failed_) {
                try {
                    native_queries_->feed(bytes, [this](std::string_view data) { feed_output(data); },
                        [this](tf_conpty::NativeQuery query) {
                            // Flush earlier DSR/DA2 replies before this event, even when
                            // all requests arrived in a single read from the pipe.
                            send_parser_replies();
                            if (!running() && query != tf_conpty::NativeQuery::clear_completed) return;
                            switch (query) {
                            case tf_conpty::NativeQuery::clear_completed:
                                parser_.screen.clear_to_history();
                                input_->complete_clear();
                                break;
                            case tf_conpty::NativeQuery::focus_enabled: send(std::string("\x1b[?1004;1$y")); break;
                            case tf_conpty::NativeQuery::focus_disabled: send(std::string("\x1b[?1004;2$y")); break;
                            case tf_conpty::NativeQuery::primary_attributes:
                                // WindTerm's compatibility response, not a feature inventory.
                                send(std::string("\x1b[?65;1;2;6;9;15;16;18;21;22;28;29c"));
                                break;
                            }
                        });
                    send_parser_replies();
                } catch (const std::exception& error) {
                    parser_failed_ = true;
                    remember_error(QString::fromUtf8(error.what()));
                    close();
                }
            }
        }
        const bool done = cleanup_done_.load(std::memory_order_acquire);
        if (output_.snapshot().queued_bytes) {
            // Yield to input, paints and other sessions after each bounded slice.
            schedule_drain();
        } else if (done) {
            if (!parser_failed_) {
                try {
                    if (native_queries_) native_queries_->finish([this](std::string_view output) { feed_output(output); });
                    if (native_map_) native_map_->finish([this](std::string_view output) { parser_.feed(output); });
                    parser_.finish();
                }
                catch (const std::exception& error) {
                    parser_failed_ = true;
                    remember_error(QString::fromUtf8(error.what()));
                }
            }
            if (!completion_.error.empty()) remember_error(QString::fromUtf8(completion_.error.c_str()));
            exit_code_ = completion_.exit_code;
            cleanup_verified_ = completion_.cleanup_verified;
            natural_exit_ = completion_.natural_exit && !close_requested_.load(std::memory_order_acquire) &&
                !parser_failed_ && completion_.error.empty();
            if (!cleanup_verified_) remember_error(QStringLiteral("Session cleanup could not be verified"));
            finished_ = true;
            if (lifecycle_.joinable()) lifecycle_.join();
            changed = true;
        }
        if (changed) notify();
    }

public:
    explicit SessionModel(QObject* parent = nullptr) : QObject(parent) {}
    ~SessionModel() override {
        on_changed = {};
        close_requested_.store(true, std::memory_order_release);
        // QApplication may already have stopped dispatching events. Abandoning
        // this view must still release queue backpressure before worker join.
        output_.stop();
        if (lifecycle_.joinable()) lifecycle_.join();
    }
    bool start(const std::wstring& executable, const std::wstring& arguments,
               const std::wstring& working_directory = {}, InputQueue::TraceHook input_trace = nullptr) {
        if (started_) {
            remember_error(QStringLiteral("This terminal session has already been started"));
            notify(); return false;
        }
        started_ = true;
        bool succeeded = false;
        try {
            const auto token = create_metadata_token();
            session_ = std::make_unique<tf_conpty::Session>(tf_conpty::Backend::for_qt_product(token));
            native_queries_.emplace(token);
            apply_native_maps_ = session_->supports_resize_map() && !native_map_token_;
            input_ = std::make_unique<InputQueue>(*session_);
            input_->set_trace_hook(input_trace);
            session_->start(executable, arguments, [this](std::string_view bytes) {
                                output_.push(bytes);
                                schedule_drain();
                            },
                            working_directory, {static_cast<short>(parser_.screen.width()),
                                                static_cast<short>(parser_.screen.height())});
            input_->start();
            {
                std::lock_guard<std::mutex> lock(control_mutex_);
                transport_size_ = {static_cast<short>(parser_.screen.width()),
                                   static_cast<short>(parser_.screen.height())};
                transport_revision_ = requested_revision_;
                accepting_resize_ = true;
            }
            succeeded = true;
        } catch (const std::exception& error) {
            remember_error(QString::fromUtf8(error.what()));
            close_requested_.store(true, std::memory_order_release);
            output_.stop();
        }
        lifecycle_ = std::thread([this, succeeded] { supervise(succeeded); });
        notify();
        return succeeded;
    }
    bool clear_screen() {
        if (!running() || !input_) return false;
        // Before the client connects the host cannot process a clear.
        // The initial empty home position needs no transaction.
        if (!parser_.screen.can_clear_to_history()) return true;
        return enqueue_input(nullptr);
    }
    bool send(const std::string& bytes) { return enqueue_input(&bytes); }
    bool send_hover(const std::string& bytes) { return enqueue_input(&bytes, true); }
private:
    bool enqueue_input(const std::string* bytes, bool passive_hover = false) {
        if (!running() || !input_) {
            remember_error(QStringLiteral("Terminal input is unavailable"));
            notify(); return false;
        }
        try {
            if (bytes) {
                const auto status = input_->try_send(*bytes);
                if (status == InputQueue::SendStatus::accepted) return true;
                // The child can exit before Qt drains its last output. A
                // queued unheld pointer move then has no live recipient.
                if (passive_hover && status == InputQueue::SendStatus::stopped) return false;
            } else if (input_->clear_screen()) return true;
            remember_error(QStringLiteral("Terminal input queue is full or unavailable"));
        } catch (const std::exception& error) {
            remember_error(QString::fromUtf8(error.what()));
            close();
        }
        notify(); return false;
    }
public:
    bool begin_paste(const std::shared_ptr<tf_shell::PasteTransfer>& transfer) {
        return running() && input_ && input_->begin_paste(transfer, true);
    }
    const MouseReporting& mouse_reporting() const { return parser_.mouse_reporting(); }
    bool bracketed_paste() const { return parser_.bracketed_paste(); }
    bool send(const QByteArray& bytes) {
        return send(std::string(bytes.constData(), static_cast<size_t>(bytes.size())));
    }
    bool resize(int columns, int rows) {
        if (finished_ || close_requested_.load(std::memory_order_acquire)) return false;
        if (columns < 1 || columns > 500 || rows < 1 || rows > 200) {
            remember_error(QStringLiteral("Terminal grid must be within 1..500 columns and 1..200 rows"));
            close(); notify(); return false;
        }
        try {
            std::lock_guard<std::mutex> lock(control_mutex_);
            if (started_ && !accepting_resize_) return false;
            if (columns == requested_size_.X && rows == requested_size_.Y) return true;
            if (!started_ || !apply_native_maps_) parser_.screen.resize_preserving(rows, columns);
            requested_size_ = {static_cast<short>(columns), static_cast<short>(rows)};
            ++requested_revision_;
            if (started_)
                pending_resize_ = ResizeRequest{static_cast<short>(columns), static_cast<short>(rows), requested_revision_};
        }
        catch (const std::exception& error) {
            remember_error(QString::fromUtf8(error.what()));
            close(); notify(); return false;
        }
        notify(); return true;
    }
    void close() noexcept {
        close_requested_.store(true, std::memory_order_release);
        std::lock_guard<std::mutex> lock(control_mutex_);
        accepting_resize_ = false;
        pending_resize_.reset();
    }
    // This diagnostic separates the GUI request/core from native call completion.
    // Real child acknowledgement must come from the child, outside this state.
    ResizeState resize_state() const {
        std::lock_guard<std::mutex> lock(control_mutex_);
        const bool accepting = !finished_ && !close_requested_.load(std::memory_order_acquire) &&
            (!started_ || accepting_resize_);
        return {requested_size_.X, requested_size_.Y, transport_size_.X, transport_size_.Y,
                requested_revision_, transport_revision_, accepting,
                started_ && accepting && requested_revision_ != transport_revision_, session_ ? session_->pid : 0};
    }
    const Screen& screen() const { return parser_.screen; }
    bool uses_host_resize_maps() const { return apply_native_maps_; }
    // Observe one host-generated transaction independently of parser state.
    void observe_native_resize_map() {
        if (started_ || native_map_) throw std::logic_error("Resize map observation must be initialized before launch");
        const auto token = create_metadata_token();
        native_map_.emplace(token);
        native_map_token_ = token;
    }
    const tf_conpty::NativeResizeMap* observed_native_resize_map() const {
        return native_map_ && native_map_->record() ? &*native_map_->record() : nullptr;
    }
    // Explicit resize-trace diagnostic. The capture is bounded and read on the
    // Qt thread; enabling it never changes the terminal or transport state.
    void enable_transport_capture(size_t limit = 65536) {
        transport_capture_limit_ = (std::min)(limit, static_cast<size_t>(65536));
        transport_capture_.clear();
        transport_consumed_ = 0;
    }
    unsigned long long transport_consumed() const { return transport_consumed_; }
    std::string transport_capture(size_t offset = 0) const {
        if (offset >= transport_capture_.size()) return {};
        return transport_capture_.substr(offset);
    }
    bool cursor_visible() const { return parser_.cursor_visible(); }
    bool application_cursor_keys() const { return parser_.application_cursor_keys(); }
    bool running() const { return started_ && !finished_ && !close_requested_.load(std::memory_order_acquire); }
    bool finished() const { return finished_; }
    bool natural_exit() const { return finished_ && natural_exit_; }
    bool cleanup_verified() const { return finished_ && cleanup_verified_; }
    DWORD exit_code() const { return exit_code_; }
    FILETIME exit_time() const { return finished_ ? completion_.exit_time : FILETIME{}; }
    DWORD active_processes_after() const { return finished_ ? completion_.active_processes : MAXDWORD; }
    unsigned long long received_bytes() const { return finished_ ? completion_.output_bytes : 0; }
    bool output_eof() const { return finished_ && completion_.output_eof; }
    InputQueue::Snapshot input_state() const { return input_ ? input_->snapshot() : InputQueue::Snapshot{}; }
    OutputQueue::Snapshot output_state() const { return output_.snapshot(); }
    const QString& error() const { return error_; }
    QString configuration_identity() const {
        return QStringLiteral("cpp-core / qt-widgets / ") +
            QString::fromLatin1(session_ ? session_->backend_identity() : "bundled-conpty-not-loaded") +
            QStringLiteral(" / %1x%2").arg(parser_.screen.width()).arg(parser_.screen.height());
    }
};

} // namespace termforge::qt
