// Qt terminal geometry follows the current font; semantics stay in the model.
#pragma once

#include "terminal_session.hpp"
#include "clipboard_writer.hpp"
#include <QScopeGuard>
#include "clipboard_reader.hpp"
#include "cell_text_paint.hpp"
#include "../../experiments/conpty/upstream/termforge_mouse_bytes.hpp"
#include "../../experiments/shell/paste.hpp"
#include "../../experiments/core/display_cursor.hpp"
#include "../../experiments/core/history_view.hpp"
#include "../../experiments/core/text_selection.hpp"
#include "../../experiments/core/text_search.hpp"
#include "../../experiments/shell/keyboard.hpp"
#include <QEvent>
#include <QCoreApplication>
#include <QCloseEvent>
#include <QFontDatabase>
#include <QFrame>
#include <QLineEdit>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QStyle>
#include <QTimer>
#include <QFontMetricsF>
#include <QApplication>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QInputMethod>
#include <QKeyEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QPointer>
#include <QMenu>
#include <QContextMenuEvent>
#include <QShortcut>
#include <QMouseEvent>
#include "emoji_selection.hpp"
#include "word_selection.hpp"
#include <QResizeEvent>
#include <QScrollBar>
#include <QStyle>
#include <QShowEvent>
#include <QStyleHints>
#include <QPainter>
#include <QWheelEvent>
#include <QtMath>
#include <QWidget>
#include <array>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>

namespace termforge::qt {

// Inject a line count (0 disables), a page, or a failed native wheel query
// without changing the host setting.
struct WheelSettingForTest {
    enum class Kind { line_count, page, query_failure };
    Kind kind = Kind::line_count;
    int lines = 0;
};

class TerminalWidget final : public QWidget {
    SessionModel& model_;
    CellTextPainter::Observer paint_observer_;
    tf_shell::KeyboardEncoder keyboard_;
    bool ctrl_t_prefix_ = false;
    // Every widget owns its page and selection; row identities are never shared
    // with another session. Hits resolve the last painted page, not a newer row.
    HistoryViewport viewport_;
    QScrollBar* history_scrollbar_ = nullptr;
    int scrollbar_extent_ = 0;
    bool updating_scrollbar_ = false;
    bool scrollbar_reserved_ = false;
    static inline bool scrollbar_enabled_for_test_ = true;
    std::optional<ViewSnapshot> painted_page_;
    // First painted display row inside the page and the page-relative display
    // caret. The protocol cursor itself is never moved by this widget.
    size_t painted_row_offset_ = 0;
    uint64_t painted_anchor_ = 0;
    int display_cursor_row_ = -1;
    int display_cursor_column_ = 0;
    TextSelection selection_;
    std::optional<TextPosition> selection_anchor_;
    QPointF selection_press_point_;
    std::optional<QPoint> last_mouse_cell_;
    bool reporting_left_ = false;
    std::optional<quint64> double_click_time_;
    QPointF double_click_point_;
    QFrame* find_panel_ = nullptr;
    bool find_over_alternate_ = false;
    std::optional<QSize> find_grid_before_close_;
    bool reopening_find_ = false;
    SearchDirection initial_find_direction_ = SearchDirection::previous;
    QLineEdit* find_query_ = nullptr;
    QLabel* find_status_ = nullptr;
    QCheckBox* find_case_ = nullptr;
    QPushButton* find_previous_ = nullptr;
    QPushButton* find_next_ = nullptr;
    QPushButton* find_close_ = nullptr;
    TextSearch find_search_;
    std::optional<SearchMatch> find_current_;
    size_t find_current_index_ = 0;
    bool find_last_wrapped_ = false;
    uint64_t find_generation_ = 0;
    std::array<uint64_t, 3> find_revision_{};
    std::array<uint64_t, 3> document_revision() const {
        const auto& screen = model_.screen();
        return {screen.buffer_epoch(), screen.order_revision(), screen.content_revision()};
    }
    int find_interval_ms_ = 0;
    QTimer find_timer_;
    std::optional<int64_t> repeat_find_steps_;
    QTimer selection_autoscroll_timer_;
    bool selecting_ = false;
    QPointF selection_pointer_;
    int selection_autoscroll_direction_ = 0;
    int selection_autoscroll_ticks_ = 0;
    std::unique_ptr<ClipboardWriter> clipboard_;
    std::unique_ptr<ClipboardReader> clipboard_reader_;
    ClipboardWrite last_copy_;
    QString copy_notice_;
    QString paste_notice_;
    std::thread paste_read_thread_;
    bool paste_reading_ = false;
    std::shared_ptr<tf_shell::PasteTransfer> paste_transfer_;
    std::optional<bool> paste_dialog_auto_confirm_;
    unsigned long long paste_target_ = 0;
    static constexpr int margin = 8;
    int cell_width_ = 9;
    int cell_height_ = 19;
    bool grid_ready_ = false;
    // Uncommitted input-method composition. Commits go to the session as UTF-8;
    // cancelling is simply an empty preedit, so no partial text is ever written.
    QString preedit_;
    QRect last_composing_cell_;
    bool input_method_closing_ = false;
    // Whole wheel detents only; the remainder is retained like the Win32
    // history path. A browsing page is projected from its source anchor.
    int wheel_remainder_ = 0;
    std::optional<WheelSettingForTest> wheel_setting_override_;
    void refresh_metrics() {
        const QFontMetricsF metrics(font());
        cell_width_ = (std::max)(1, qCeil(metrics.horizontalAdvance(QLatin1Char('M'))));
        cell_height_ = (std::max)(1, qCeil(metrics.height()) + 2);
    }
    void fit_find_controls() {
        if (!find_panel_ || find_panel_->isHidden()) return;
        const auto* layout = find_panel_->layout();
        const auto margins = layout->contentsMargins();
        const int gap = layout->spacing();
        // Keep the edit usable on very narrow grids. Enter, F3 and Esc
        // remain available even where the corresponding buttons cannot fit.
        int remaining = width() - 2 * margin - margins.left() - margins.right() - 8 * cell_width_;
        const auto reserve = [&](int pixels) {
            if (pixels > remaining) return false;
            remaining -= pixels;
            return true;
        };
        const bool close = reserve(find_close_->sizeHint().width() + gap);
        const bool match = reserve(find_case_->sizeHint().width() + gap);
        const bool arrows = reserve(find_previous_->sizeHint().width() + find_next_->sizeHint().width() + 2 * gap);
        find_close_->setVisible(close);
        find_case_->setVisible(match);
        find_previous_->setVisible(arrows);
        find_next_->setVisible(arrows);
        find_status_->setVisible(remaining >= 10 * cell_width_ + gap);
    }
    int find_height() const {
        // Explicit visibility survives tab switches. In the reference layout
        // the editor lost 28 pixels at an 18-pixel cell height. Round once in
        // logical pixels, then let the remaining height determine whole rows.
        if (!find_panel_ || find_panel_->isHidden()) return 0;
        return (std::max)(find_panel_->minimumSizeHint().height(), qRound(cell_height_ * 28.0 / 18.0));
    }
    void synchronize_grid() {
        double_click_time_.reset();
        stop_selection_autoscroll();
        selecting_ = false;
        painted_page_.reset();
        selection_anchor_.reset();
        fit_find_controls();
        const int reserved = find_height();
        const int grid_height = height() - margin * 3 - cell_height_ - reserved;
        if (reserved)
            find_panel_->setGeometry(margin, margin + (std::max)(cell_height_, grid_height),
                                     (std::max)(1, width() - margin * 2), reserved);
        const int available = width() - margin * 2 - (scrollbar_reserved_ ? scrollbar_extent_ : 0);
        const int columns = std::clamp(available / cell_width_, 1, 500);
        // In a local alternate buffer Find only clips the editor. Resizing
        // the child here would discard the bottom rows on every toggle.
        find_over_alternate_ = reserved && model_.screen().active_buffer() == ScreenBuffer::alternate;
        const int native_height = grid_height + (find_over_alternate_ ? reserved : 0);
        model_.resize(columns, std::clamp(native_height / cell_height_, 1, 200));
    }
    void update_scrollbar() {
        if (!history_scrollbar_) return;
        if (!scrollbar_enabled_for_test_) {
            history_scrollbar_->hide();
            if (scrollbar_reserved_) { scrollbar_reserved_ = false; synchronize_grid(); }
            return;
        }
        const auto& screen = model_.screen();
        const auto state = viewport_.reconcile(screen);
        updating_scrollbar_ = true;
        history_scrollbar_->setRange(0, static_cast<int>((std::min)(state.maximum_top, size_t{INT_MAX})));
        history_scrollbar_->setPageStep((std::max)(1, screen.height()));
        history_scrollbar_->setSingleStep(1);
        history_scrollbar_->setValue(static_cast<int>((std::min)(state.top, size_t{INT_MAX})));
        const int bottom = find_height() ? find_panel_->y() : height() - margin;
        history_scrollbar_->setGeometry(width() - margin - scrollbar_extent_, margin,
                                        scrollbar_extent_, (std::max)(1, bottom - margin));
        const bool should_reserve = state.maximum_top > 0;
        history_scrollbar_->setVisible(should_reserve);
        updating_scrollbar_ = false;
        if (should_reserve != scrollbar_reserved_) {
            scrollbar_reserved_ = should_reserve;
            synchronize_grid();
        }
    }
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        synchronize_grid();
        update_scrollbar();
    }
    void showEvent(QShowEvent* event) override {
        QWidget::showEvent(event);
        synchronize_grid();
    }
    void changeEvent(QEvent* event) override {
        QWidget::changeEvent(event);
        if (grid_ready_ && (event->type() == QEvent::FontChange || event->type() == QEvent::ApplicationFontChange)) {
            refresh_metrics();
            synchronize_grid();
        }
    }
    static QColor colour(int index, bool foreground) {
        static const std::array<QColor, 16> palette{
            QColor(20, 24, 28), QColor(205, 73, 74), QColor(145, 185, 89), QColor(221, 190, 90),
            QColor(89, 155, 218), QColor(187, 123, 205), QColor(83, 179, 184), QColor(216, 222, 228),
            QColor(100, 108, 117), QColor(239, 112, 112), QColor(179, 220, 122), QColor(246, 218, 121),
            QColor(128, 188, 240), QColor(217, 158, 234), QColor(124, 214, 220), QColor(247, 249, 250)
        };
        if (index >= 0 && index < 16) return palette[static_cast<size_t>(index)];
        const auto rgb = foreground ? default_foreground : default_background;
        return QColor(rgb.red, rgb.green, rgb.blue);
    }
    static std::pair<QColor, QColor> cell_colours(const Style& style) {
        int index = style.fg;
        if (style.bold && index >= 0 && index < 8) index += 8;
        auto ink = colour(index, true);
        auto paper = colour(style.bg, false);
        if (style.reverse) std::swap(ink, paper);
        if (style.dim)
            ink = QColor((ink.red() + paper.red()) / 2, (ink.green() + paper.green()) / 2,
                         (ink.blue() + paper.blue()) / 2);
        return {ink, paper};
    }
    void closeEvent(QCloseEvent* event) override {
        cancel_composition_for_close();
        keyboard_.reset();
        stop_selection_autoscroll();
        selecting_ = false;
        selection_anchor_.reset();
        model_.close();
        QWidget::closeEvent(event);
    }
    bool event(QEvent* event) override {
        if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide ||
            event->type() == QEvent::UngrabMouse) {
            stop_selection_autoscroll();
            selecting_ = false;
            selection_anchor_.reset();
        }
        if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide) {
            double_click_time_.reset();
            keyboard_.reset();
            ctrl_t_prefix_ = false;
            cancel_repeat_find();
            reporting_left_ = false;
            last_mouse_cell_.reset();
            // Focus transfer ends this widget's preview. A provider may still deliver
            // a final commit to a live tab during the transfer.
            if (!preedit_.isEmpty()) { preedit_.clear(); update(); }
        }
        // QWidget normally consumes Tab and Backtab for focus traversal.
        if (event->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Tab ||
                (key->key() == Qt::Key_Backtab && key->modifiers() == Qt::ShiftModifier)) {
                keyPressEvent(key);
                return key->isAccepted();
            }
        }
        const bool handled = QWidget::event(event);
        if (grid_ready_ && event->type() == QEvent::DevicePixelRatioChange) {
            refresh_metrics();
            synchronize_grid();
        }
        return handled;
    }
    enum class MouseHit { press, nearest, cell };
    std::optional<TextPosition> selection_position(QPointF point, MouseHit hit) const {
        if (!painted_page_ || painted_page_->lines.empty()) return std::nullopt;
        const int visible = static_cast<int>(painted_page_->lines.size() - painted_row_offset_);
        if (visible <= 0) return std::nullopt;
        const int row = std::clamp(qFloor((point.y() - margin) / cell_height_), 0, visible - 1);
        const size_t display_row = painted_row_offset_ + static_cast<size_t>(row);
        const auto& line = painted_page_->lines[display_row];
        const qreal cell_x = (point.x() - margin) / cell_width_;
        const int cell = qFloor(cell_x);
        int column = std::clamp(qFloor(cell_x + (hit == MouseHit::nearest ? 0.5 : 0.0)),
                                0, static_cast<int>(painted_page_->mapping.columns()));
        // A two-cell glyph has two caret positions. The midpoint belongs to
        // the trailing half on both press and drag, independent of direction.
        if (hit != MouseHit::cell && cell >= 0 && static_cast<size_t>(cell) < line.size()) {
            if (line[cell].width == 2) column = cell;
            else if (line[cell].width == 0) column = cell + 1;
        }
        return painted_page_->mapping.hit(TextDocument(model_.screen()),
            display_row, static_cast<size_t>(column),
            ViewAffinity::leading, painted_page_->mapping.layout_revision());
    }
    bool select_clicked_word(QPointF point) {
        // Emoji use the glyph underneath the pointer. Word selection starts
        // at the text caret, which can be beyond that glyph in the same pixel.
        const TextDocument document(model_.screen());
        const auto position = selection_position(point, MouseHit::cell);
        auto range = position ? emoji_at(document, *position) : std::nullopt;
        if (!range) {
            const auto caret = selection_position(point, MouseHit::nearest);
            if (caret) range = word_at_caret(document, *caret);
        }
        return range && selection_.set(document, *range);
    }
    void extend_selection(QPointF point) {
        const TextDocument document(model_.screen());
        // When the pointer returns to its press pixel, resolve the same side
        // of the cell. A stationary press/release must leave an empty range.
        const auto position = selection_position(point, point == selection_press_point_ ? MouseHit::press : MouseHit::nearest);
        if (!selection_anchor_ || !document.valid(*selection_anchor_) || !position) {
            selection_anchor_.reset(); return;
        }
        selection_.set(document, {*selection_anchor_, *position});
        update();
    }
    void set_paste_notice(const QString& text) {
        paste_notice_ = text;
        update();
    }
    void finish_paste_read(ClipboardRead result) {
        const auto finish_read = qScopeGuard([this] { paste_reading_ = false; });
        if (paste_read_thread_.joinable()) paste_read_thread_.join();
        if (result.status == ClipboardRead::Status::empty) {
            set_paste_notice(QStringLiteral("Paste: clipboard empty"));
            return;
        }
        if (result.status == ClipboardRead::Status::failure) {
            set_paste_notice(QStringLiteral("Paste failed: ") + QString::fromStdString(result.error));
            return;
        }
        if (!model_.running() || model_.resize_state().child_pid != paste_target_) {
            set_paste_notice(QStringLiteral("Paste failed: target session changed or closed"));
            paste_target_ = 0;
            return;
        }
        tf_shell::PreparedPaste prepared;
        try {
            prepared = tf_shell::prepare_paste(result.text);
        } catch (const std::exception& error) {
            set_paste_notice(QStringLiteral("Paste failed: ") + QString::fromUtf8(error.what()));
            return;
        }
        bool confirmed = true;
        if (prepared.confirmation_required && paste_dialog_auto_confirm_) {
            confirmed = *paste_dialog_auto_confirm_;
        } else if (prepared.confirmation_required) {
            QMessageBox box(QMessageBox::Question, QStringLiteral("Paste"),
                            QStringLiteral("Paste multi-line text into this terminal?"),
                            QMessageBox::NoButton, this);
            QAbstractButton* accept = box.addButton(QStringLiteral("Paste"), QMessageBox::AcceptRole);
            box.addButton(QStringLiteral("Cancel"), QMessageBox::RejectRole);
            box.setDefaultButton(qobject_cast<QPushButton*>(accept));
            box.exec();
            // QMessageBox::exec() returns the clicked standard button, not a
            // QDialog::DialogCode, so classify the real user choice by the
            // clicked button's role instead of comparing against QDialog codes.
            QAbstractButton* clicked = box.clickedButton();
            confirmed = clicked && box.buttonRole(clicked) == QMessageBox::AcceptRole;
            if (QWidget* top = window()) {
                top->activateWindow();
                top->raise();
            }
            setFocus(Qt::OtherFocusReason);
            QApplication::processEvents();
            if (!confirmed) {
                set_paste_notice(QStringLiteral("Paste cancelled"));
                return;
            }
        }
        if (!model_.running()) {
            set_paste_notice(QStringLiteral("Paste failed: no active terminal"));
            return;
        }
        if (!paste_target_ || model_.resize_state().child_pid != paste_target_) {
            set_paste_notice(QStringLiteral("Paste failed: target session changed or closed"));
            return;
        }
        try {
            auto transfer = std::make_shared<tf_shell::PasteTransfer>(
                paste_target_, std::move(prepared), confirmed, model_.bracketed_paste());
            // Use the application as the dispatch context. A tab can disappear
            // while its input writer is finishing, so dereference it only on the GUI thread.
            transfer->on_finished([self = QPointer<TerminalWidget>(this),
                                   completed = std::weak_ptr<tf_shell::PasteTransfer>(transfer)] {
                QMetaObject::invokeMethod(qApp, [self, completed] {
                    if (self && self->paste_transfer_ && self->paste_transfer_ == completed.lock())
                        self->finish_paste_write();
                }, Qt::QueuedConnection);
            });
            if (!model_.begin_paste(transfer)) {
                set_paste_notice(QStringLiteral("Paste failed: input unavailable"));
                return;
            }
            paste_transfer_ = std::move(transfer);
        } catch (const std::exception& error) {
            set_paste_notice(QStringLiteral("Paste failed: ") + QString::fromUtf8(error.what()));
            return;
        }
    }
    void finish_paste_write() {
        const auto progress = paste_transfer_->progress();
        if (progress.state == tf_shell::PasteState::completed) set_paste_notice(QStringLiteral("Pasted"));
        else if (progress.state == tf_shell::PasteState::cancelled) set_paste_notice(QStringLiteral("Paste cancelled"));
        else set_paste_notice(QStringLiteral("Paste failed: ") + QString::fromStdString(progress.error));
        paste_transfer_.reset();
    }
    void initiate_paste() {
        if (paste_reading_ || paste_transfer_) {
            set_paste_notice(QStringLiteral("Paste busy"));
            return;
        }
        if (!model_.running()) {
            set_paste_notice(QStringLiteral("Paste failed: no active terminal"));
            return;
        }
        paste_target_ = model_.resize_state().child_pid;
        if (!paste_target_) {
            set_paste_notice(QStringLiteral("Paste failed: no active terminal"));
            return;
        }
        set_paste_notice(QStringLiteral("Reading clipboard"));
        paste_reading_ = true;
        if (paste_read_thread_.joinable()) paste_read_thread_.join();
        const quintptr owner = static_cast<quintptr>(winId());
        ClipboardReader* reader = clipboard_reader_.get();
        QPointer<TerminalWidget> self(this);
        paste_read_thread_ = std::thread([reader, owner, self] {
            ClipboardRead value = reader ? reader->read(owner) : ClipboardRead{
                ClipboardRead::Status::failure, {}, "no clipboard reader"};
            QMetaObject::invokeMethod(qApp, [self, value = std::move(value)] {
                if (self) self->finish_paste_read(std::move(value));
            }, Qt::QueuedConnection);
        });
    }
    ClipboardWrite copy_selection_to_clipboard() {
        const TextDocument document(model_.screen());
        const auto copied = selection_.copy(document, 4 * 1024 * 1024);
        ClipboardWrite result;
        if (copied.status == SelectionCopyStatus::empty) {
            result = {ClipboardWrite::Status::empty, {}};
            copy_notice_ = QStringLiteral("Nothing selected");
        } else if (copied.status == SelectionCopyStatus::invalidated) {
            result = {ClipboardWrite::Status::invalidated, "selection changed"};
            copy_notice_ = QStringLiteral("Copy failed: selection changed");
        } else if (copied.status == SelectionCopyStatus::limit_exceeded) {
            result = {ClipboardWrite::Status::limit_exceeded, "copy exceeds limit"};
            copy_notice_ = QStringLiteral("Copy failed: selection too large");
        } else {
            const QString utf8 = QString::fromUtf8(copied.text.data(), static_cast<qsizetype>(copied.text.size()));
            const std::u16string text = utf8.toStdU16String();
            if (text.size() > 1024 * 1024) {
                result = {ClipboardWrite::Status::limit_exceeded, "clipboard UTF-16 limit"};
                copy_notice_ = QStringLiteral("Copy failed: selection too large");
            } else {
                result = clipboard_ ? clipboard_->write(text) : ClipboardWrite{};
                if (result.status == ClipboardWrite::Status::ok) {
                    copy_notice_ = QStringLiteral("Copied");
                } else if (result.status == ClipboardWrite::Status::empty) {
                    copy_notice_ = QStringLiteral("Nothing selected");
                } else {
                    copy_notice_ = QStringLiteral("Copy failed: ") +
                        QString::fromStdString(result.error.empty() ? "clipboard error" : result.error);
                }
            }
        }
        last_copy_ = result;
        update();
        return result;
    }
    // Match the observed number of downward steps from the initial font.
    // The bundled font has its own metrics. Its point size is independent
    // of the reference application's widget font and pixel line pitch.
    static constexpr int default_font_points = 11;
    static constexpr int minimum_font_points = default_font_points - 9;
    bool can_zoom_out() const { return font().pointSizeF() - 1.0 >= minimum_font_points; }
    void zoom(int step) {
        if (step < 0 && !can_zoom_out()) return;
        auto adjusted = font();
        adjusted.setPointSizeF(adjusted.pointSizeF() + step);
        setFont(adjusted);
    }
    void contextMenuEvent(QContextMenuEvent* event) override {
        cancel_repeat_find();
        QMenu menu(this);
        QAction* copy = menu.addAction(QStringLiteral("Copy"));
        copy->setEnabled(selection_.range().has_value());
        QAction* paste = menu.addAction(QStringLiteral("Paste"));
        paste->setEnabled(model_.running() && !paste_reading_ && !paste_transfer_);
        menu.addSeparator();
        QAction* find = menu.addAction(QStringLiteral("&Find...\tCtrl+Shift+F"));
        find->setEnabled(model_.running());
        menu.addSeparator();
        QAction* zoom_in = menu.addAction(QStringLiteral("Zoom In"));
        zoom_in->setEnabled(model_.running());
        QAction* zoom_out = menu.addAction(QStringLiteral("Zoom Out"));
        zoom_out->setEnabled(model_.running() && can_zoom_out());
        QAction* chosen = menu.exec(event->globalPos());
        if (chosen == copy) copy_selection_to_clipboard();
        else if (chosen == paste) initiate_paste();
        else if (chosen == find && model_.running()) open_find();
        else if (chosen == zoom_in) zoom(1);
        else if (chosen == zoom_out) zoom(-1);
        event->accept();
    }
    void stop_selection_autoscroll() {
        selection_autoscroll_timer_.stop();
        selection_autoscroll_direction_ = 0;
    }
    void update_selection_autoscroll(QPointF point) {
        selection_pointer_ = point;
        const int top = margin;
        const int bottom = margin + model_.screen().height() * cell_height_;
        const int direction = point.y() < top ? -1 : point.y() >= bottom ? 1 : 0;
        if (!direction) { stop_selection_autoscroll(); return; }
        selection_autoscroll_direction_ = direction;
        if (!selection_autoscroll_timer_.isActive()) {
            selection_autoscroll_ticks_ = 0;
            selection_autoscroll_timer_.start(40);
        }
    }
    void selection_autoscroll_tick() {
        if (!selecting_ || !selection_anchor_ || !selection_autoscroll_direction_) { stop_selection_autoscroll(); return; }
        const auto& screen = model_.screen();
        const auto before = viewport_.reconcile(screen).top;
        viewport_.scroll_by(screen, selection_autoscroll_direction_);
        const auto after = viewport_.reconcile(screen).top;
        if (after == before) { stop_selection_autoscroll(); return; }
        ++selection_autoscroll_ticks_;
        refresh_painted_page(screen);
        update_scrollbar();
        const int visible_bottom = margin + static_cast<int>(screen.height()) * cell_height_;
        const QPointF edge(selection_pointer_.x(),
            selection_autoscroll_direction_ < 0 ? margin : visible_bottom - 1);
        extend_selection(edge);
        update();
    }
    bool within_double_click_distance(QPointF point) const {
        const QPointF delta = point - double_click_point_;
        const int distance = QGuiApplication::styleHints()->mouseDoubleClickDistance();
        return qAbs(delta.x()) <= distance && qAbs(delta.y()) <= distance;
    }
    QPoint mouse_cell(QPointF position) const {
        return {1 + qFloor((position.x() - margin) / cell_width_),
                1 + qFloor((position.y() - margin) / cell_height_)};
    }
    bool mouse_reporting_active() const {
        const auto& mode = model_.mouse_reporting();
        return model_.running() && mode.active() && (mode.sgr || model_.uses_host_resize_maps());
    }
    void send_mouse_report(int button, QPoint cell, bool release, bool move,
                           Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        const auto& mode = model_.mouse_reporting();
        auto bytes = mode.encode(button, cell.x(), cell.y(), release, move,
                                 modifiers.testFlag(Qt::ShiftModifier), modifiers.testFlag(Qt::ControlModifier));
        if (bytes.empty()) return;
        if (!mode.sgr) bytes = termforge::conpty::frame_legacy_mouse(bytes);
        if (move && button == 3) model_.send_hover(bytes);
        else model_.send(bytes);
    }
    // The active application owns live left-button gestures. History
    // browsing and a selection already in progress remain local.
    bool report_mouse(QMouseEvent* event) {
        const bool move = event->type() == QEvent::MouseMove;
        const bool release = event->type() == QEvent::MouseButtonRelease;
        const bool left = !move || event->buttons().testFlag(Qt::LeftButton);
        const bool supported_button = move ? event->buttons() == Qt::NoButton || event->buttons() == Qt::LeftButton
                                           : event->button() == Qt::LeftButton;
        if (!mouse_reporting_active() || !supported_button) return false;
        const auto supported = Qt::ShiftModifier | Qt::AltModifier | Qt::ControlModifier;
        if (!reporting_left_ && ((event->modifiers() & ~supported) || !preedit_.isEmpty() ||
                                 !viewport_.following() || selection_anchor_ || release || (move && left)))
            return false;
        const auto& screen = model_.screen();
        QPoint cell = mouse_cell(event->position());
        if (cell.x() < 1 || cell.x() > screen.width() || cell.y() < 1 || cell.y() > screen.height()) {
            if (!reporting_left_) return false;
            cell.setX(std::clamp(cell.x(), 1, static_cast<int>(screen.width())));
            cell.setY(std::clamp(cell.y(), 1, static_cast<int>(screen.height())));
        }
        if (!move && !release) {
            setFocus(Qt::MouseFocusReason);
            stop_selection_autoscroll();
            selection_anchor_.reset();
            selecting_ = false;
            double_click_time_.reset();
            reporting_left_ = true;
        }
        if (!move || last_mouse_cell_ != cell)
            send_mouse_report(left ? 0 : 3, cell, release, move, event->modifiers());
        last_mouse_cell_ = cell;
        if (release) reporting_left_ = false;
        event->accept();
        return true;
    }
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        // Qt substitutes this event for the second press.
        mousePressEvent(event);
    }
    void mousePressEvent(QMouseEvent* event) override {
        cancel_repeat_find();
        if (report_mouse(event)) return;
        const auto double_click = double_click_time_;
        double_click_time_.reset();
        if (event->button() != Qt::LeftButton || event->modifiers() != Qt::NoModifier || !preedit_.isEmpty()) {
            QWidget::mousePressEvent(event); return;
        }
        setFocus(Qt::MouseFocusReason);
        stop_selection_autoscroll();
        selecting_ = false;
        selection_.clear();
        selection_press_point_ = event->position();
        selection_anchor_ = selection_position(selection_press_point_, MouseHit::press);
        selecting_ = selection_anchor_.has_value();
        if (selecting_ && event->type() == QEvent::MouseButtonDblClick) {
            double_click_time_ = event->timestamp();
            double_click_point_ = event->position();
            if (select_clicked_word(event->position())) {
                selection_anchor_.reset();
                selecting_ = false;
                update(); event->accept(); return;
            }
        } else if (selecting_ && double_click && within_double_click_distance(event->position()) &&
                   event->timestamp() - *double_click <= static_cast<quint64>(QApplication::doubleClickInterval())) {
            const TextDocument document(model_.screen());
            const auto row = document.index_of(selection_anchor_->line_id);
            if (row && selection_.select_line(document, *row)) {
                selection_anchor_.reset();
                selecting_ = false;
                update(); event->accept(); return;
            }
        }
        update();
        event->setAccepted(selection_anchor_.has_value());
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (report_mouse(event)) return;
        if (double_click_time_ && !within_double_click_distance(event->position()))
            double_click_time_.reset();
        if (!selection_anchor_ || !event->buttons().testFlag(Qt::LeftButton)) {
            QWidget::mouseMoveEvent(event); return;
        }
        extend_selection(event->position());
        update_selection_autoscroll(event->position());
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (report_mouse(event)) return;
        if (event->button() != Qt::LeftButton || !selection_anchor_) {
            QWidget::mouseReleaseEvent(event); return;
        }
        extend_selection(event->position());
        stop_selection_autoscroll();
        selecting_ = false;
        selection_anchor_.reset();
        event->accept();
    }
    int64_t wheel_step_rows() const {
        if (wheel_setting_override_) {
            switch (wheel_setting_override_->kind) {
            case WheelSettingForTest::Kind::line_count:
                return wheel_setting_override_->lines > 0 ? wheel_setting_override_->lines : 0;
            case WheelSettingForTest::Kind::page:
                return (std::max)(int64_t{1}, static_cast<int64_t>(model_.screen().height()) - 1);
            case WheelSettingForTest::Kind::query_failure:
                return 3;
            }
        }
#ifdef Q_OS_WIN
        // Read the native setting per event. Keep the three-line fallback
        // on failure and overlap successive pages by one row.
        UINT lines = 3;
        if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) return 3;
        if (lines == WHEEL_PAGESCROLL)
            return (std::max)(int64_t{1}, static_cast<int64_t>(model_.screen().height()) - 1);
        return static_cast<int64_t>(lines);
#else
        const int lines = QGuiApplication::styleHints()->wheelScrollLines();
        return lines > 0 ? lines : 0;
#endif
    }
    void wheelEvent(QWheelEvent* event) override {
        if (!isVisible() || !model_.running() || !grid_ready_) {
            QWidget::wheelEvent(event); return;
        }
        const int delta = event->angleDelta().y();
        if (delta == 0) {
            QWidget::wheelEvent(event); return;
        }
        cancel_repeat_find();
        if (mouse_reporting_active() && viewport_.following() && preedit_.isEmpty() &&
            event->modifiers() == Qt::NoModifier && event->buttons() == Qt::NoButton) {
            const auto cell = mouse_cell(event->position());
            const auto& screen = model_.screen();
            if (cell.x() >= 1 && cell.x() <= screen.width() && cell.y() >= 1 && cell.y() <= screen.height()) {
                // The application receives one report per vertical wheel event, including a partial detent.
                send_mouse_report(delta > 0 ? 64 : 65, cell, false, false);
                event->accept();
                return;
            }
        }
        wheel_remainder_ += delta;
        const int detents = wheel_remainder_ / 120;
        wheel_remainder_ %= 120;
        if (detents) {
            const int64_t step = wheel_step_rows();
            if (step > 0) {
                viewport_.scroll_by(model_.screen(), -static_cast<int64_t>(detents) * step);
                update_scrollbar();
                update();
            }
        }
        event->accept();
    }
    void scroll_history_top() {
        viewport_.scroll_to(model_.screen(), 0);
        update_scrollbar();
        update();
    }
    void scroll_history_bottom() {
        viewport_.bottom(model_.screen());
        update_scrollbar();
        update();
    }
    static uint32_t terminal_virtual_key(int key) {
        if (key >= Qt::Key_F1 && key <= Qt::Key_F12)
            return VK_F1 + static_cast<uint32_t>(key - Qt::Key_F1);
        switch (key) {
        case Qt::Key_Left: return VK_LEFT;
        case Qt::Key_Up: return VK_UP;
        case Qt::Key_Right: return VK_RIGHT;
        case Qt::Key_Down: return VK_DOWN;
        case Qt::Key_Home: return VK_HOME;
        case Qt::Key_End: return VK_END;
        case Qt::Key_Insert: return VK_INSERT;
        case Qt::Key_Delete: return VK_DELETE;
        case Qt::Key_PageUp: return VK_PRIOR;
        case Qt::Key_PageDown: return VK_NEXT;
        default: return 0;
        }
    }
    static bool terminal_alt_text(const QKeyEvent& event) {
        // Only forward text from observed unbound Alt keys in the default profile.
        // Keys bound to window actions also carry printable QKeyEvent text.
        if (event.modifiers() != Qt::AltModifier) return false;
        const auto text = event.text();
        if (text.size() != 1 || text.front().unicode() > 0x7e || text.front().toUpper().unicode() != event.key())
            return false;
        switch (event.key()) {
        case Qt::Key_A: case Qt::Key_C: case Qt::Key_E: case Qt::Key_F: case Qt::Key_H:
        case Qt::Key_I: case Qt::Key_J: case Qt::Key_K: case Qt::Key_L: case Qt::Key_Q:
        case Qt::Key_U: case Qt::Key_V: case Qt::Key_X: case Qt::Key_Y: case Qt::Key_Z:
        case Qt::Key_8: case Qt::Key_9:
        case Qt::Key_QuoteLeft: case Qt::Key_Minus: case Qt::Key_Equal: case Qt::Key_Backslash:
        case Qt::Key_Comma: case Qt::Key_Period: case Qt::Key_Slash: return true;
        default: return false;
        }
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (!isVisible() || !hasFocus()) {
            keyboard_.reset(); event->ignore(); return;
        }
        if (!model_.running()) {
            keyboard_.reset();
            // Report the unavailable target even for an uncommitted high unit.
            model_.send(std::string{});
            event->ignore(); return;
        }
        const auto key_code = event->key();
        const bool modifier_only = key_code == Qt::Key_Control || key_code == Qt::Key_Shift ||
            key_code == Qt::Key_Alt || key_code == Qt::Key_Meta || key_code == Qt::Key_AltGr;
        const bool repeat = key_code == Qt::Key_F3 && (event->modifiers() == Qt::AltModifier ||
            event->modifiers() == (Qt::AltModifier | Qt::ShiftModifier));
        // A delayed scan must not move the viewport back into history after
        // a later command or keystroke has returned the session to live input.
        if (!modifier_only && !repeat) cancel_repeat_find();
        // WindTerm reserves Ctrl+T and the next chord in a connected Shell.
        // Bare modifier transitions belong to that chord. Management dialogs
        // associated with the prefix are outside the local terminal surface.
        if (ctrl_t_prefix_) {
            if (!modifier_only) {
                ctrl_t_prefix_ = false;
                update();
            }
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_T && event->modifiers() == Qt::ControlModifier && preedit_.isEmpty()) {
            ctrl_t_prefix_ = true;
            update(); event->accept(); return;
        }
        if (find_panel_ && find_panel_->isVisible() &&
            (event->key() == Qt::Key_F3)) {
            navigate_find(event->modifiers().testFlag(Qt::ShiftModifier) ? SearchDirection::previous : SearchDirection::next);
            event->accept(); return;
        }
        if (repeat) {
            if (preedit_.isEmpty()) repeat_find(event->modifiers().testFlag(Qt::ShiftModifier) ? -1 : 1);
            event->accept(); return;
        }
        if (event->key() == Qt::Key_L && event->modifiers() == Qt::ControlModifier && preedit_.isEmpty()) {
            if (model_.clear_screen()) {
                if (!viewport_.following()) scroll_history_bottom();
                event->accept();
            } else event->ignore();
            return;
        }
        if ((key_code == Qt::Key_Equal || key_code == Qt::Key_Minus) &&
            event->modifiers() == Qt::ControlModifier && preedit_.isEmpty()) {
            zoom(key_code == Qt::Key_Equal ? 1 : -1);
            event->accept(); return;
        }
        if (event->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier) &&
            event->key() == Qt::Key_F) {
            open_find(); event->accept(); return;
        }
        if (event->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier) &&
            event->key() == Qt::Key_V) {
            initiate_paste(); event->accept(); return;
        }
        if (event->modifiers() == Qt::ShiftModifier && event->key() == Qt::Key_Insert) {
            initiate_paste(); event->accept(); return;
        }
        // Shift+Delete copies a selection without editing the terminal.
        if ((event->key() == Qt::Key_C && event->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier)) ||
            (event->key() == Qt::Key_Insert && event->modifiers() == Qt::ControlModifier) ||
            (event->key() == Qt::Key_Delete && event->modifiers() == Qt::ShiftModifier)) {
            copy_selection_to_clipboard();
            event->accept();
            return;
        }
        // Reading-history controls follow the existing Win32 behavior: wheel
        // and Ctrl+Shift+Home/End browse retained rows; any ordinary terminal
        // input returns to the live bottom before it is encoded.
        if (event->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier) &&
            event->key() == Qt::Key_Home) {
            scroll_history_top(); event->accept(); return;
        }
        if (event->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier) &&
            event->key() == Qt::Key_End) {
            scroll_history_bottom(); event->accept(); return;
        }
        // The modifier presses preceding a local Find or copy shortcut must
        // leave its original history anchor in place.
        if (!modifier_only && !viewport_.following()) scroll_history_bottom();
        std::string bytes;
        auto next = keyboard_;
        bool character_text = false;
        const int key = event->key();
        const auto modifiers = event->modifiers();
        const auto virtual_key = terminal_virtual_key(key);
        const bool single_modifier = modifiers == Qt::ShiftModifier || modifiers == Qt::ControlModifier ||
                                     modifiers == Qt::AltModifier;
        // Keep Find, window close and the Windows keyboard context menu
        // out of the terminal input stream.
        const bool local_function = (modifiers == Qt::AltModifier && key == Qt::Key_F4) ||
                                    (modifiers == Qt::ShiftModifier && key == Qt::Key_F10);
        // These Ctrl-only letters reach the connected terminal in the default WindTerm profile.
        if (modifiers == Qt::ControlModifier && key >= Qt::Key_A && key <= Qt::Key_Z &&
            key != Qt::Key_L && key != Qt::Key_T) {
            bytes.assign(1, static_cast<char>(key - Qt::Key_A + 1));
        } else if (virtual_key && !local_function && (modifiers == Qt::NoModifier || single_modifier)) {
            bytes = tf_shell::KeyboardEncoder::key_down(virtual_key,
                {modifiers == Qt::ShiftModifier, modifiers == Qt::ControlModifier, modifiers == Qt::AltModifier},
                model_.application_cursor_keys()).bytes;
        } else if ((key == Qt::Key_Tab || key == Qt::Key_Backtab) && modifiers == Qt::ShiftModifier) {
            bytes = tf_shell::KeyboardEncoder::key_down(VK_TAB, {true}).bytes;
        } else if (key == Qt::Key_Backspace && single_modifier) {
            bytes.assign(1, '\x7f');
        } else if (terminal_alt_text(*event)) {
            character_text = true;
            bytes = next.character(event->text().front().unicode());
        } else if (virtual_key || modifiers.testFlag(Qt::ControlModifier) || modifiers.testFlag(Qt::AltModifier)) {
            QWidget::keyPressEvent(event); return;
        } else {
            switch (key) {
            case Qt::Key_Return: case Qt::Key_Enter: bytes = "\r"; break;
            case Qt::Key_Escape: bytes = "\x1b"; break;
            case Qt::Key_Backspace: bytes = std::string(1, '\x7f'); break;
            case Qt::Key_Tab: bytes = "\t"; break;
            default:
                if (event->text().isEmpty()) { QWidget::keyPressEvent(event); return; }
                character_text = true;
                for (const auto character : event->text()) {
                    bytes += next.character(character.unicode());
                    // InputQueue rejects this whole packet. Bound temporary
                    // encoding too, without changing the committed encoder.
                    if (bytes.size() > 1024) break;
                }
            }
        }
        if (!character_text) bytes = next.finish() + bytes;
        if (bytes.empty() || model_.send(bytes)) {
            if (!bytes.empty()) input_log(bytes);
            keyboard_ = next;
            event->accept();
        } else event->ignore();
    }
    // Opt-in observation for the input path: records the exact bytes that
    // reached the session so an IME experiment can be checked without guessing.
    static void input_log(const std::string& bytes) {
        static const char* path = std::getenv("TERMFORGE_QT_INPUT_LOG");
        if (path == nullptr) return;
        FILE* stream = std::fopen(path, "ab");
        if (stream == nullptr) return;
        std::fprintf(stream, "{\"bytes\":%d,\"hex\":\"", static_cast<int>(bytes.size()));
        for (const char ch : bytes) std::fprintf(stream, "%02x", static_cast<unsigned char>(ch));
        std::fprintf(stream, "\"}\n");
        std::fclose(stream);
    }
    // The candidate window needs the caret cell, not the widget origin.
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override {
        if (query == Qt::ImCursorRectangle && grid_ready_) {
            const auto& screen = model_.screen();
            const int row = display_cursor_row_ >= 0 ? display_cursor_row_ : screen.row;
            const int column = display_cursor_row_ >= 0 ? display_cursor_column_ : screen.column;
            return QRect(margin + column * cell_width_, margin + row * cell_height_, cell_width_, cell_height_);
        }
        if (query == Qt::ImSurroundingText) return QString();
        if (query == Qt::ImCurrentSelection) return QString();
        if (query == Qt::ImCursorPosition) return 0;
        return QWidget::inputMethodQuery(query);
    }
    // Opt-in observation for the fixed-IME runs: records exactly which kind of
    // input-method event arrived and the UTF-8 bytes it carried. Unset by
    // default so ordinary runs touch no file.
    void ime_log(const char* kind, const QString& text) {
        static const char* path = std::getenv("TERMFORGE_QT_IME_LOG");
        if (path == nullptr) return;
        FILE* stream = std::fopen(path, "ab");
        if (stream == nullptr) return;
        const QByteArray bytes = text.toUtf8();
        const auto& screen = model_.screen();
        const int row = display_cursor_row_ >= 0 ? display_cursor_row_ : screen.row;
        const int column = display_cursor_row_ >= 0 ? display_cursor_column_ : screen.column;
        const QPoint origin = mapToGlobal(QPoint(0, 0));
        std::fprintf(stream, "{\"kind\":\"%s\",\"bytes\":%d,\"utf8\":\"", kind, static_cast<int>(bytes.size()));
        for (const char ch : bytes) std::fprintf(stream, "%02x", static_cast<unsigned char>(ch));
        std::fprintf(stream, "\",\"row\":%d,\"column\":%d,\"caret_x\":%d,\"caret_y\":%d,\"caret_w\":%d,\"caret_h\":%d,\"origin_x\":%d,\"origin_y\":%d}\n",
                     row, column,
                     margin + column * cell_width_, margin + row * cell_height_,
                     cell_width_, cell_height_, origin.x(), origin.y());
        std::fclose(stream);
    }
    void inputMethodEvent(QInputMethodEvent* event) override {
        if (input_method_closing_) {
            // Reset and focus transfer may synchronously produce a final provider commit.
            // The user has already closed this target, so it can no longer accept IME input.
            event->accept();
            return;
        }
        const QString preedit = event->preeditString();
        if (!preedit.isEmpty() || !event->commitString().isEmpty()) {
            ctrl_t_prefix_ = false;
            cancel_repeat_find();
        }
        if (preedit != preedit_) {
            if (!preedit.isEmpty()) ime_log("preedit", preedit);
            else if (!preedit_.isEmpty()) ime_log("cancel", QString());
            preedit_ = preedit;
            last_composing_cell_ = preedit_.isEmpty() ? QRect() : inputMethodQuery(Qt::ImCursorRectangle).toRect();
            update();
        }
        const QString commit = event->commitString();
        if (!commit.isEmpty()) {
            ime_log("commit", commit);
            // Keep the preview when the bounded input queue rejected the commit:
            // the text stays visible instead of silently disappearing.
            if (model_.send(commit.toUtf8())) preedit_.clear();
            update();
        }
        event->accept();
    }
    // The formal Qt path keeps the retained source transaction and paints its
    // independent display projection; only the caret is translated and the
    // protocol cursor/source cells are never moved here. A frame that cannot be
    // projected falls back to the physical viewport page instead of hiding
    // output, so unsupported retained atoms keep the previous visibility.
    void refresh_painted_page(const Screen& screen) {
        painted_page_.reset();
        painted_row_offset_ = 0;
        const auto state = viewport_.reconcile(screen);
        painted_anchor_ = state.anchor;
        display_cursor_row_ = -1;
        display_cursor_column_ = 0;
        const size_t rows = static_cast<size_t>(screen.height());
        const size_t total = screen.retained_size();
        const size_t live_top = state.maximum_top;
        if (!viewport_.following()) {
            // Reading-history pages are projected from the retained source
            // anchor at the current width; this keeps the same source rows when
            // the frame is narrowed/restored while the page is bounded.
            const size_t source_end = (std::min)(total, state.top + 200);
            try {
                auto page = viewport_.project(screen, static_cast<size_t>(screen.width()), rows,
                                              {state.top, 0}, source_end);
                painted_page_ = std::move(page.snapshot);
                painted_row_offset_ = 0;
                display_cursor_row_ = -1;
                display_cursor_column_ = 0;
                return;
            } catch (const std::exception&) {
                // Unsupported retained atoms fall back to the physical history
                // page; clip/pad only the display copy so painting stays bounded.
                auto fallback = viewport_.snapshot(screen);
                for (auto& line : fallback.lines) {
                    if (line.size() < static_cast<size_t>(screen.width()))
                        line.resize(static_cast<size_t>(screen.width()), Cell{});
                    else if (line.size() > static_cast<size_t>(screen.width()))
                        line.resize(static_cast<size_t>(screen.width()));
                }
                painted_page_ = std::move(fallback);
                painted_row_offset_ = 0;
                display_cursor_row_ = -1;
                display_cursor_column_ = 0;
                return;
            }
        }
        if (rows >= 1 && rows <= 200 && total > live_top) {
            // A soft continuation crossing the live-frame boundary needs its
            // logical-line start for a faithful reflow; the projection window
            // is bounded to 200 source rows.
            size_t start = live_top;
            while (start > 0 && live_top - start < 199 &&
                   continues_into(screen.retained_line(start - 1), screen.retained_line(start))) --start;
            if (total - start <= 200) {
                try {
                    auto page = viewport_.project(screen, static_cast<size_t>(screen.width()), 200, {start, 0}, total);
                    if (const auto caret = display_cursor(screen, page.snapshot)) {
                        const size_t first = caret->row >= rows ? caret->row - rows + 1 : 0;
                        painted_page_ = std::move(page.snapshot);
                        painted_row_offset_ = first;
                        display_cursor_row_ = static_cast<int>(caret->row - first);
                        display_cursor_column_ = static_cast<int>(caret->column);
                        return;
                    }
                } catch (const std::exception&) {
                    // Unsupported retained atoms keep the physical page below.
                }
            }
        }
        painted_page_ = viewport_.snapshot(screen);
        display_cursor_row_ = painted_page_->cursor_row;
        display_cursor_column_ = painted_page_->cursor_column;
    }
    void set_find_status(const QString& text) {
        if (find_status_) {
            find_status_->setText(text);
            find_status_->setToolTip(text);
        }
    }
    // A completed rescan can keep the same hit at a different index or
    // with new row versions after a host resize. Never navigate from an
    // expired snapshot, or transfer a highlight to a reused result slot.
    bool reconcile_find_hit(const TextDocument& document) {
        if (!find_current_) return false;
        const auto same_cell = [](TextPosition a, TextPosition b) {
            return a.epoch == b.epoch && a.line_id == b.line_id && a.column == b.column;
        };
        const auto& matches = find_search_.matches();
        const auto same_source = [&](size_t index) {
            return index < matches.size() &&
                   matches[index].leading_bytes == find_current_->leading_bytes &&
                   matches[index].trailing_bytes == find_current_->trailing_bytes &&
                   same_cell(matches[index].range.begin, find_current_->range.begin) &&
                   same_cell(matches[index].range.end, find_current_->range.end);
        };
        auto index = find_current_index_;
        if (!same_source(index)) {
            index = 0;
            while (index < matches.size() && !same_source(index)) ++index;
        }
        if (const auto live = find_search_.match(document, index)) {
            find_current_ = *live;
            find_current_index_ = index;
            return true;
        }
        // A bounded audit may still be rebuilding this part of the results.
        // Retain only the identity for the next step, with no visible range.
        if (find_search_.status() != SearchStatus::running) find_current_.reset();
        return false;
    }
    TextPosition find_anchor() {
        const auto& screen = model_.screen();
        const auto state = viewport_.reconcile(screen);
        const size_t total = screen.retained_size();
        const size_t row = total ? (std::min)(state.top, total - 1) : 0;
        const auto& line = screen.retained_line(row);
        return {line.id, line.version, 0, screen.buffer_epoch()};
    }
    void reveal_find(const SearchMatch& hit) {
        const auto& screen = model_.screen();
        const auto rank = screen.locate(hit.range.begin.line_id);
        if (!rank) return;
        const size_t rows = static_cast<size_t>(screen.height());
        const auto visible = [&] {
            // A projected history row can occupy several display rows. Check
            // the live mapping before deciding that the target is on screen.
            if (!painted_page_ || painted_anchor_ != viewport_.anchor()) refresh_painted_page(screen);
            const auto& sources = painted_page_->mapping.sources();
            const auto position = hit.range.begin;
            return std::any_of(sources.begin(), sources.end(), [&](const ViewSourceSpan& span) {
                const auto begin = span.source.begin;
                return begin.line_id == position.line_id && begin.epoch == position.epoch &&
                       begin.version == position.version && begin.column <= position.column &&
                       position.column < span.source.end.column && span.row >= painted_row_offset_ &&
                       span.row - painted_row_offset_ < rows;
            });
        };
        const size_t top = viewport_.reconcile(screen).top;
        if (*rank >= top && *rank - top < rows && visible()) return;
        viewport_.scroll_to(screen, *rank > rows / 2 ? *rank - rows / 2 : 0);
        if (!visible()) viewport_.reveal(screen, hit.range.begin.line_id);
        update_scrollbar();
    }
    void start_find(bool reopening = false) {
        if (!find_query_) return;
        // Reopening the field scans the saved text without moving a parked
        // viewport or changing its selection until an edit or navigation.
        reopening_find_ = reopening;
        initial_find_direction_ = SearchDirection::previous;
        find_timer_.stop();
        repeat_find_steps_.reset();
        const QByteArray query = find_query_->text().toUtf8();
        if (query.isEmpty()) {
            find_search_.cancel(); find_current_.reset(); set_find_status(QStringLiteral("No query"));
            update(); return;
        }
        try {
            find_generation_ = find_search_.start(TextDocument(model_.screen()), query.toStdString(),
                {find_case_->isChecked(), 1024});
        } catch (const std::exception& error) {
            find_current_.reset();
            set_find_status(QStringLiteral("Find: ") + QString::fromUtf8(error.what()));
            return;
        }
        find_revision_ = document_revision();
        find_current_.reset(); find_current_index_ = 0;
        set_find_status(QStringLiteral("Searching..."));
        find_timer_.start(find_interval_ms_);
    }
    void cancel_repeat_find() {
        if (!repeat_find_steps_) return;
        repeat_find_steps_.reset();
        find_timer_.stop();
        find_search_.close();
    }
    void repeat_find(int direction) {
        if (!find_query_ || find_query_->text().isEmpty()) return;
        if (!repeat_find_steps_) {
            start_find();
            if (!find_timer_.isActive()) return;
            repeat_find_steps_ = 0;
        }
        *repeat_find_steps_ += direction;
    }
    void finish_repeat_find(const TextDocument& document) {
        const auto steps = *repeat_find_steps_;
        const auto total = static_cast<int64_t>(find_search_.matches().size());
        if (!steps || !total) return;
        // Reuse the panel's incremental scan and limits, but keep terminal
        // focus. Coalesce rapid repeats without navigating a partial prefix.
        const auto anchor = selection_.range() ? selection_.range()->begin : find_anchor();
        const auto direction = steps > 0 ? SearchDirection::next : SearchDirection::previous;
        const auto first = find_search_.navigate(document, direction, anchor, true, selection_.leading_bytes());
        if (!first) return;
        const auto remaining = (steps - (steps > 0 ? 1 : -1)) % total;
        const auto index = (static_cast<int64_t>(first->index) + remaining + total) % total;
        const auto match = find_search_.match(document, static_cast<size_t>(index));
        if (match && selection_.select_match(document, *match)) {
            reveal_find(*match);
        }
    }
    void step_find() {
        const TextDocument document(model_.screen());
        const auto progress = find_search_.step(document, find_generation_, 4096);
        if (progress.status == SearchStatus::running) {
            set_find_status(QStringLiteral("Searching... %1").arg(find_search_.matches().size()));
            update(); return;
        }
        find_timer_.stop();
        if (progress.status == SearchStatus::capped)
            set_find_status(QStringLiteral("%1 matches (capped)").arg(find_search_.matches().size()));
        else if (progress.status == SearchStatus::complete || progress.status == SearchStatus::idle)
            set_find_status(find_search_.matches().empty() ? QStringLiteral("No matches") :
                QStringLiteral("%1 matches").arg(find_search_.matches().size()));
        else if (progress.status == SearchStatus::invalidated)
            set_find_status(QStringLiteral("Search invalidated"));
        else if (progress.status == SearchStatus::cancelled)
            set_find_status(QStringLiteral("No query"));
        if (repeat_find_steps_) {
            if (progress.status == SearchStatus::complete || progress.status == SearchStatus::capped)
                finish_repeat_find(document);
            cancel_repeat_find();
        } else if (!reopening_find_ && !reconcile_find_hit(document) && !find_search_.matches().empty()) {
            // The local Shell starts a new literal search backwards from
            // the prior selection or the terminal caret, not the scroll top.
            const auto& screen = model_.screen();
            const auto caret = document.position(screen.history_lines().size() + screen.row, screen.column);
            const auto origin = selection_.range() ? selection_.range()->begin : caret;
            if (const auto nav = find_search_.navigate(document, initial_find_direction_, origin, true,
                                                       selection_.leading_bytes())) {
                find_current_ = nav->match; find_current_index_ = nav->index;
                find_last_wrapped_ = nav->wrapped;
                reveal_find(nav->match);
            }
        }
        update();
    }
    void navigate_find(SearchDirection direction) {
        // A key arriving with the text commit chooses the first hit. Once
        // results exist, navigation advances from the live current match.
        if (find_search_.status() == SearchStatus::running && find_search_.matches().empty()) {
            reopening_find_ = false;
            initial_find_direction_ = direction;
            return;
        }
        const TextDocument document(model_.screen());
        const bool current = reconcile_find_hit(document);
        const bool resume = reopening_find_ && selection_.range().has_value();
        const auto anchor = resume ? selection_.range()->begin : find_anchor();
        const bool allow_wrap = find_search_.status() == SearchStatus::complete ||
            find_search_.status() == SearchStatus::capped;
        const auto nav = current
            ? find_search_.navigate_from_match(document, direction, find_current_index_, allow_wrap)
            : find_search_.navigate(document, direction, anchor, allow_wrap, resume ? selection_.leading_bytes() : 0);
        if (!nav) {
            set_find_status(allow_wrap ? QStringLiteral("No matches")
                                       : QStringLiteral("No further scanned match"));
            find_last_wrapped_ = false; update(); return;
        }
        find_current_ = nav->match; find_current_index_ = nav->index;
        reopening_find_ = false;
        find_last_wrapped_ = nav->wrapped;
        reveal_find(nav->match);
        set_find_status(QStringLiteral("%1 / %2%3").arg(nav->index + 1)
            .arg(find_search_.matches().size()).arg(nav->wrapped ? QStringLiteral(" (wrapped)") : QString()));
        update();
    }
    void open_find() {
        if (!find_panel_) return;
        find_grid_before_close_.reset();
        find_panel_->show();
        synchronize_grid();
        update_scrollbar();
        find_panel_->raise();
        find_query_->setFocus(Qt::ShortcutFocusReason);
        find_query_->selectAll();
        if (!find_query_->text().isEmpty()) start_find(true);
    }
    void close_find() {
        find_timer_.stop();
        const TextDocument document(model_.screen());
        if (reconcile_find_hit(document)) selection_.select_match(document, *find_current_);
        find_search_.close();
        find_current_.reset();
        if (find_panel_ && !find_panel_->isHidden()) {
            if (!find_over_alternate_)
                find_grid_before_close_ = QSize(model_.screen().width(), model_.screen().height());
            find_panel_->hide();
        }
        synchronize_grid();
        update_scrollbar();
        setFocus(Qt::OtherFocusReason);
        update();
    }
    void build_find_panel() {
        find_panel_ = new QFrame(this);
        find_panel_->setObjectName(QStringLiteral("findPanel"));
        find_panel_->setStyleSheet(QStringLiteral("QFrame#findPanel { background: palette(window); border: 1px solid palette(mid); }"));
        auto* controls = new QHBoxLayout(find_panel_);
        controls->setSizeConstraint(QLayout::SetNoConstraint);
        controls->setContentsMargins(4, 2, 4, 2);
        controls->setSpacing(4);
        find_query_ = new QLineEdit(find_panel_);
        find_query_->setObjectName(QStringLiteral("findQuery"));
        find_query_->setPlaceholderText(QStringLiteral("Find literal text"));
        controls->addWidget(find_query_, 3);
        find_status_ = new QLabel(find_panel_);
        find_status_->setObjectName(QStringLiteral("findStatus"));
        find_status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        set_find_status(QStringLiteral("No query"));
        controls->addWidget(find_status_, 2);
        find_case_ = new QCheckBox(QStringLiteral("Aa"), find_panel_);
        find_case_->setObjectName(QStringLiteral("findCase"));
        find_case_->setAccessibleName(QStringLiteral("Match case"));
        find_case_->setFocusPolicy(Qt::TabFocus);
        find_case_->installEventFilter(this);
        find_case_->setToolTip(QStringLiteral("Match case"));
        find_case_->setChecked(false);
        controls->addWidget(find_case_);
        const auto button = [&](const QString& name, QStyle::StandardPixmap icon, const QString& label) {
            auto* control = new QPushButton(style()->standardIcon(icon), QString{}, find_panel_);
            control->setObjectName(name);
            control->setAccessibleName(label);
            // Clicking arrows keeps the query ready for editing. Keyboard
            // users can still move to each control with Tab.
            control->setFocusPolicy(Qt::TabFocus);
            control->installEventFilter(this);
            control->setToolTip(label);
            controls->addWidget(control);
            return control;
        };
        find_previous_ = button(QStringLiteral("findPrevious"), QStyle::SP_ArrowUp, QStringLiteral("Previous (Enter or Shift+F3)"));
        find_next_ = button(QStringLiteral("findNext"), QStyle::SP_ArrowDown, QStringLiteral("Next (Shift+Enter or F3)"));
        find_close_ = button(QStringLiteral("findClose"), QStyle::SP_DialogCloseButton, QStringLiteral("Close (Esc)"));
        find_panel_->hide();
        connect(find_query_, &QLineEdit::textChanged, this, [this] { start_find(); });
        connect(find_case_, &QCheckBox::toggled, this, [this] { start_find(); });
        const auto move = [this](SearchDirection direction) {
            navigate_find(direction);
            find_query_->setFocus(Qt::OtherFocusReason);
        };
        connect(find_previous_, &QPushButton::clicked, this, [move] { move(SearchDirection::previous); });
        connect(find_next_, &QPushButton::clicked, this, [move] { move(SearchDirection::next); });
        connect(find_close_, &QPushButton::clicked, this, [this] { close_find(); });
        connect(&find_timer_, &QTimer::timeout, this, [this] { step_find(); });
        find_timer_.setSingleShot(false);
        find_query_->installEventFilter(this);
    }
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched->parent() == find_panel_ && event->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Escape) { close_find(); return true; }
            if (key->key() == Qt::Key_F3) {
                navigate_find(key->modifiers().testFlag(Qt::ShiftModifier) ? SearchDirection::previous : SearchDirection::next);
                return true;
            }
            if (watched == find_query_ && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
                navigate_find(key->modifiers().testFlag(Qt::ShiftModifier) ? SearchDirection::next : SearchDirection::previous);
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), colour(-1, false));
        if (find_over_alternate_) {
            const int rows = (find_panel_->y() - margin) / cell_height_;
            painter.setClipRect(0, 0, width(), margin + rows * cell_height_);
        }
        const auto& screen = model_.screen();
        const TextDocument document(screen);
        selection_.reconcile(document);
        refresh_painted_page(screen);
        auto& page = *painted_page_;
        if (reconcile_find_hit(document)) {
            for (const auto& span : page.mapping.project(document, find_current_->range,
                                                          page.mapping.layout_revision())) {
                if (span.row < painted_row_offset_) continue;
                const size_t row = span.row - painted_row_offset_;
                if (row >= page.lines.size()) continue;
                for (size_t column = span.column_begin; column < span.column_end && column < page.lines[row].size(); ++column) {
                    auto& style = page.lines[row][column].style;
                    style.bg = 3; style.fg = 15; style.reverse = false;
                }
            }
        }
        const size_t columns = page.mapping.columns() ? page.mapping.columns() : static_cast<size_t>(screen.width());
        const size_t visible_rows = (std::min)(static_cast<size_t>(screen.height()),
            page.lines.size() > painted_row_offset_ ? page.lines.size() - painted_row_offset_ : size_t{0});
        if (selection_.range()) for (const auto& span : page.mapping.project(document, *selection_.range(), page.mapping.layout_revision())) {
            if (span.row < painted_row_offset_ || span.row - painted_row_offset_ >= visible_rows) continue;
            for (size_t column = span.column_begin; column < span.column_end && column < columns; ++column) {
                // Only the owned display copy is decorated, never Screen cells.
                auto& style = page.lines[span.row][column].style;
                style.bg = 4; style.fg = 15; style.reverse = false;
            }
        }
        const auto base_font = font();
        CellTextPainter cell_painter(painter, paint_observer_);
        for (size_t row = 0; row < visible_rows; ++row) {
            const auto& line = page.lines[painted_row_offset_ + row];
            for (size_t column = 0; column < columns; ++column) {
                const auto& cell = line[column];
                const QRectF area(margin + static_cast<int>(column) * cell_width_, margin + static_cast<int>(row) * cell_height_, cell_width_, cell_height_);
                // Reverse video swaps the cell's own foreground and background.
                painter.fillRect(area, cell_colours(cell.style).second);
            }
            for (size_t column = 0; column < columns; ++column) {
                const auto& cell = line[column];
                if (!cell.width || cell.text.empty() || cell.style.hidden) continue;
                const auto ink = cell_colours(cell.style).first;
                painter.setPen(ink);
                const QRectF area(margin + static_cast<int>(column) * cell_width_, margin + static_cast<int>(row) * cell_height_,
                                  cell_width_ * cell.width, cell_height_);
                painter.save(); painter.setClipRect(area);
                cell_painter.paint(row, column, area, cell.text, cell.grapheme_fragment);
                if (cell.style.strikethrough)
                    painter.fillRect(QRectF(area.left(), area.center().y() - 0.5, area.width(), 1.0),
                                     ink);
                if (cell.style.underline)
                    painter.fillRect(QRectF(area.left(), area.bottom() - 1, area.width(), 1), ink);
                if (cell.style.overline)
                    painter.fillRect(QRectF(area.left(), area.top(), area.width(), 1), ink);
                painter.restore();
            }
        }
        const bool caret_drawn = display_cursor_row_ >= 0 && display_cursor_row_ < static_cast<int>(visible_rows) &&
            display_cursor_column_ >= 0 && display_cursor_column_ < static_cast<int>(columns);
        if (model_.running() && model_.cursor_visible() && caret_drawn) {
            painter.fillRect(QRect(margin + display_cursor_column_ * cell_width_,
                                   margin + (display_cursor_row_ + 1) * cell_height_ - 2,
                                   cell_width_, 2), colour(-1, true));
        }
        if (!preedit_.isEmpty() && caret_drawn) {
            // Compose in place at the caret; the committed text is what reaches
            // the session, this preview is presentation only.
            // Measure the preview instead of counting characters: a wide or
            // combining preedit is not "one cell per QChar".
            const QFontMetricsF compose_metrics(base_font);
            const QRectF area(margin + display_cursor_column_ * cell_width_, margin + display_cursor_row_ * cell_height_,
                              compose_metrics.horizontalAdvance(preedit_),
                              static_cast<qreal>(cell_height_));
            auto compose_font = base_font; compose_font.setUnderline(true);
            painter.setFont(compose_font);
            painter.setPen(colour(7, true));
            painter.drawText(area, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, preedit_);
        }
        if (find_over_alternate_) painter.setClipping(false);
        painter.setFont(base_font);
        painter.setPen(model_.error().isEmpty() ? colour(8, true) : colour(9, true));
        QString status = !model_.error().isEmpty() ? model_.error() : model_.finished() ?
            QStringLiteral("Session exited: %1").arg(model_.exit_code()) :
            QStringLiteral("Terminal %1 x %2").arg(screen.width()).arg(screen.height());
        if (!copy_notice_.isEmpty()) status = copy_notice_ + QStringLiteral(" | ") + status;
        if (!paste_notice_.isEmpty()) status = paste_notice_ + QStringLiteral(" | ") + status;
        if (ctrl_t_prefix_) status = QStringLiteral("Ctrl+T prefix (commands unavailable) | ") + status;
        painter.drawText(QRect(margin, height() - margin * 2 - cell_height_,
                               width() - margin * 2, cell_height_ + margin),
                         Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, status);
    }
public:
    void set_cell_paint_observer_for_test(CellTextPainter::Observer observer) {
        paint_observer_ = std::move(observer);
    }
    // Call only after a close is accepted, before its tab is hidden or focus moves.
    void cancel_composition_for_close() {
        if (input_method_closing_) return;
        input_method_closing_ = true;
        if (preedit_.isEmpty()) return;
        if (hasFocus()) QGuiApplication::inputMethod()->reset();
        preedit_.clear();
        update();
    }
    explicit TerminalWidget(SessionModel& model, QWidget* parent = nullptr) : QWidget(parent), model_(model) {
        // Qt owns this one process-local registration until application exit.
        // The font comes from the project's independent OFL asset bundle.
        static const int font_id = QFontDatabase::addApplicationFont(
            QCoreApplication::applicationDirPath() + QStringLiteral("/assets/fonts/RobotoMono-Regular.ttf"));
        if (font_id < 0) throw std::runtime_error("The bundled Roboto Mono font could not be loaded");
        const auto families = QFontDatabase::applicationFontFamilies(font_id);
        if (families.isEmpty()) throw std::runtime_error("The bundled font exposes no font family");
        QFont fixed(families.first());
        fixed.setStyleHint(QFont::TypeWriter); fixed.setPointSize(default_font_points); setFont(fixed);
        refresh_metrics();
        setFocusPolicy(Qt::StrongFocus);
        // Qt input method events keep preedit local and forward only committed text.
        setAttribute(Qt::WA_InputMethodEnabled, true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        resize(sizeHint());
        grid_ready_ = true;
        clipboard_ = std::make_unique<SystemClipboardWriter>(*this);
        clipboard_reader_ = std::make_unique<SystemClipboardReader>();
        // Claim the chord before DefWindowProc sees F10. Otherwise releasing
        // it can enter the system menu while our terminal menu is running,
        // leaving the next key in a second modal loop after Escape.
        auto* menu_key = new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F10), this);
        menu_key->setContext(Qt::WidgetShortcut);
        menu_key->setAutoRepeat(false);
        connect(menu_key, &QShortcut::activated, this, [this] {
            if (ctrl_t_prefix_) {
                ctrl_t_prefix_ = false;
                update();
                return;
            }
            const auto caret = inputMethodQuery(Qt::ImCursorRectangle).toRect().center();
            QContextMenuEvent menu(QContextMenuEvent::Keyboard, caret, mapToGlobal(caret), Qt::ShiftModifier);
            QApplication::sendEvent(this, &menu);
        });
        history_scrollbar_ = new QScrollBar(Qt::Vertical, this);
        history_scrollbar_->setObjectName(QStringLiteral("historyScrollbar"));
        scrollbar_extent_ = style()->pixelMetric(QStyle::PM_ScrollBarExtent);
        if (scrollbar_extent_ <= 0) scrollbar_extent_ = 14;
        history_scrollbar_->hide();
        connect(history_scrollbar_, &QScrollBar::valueChanged, this, [this](int value) {
            if (updating_scrollbar_) return;
            cancel_repeat_find();
            const auto& screen = model_.screen();
            const auto state = viewport_.reconcile(screen);
            if (value >= static_cast<int>(state.maximum_top)) viewport_.bottom(screen);
            else viewport_.scroll_to(screen, static_cast<size_t>((std::max)(0, value)));
            update();
        });
        connect(&selection_autoscroll_timer_, &QTimer::timeout, this, [this] { selection_autoscroll_tick(); });
        build_find_panel();
        model_.on_changed = [this] { refresh_session(); };
    }
    ~TerminalWidget() override {
        model_.on_changed = {};
        if (paste_read_thread_.joinable()) paste_read_thread_.join();
    }
    void refresh_session() {
        if (find_grid_before_close_ && !model_.resize_state().pending) {
            const auto before = *find_grid_before_close_;
            find_grid_before_close_.reset();
            const auto& screen = model_.screen();
            if (screen.width() == before.width() && screen.height() > before.height())
                viewport_.fill_growth_from_history(screen, static_cast<size_t>(screen.height() - before.height()));
        }
        if (find_height() && find_over_alternate_ != (model_.screen().active_buffer() == ScreenBuffer::alternate))
            synchronize_grid();
        const auto& mouse = model_.mouse_reporting();
        const bool hover = mouse_reporting_active() && mouse.any_motion;
        if (hasMouseTracking() != hover) setMouseTracking(hover);
        if (!mouse_reporting_active()) {
            last_mouse_cell_.reset();
            reporting_left_ = false;
        }
        if (!model_.running()) {
            keyboard_.reset();
            ctrl_t_prefix_ = false;
            cancel_repeat_find();
            stop_selection_autoscroll();
            selecting_ = false;
            selection_anchor_.reset();
        }
        const TextDocument document(model_.screen());
        selection_.reconcile(document);
        if (selection_anchor_ && !document.valid(*selection_anchor_)) selection_anchor_.reset();
        if (repeat_find_steps_ || (find_panel_ && find_panel_->isVisible() && !find_query_->text().isEmpty())) {
            // Replies and focus notifications can arrive between two key
            // presses. A no-op audit would temporarily disable wrapping even
            // though the same complete set of results is still valid.
            const auto revision = document_revision();
            if (find_revision_ != revision &&
                (find_search_.status() == SearchStatus::running || find_search_.status() == SearchStatus::complete ||
                 find_search_.status() == SearchStatus::capped)) {
                find_revision_ = revision;
                find_generation_ = find_search_.notify_change(document);
                find_timer_.start(0);
            }
        }
        // Keep the display page and caret current before Qt asks the input
        // method for geometry, not only on the next paint.
        if (grid_ready_) refresh_painted_page(model_.screen());
        update_scrollbar();
        if (grid_ready_ && !preedit_.isEmpty() && !input_method_closing_ && model_.running() &&
            isVisible() && hasFocus()) {
            const QRect next = inputMethodQuery(Qt::ImCursorRectangle).toRect();
            if (next != last_composing_cell_) {
                last_composing_cell_ = next;
                QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle);
            }
        }
        update();
    }
    // Diagnostic observation of the owned display chain; tests only read it and
    // never mutate the painted page or the protocol cursor.
    const std::optional<ViewSnapshot>& painted_page() const { return painted_page_; }
    size_t painted_row_offset() const { return painted_row_offset_; }
    void setWheelSettingForTest(std::optional<WheelSettingForTest> setting) {
        wheel_setting_override_ = setting;
    }
    ViewportState history_state() { return viewport_.reconcile(model_.screen()); }
    static void setHistoryScrollbarEnabledForTest(bool enabled) { scrollbar_enabled_for_test_ = enabled; }
    QScrollBar* history_scrollbar_for_test() { return history_scrollbar_; }
    int history_scrollbar_extent_for_test() const { return scrollbar_extent_; }
    bool history_following() const { return viewport_.following(); }
    uint64_t history_anchor() const { return viewport_.anchor(); }
    // Extract selection bytes up to the caller's limit without using the clipboard.
    SelectionCopy copy_selection(size_t maximum_bytes = 4 * 1024 * 1024) {
        return selection_.copy(TextDocument(model_.screen()), maximum_bytes);
    }
    ClipboardWrite copy_to_clipboard() { return copy_selection_to_clipboard(); }
    void initiate_paste_for_test() { initiate_paste(); }
    void setClipboardReaderForTest(std::unique_ptr<ClipboardReader> reader) { clipboard_reader_ = std::move(reader); }
    void setPasteDialogAutoConfirmForTest(std::optional<bool> value) { paste_dialog_auto_confirm_ = value; }
    QString paste_notice() const { return paste_notice_; }
    void open_find_for_test() { open_find(); }
    void close_find_for_test() { close_find(); }
    void set_find_query_for_test(const QString& text) { if (find_query_) find_query_->setText(text); }
    QString find_query_text_for_test() const { return find_query_ ? find_query_->text() : QString{}; }
    bool find_visible_for_test() const { return find_panel_ && find_panel_->isVisible(); }
    QString find_status_for_test() const { return find_status_ ? find_status_->text() : QString{}; }
    size_t find_match_count_for_test() const { return find_search_.matches().size(); }
    size_t find_current_index_for_test() const { return find_current_index_; }
    std::optional<SearchMatch> find_current_match_for_test() const { return find_current_; }
    bool find_last_wrapped_for_test() const { return find_last_wrapped_; }
    void set_find_timer_interval_for_test(int milliseconds) { find_interval_ms_ = (std::max)(0, milliseconds); }
    SearchStatus find_search_status_for_test() const { return find_search_.status(); }
    void step_find_once_for_test() { step_find(); }
    std::optional<TextRange> find_current_range_for_test() const {
        return find_current_ ? std::optional<TextRange>{find_current_->range} : std::nullopt;
    }
    void find_next_for_test() { navigate_find(SearchDirection::next); }
    void find_previous_for_test() { navigate_find(SearchDirection::previous); }
    std::vector<ViewCellSpan> find_spans_for_test() {
        if (!find_current_ || !painted_page_) return {};
        const TextDocument document(model_.screen());
        return painted_page_->mapping.project(document, find_current_->range,
                                              painted_page_->mapping.layout_revision());
    }
    void setClipboardWriterForTest(std::unique_ptr<ClipboardWriter> writer) {
        clipboard_ = std::move(writer);
    }
    ClipboardWrite last_copy() const { return last_copy_; }
    QString copy_notice() const { return copy_notice_; }
    bool has_selection() const { return selection_.range().has_value(); }
    std::optional<TextRange> selection_range_for_test() const { return selection_.range(); }
    bool selection_autoscroll_active_for_test() const { return selection_autoscroll_timer_.isActive(); }
    int selection_autoscroll_direction_for_test() const { return selection_autoscroll_direction_; }
    int selection_autoscroll_ticks_for_test() const { return selection_autoscroll_ticks_; }
    void set_selection_autoscroll_interval_for_test(int milliseconds) {
        selection_autoscroll_timer_.setInterval((std::max)(1, milliseconds));
    }
    // Read-only projection of the current selection onto the last painted page;
    // the test checks the highlighted source columns without copying cells.
    std::vector<ViewCellSpan> selection_spans() {
        if (!selection_.range() || !painted_page_) return {};
        const TextDocument document(model_.screen());
        return painted_page_->mapping.project(document, *selection_.range(),
                                              painted_page_->mapping.layout_revision());
    }
    // Diagnostic geometry of the owned paint chain; tests only read it.
    int cell_width() const { return cell_width_; }
    int cell_height() const { return cell_height_; }
    static int content_margin() { return margin; }
    int display_caret_row() const { return display_cursor_row_; }
    int display_caret_column() const { return display_cursor_column_; }
    QSize sizeHint() const override {
        return {margin * 2 + SessionModel::initial_columns * cell_width_,
                margin * 3 + (SessionModel::initial_rows + 1) * cell_height_};
    }
};

} // namespace termforge::qt
