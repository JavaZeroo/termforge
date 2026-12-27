#pragma once
#include <windows.h>
#include <QApplication>
#include <QJsonObject>
#include <QKeyEvent>
#include <QScopeGuard>
#include <QTest>
#include <QWidget>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace termforge::qt::hosted_test {
// Send a chord only on the disposable hosted desktop and witness the spontaneous
// Qt event on the destination widget. The Find action can redirect its key-up.
class NativeKeyWitness final : public QObject {
    QWidget& terminal_;
    int virtual_key_;
public:
    int key = 0;
    quint32 scan = 0;
    Qt::KeyboardModifiers modifiers;
    QString text;
    bool released = false;
    NativeKeyWitness(QWidget& terminal, int vk) : terminal_(terminal), virtual_key_(vk) {}
    bool eventFilter(QObject* target, QEvent* event) override {
        if (!event->spontaneous() || (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease))
            return false;
        const auto* received = static_cast<QKeyEvent*>(event);
        if (received->nativeVirtualKey() != static_cast<quint32>(virtual_key_)) return false;
        if (event->type() == QEvent::KeyPress && target == &terminal_) {
            key = received->key();
            scan = received->nativeScanCode();
            modifiers = received->modifiers();
            text = received->text();
        }
        if (event->type() == QEvent::KeyRelease && qobject_cast<QWidget*>(target)) released = true;
        return false;
    }
};

inline void send_scan(QWidget& terminal, Qt::KeyboardModifiers modifiers, int scan, QWidget* popup = nullptr) {
    const auto require = [](bool ok, const char* message) {
        if (!ok) throw std::runtime_error(message);
    };
    require(qgetenv("GITHUB_ACTIONS") == "true" && qgetenv("RUNNER_ENVIRONMENT") == "github-hosted" &&
            QGuiApplication::platformName() == "windows", "native input requires a hosted Windows desktop");
    const auto hwnd = reinterpret_cast<HWND>(terminal.winId());
    if (popup) {
        require(scan == 1 && !modifiers && popup == QApplication::activePopupWidget() &&
                popup->isVisible() && popup->parentWidget() == &terminal, "unexpected Escape target");
        const auto popup_hwnd = reinterpret_cast<HWND>(popup->winId());
        const auto owned = [&](HWND handle) { return handle == hwnd || handle == popup_hwnd; };
        require(owned(GetForegroundWindow()) && owned(GetFocus()), "popup lost Windows focus");
    } else {
        require(GetForegroundWindow() == hwnd && GetFocus() == hwnd && terminal.hasFocus(),
                "physical key target lost Windows or Qt focus");
    }
    struct Modifier { Qt::KeyboardModifier mask; int vk; WORD scan; };
    constexpr Modifier left[]{{Qt::ControlModifier, VK_CONTROL, 0x1d},
                              {Qt::ShiftModifier, VK_SHIFT, 0x2a}, {Qt::AltModifier, VK_MENU, 0x38}};
    std::vector<INPUT> chord;
    const auto append = [&](int code, bool up) {
        INPUT entry{};
        entry.type = INPUT_KEYBOARD;
        entry.ki.wScan = static_cast<WORD>(code & 0xff);
        entry.ki.dwFlags = KEYEVENTF_SCANCODE | ((code & 0x100) ? KEYEVENTF_EXTENDEDKEY : 0) |
            (up ? KEYEVENTF_KEYUP : 0);
        chord.push_back(entry);
    };
    for (const auto& m : left) {
        require(!(GetAsyncKeyState(m.vk) & 0x8000), "another input holds a modifier");
        if (modifiers.testFlag(m.mask)) append(m.scan, false);
    }
    append(scan, false);
    append(scan, true);
    for (int i = 2; i >= 0; --i) if (modifiers.testFlag(left[i].mask)) append(left[i].scan, true);
    const auto count = static_cast<UINT>(chord.size());
    const UINT sent = SendInput(count, chord.data(), sizeof(INPUT));
    if (sent != count) {
        // A partial SendInput can leave the first keys held on the hosted desktop.
        for (auto i = sent; i > 0; --i) {
            auto entry = chord[i - 1];
            if (entry.ki.dwFlags & KEYEVENTF_KEYUP) continue;
            entry.ki.dwFlags |= KEYEVENTF_KEYUP;
            SendInput(1, &entry, sizeof(INPUT));
        }
        throw std::runtime_error("physical chord was not fully submitted");
    }
}

inline void send_key(QWidget& terminal, const QJsonObject& sample) {
    const auto require = [](bool ok, const char* message) {
        if (!ok) throw std::runtime_error(message);
    };
    const auto modifiers = Qt::KeyboardModifiers::fromInt(sample.value("qt_modifiers").toInt());
    const int vk = sample.value("native_vk").toInt(), scan = sample.value("native_scan").toInt();
    NativeKeyWitness witness(terminal, vk);
    qApp->installEventFilter(&witness);
    auto remove_filter = qScopeGuard([&] { qApp->removeEventFilter(&witness); });
    send_scan(terminal, modifiers, scan);
    require(QTest::qWaitFor([&] { return witness.released; }, 5000), "native key release did not reach a widget");
    // Qt 5 records E0 Up as 0x148; Qt 6 Windows QPA reports the same Set 1 key as 0xe048.
    const quint32 expected_scan = (scan & 0x100) ? 0xe000u | (scan & 0xff) : static_cast<quint32>(scan);
    if (witness.key != sample.value("qt_key").toInt() || witness.scan != expected_scan ||
        witness.modifiers != modifiers || (sample.contains("text") && witness.text != sample.value("text").toString())) {
        std::cerr << "native " << sample.value("id").toString().toStdString() << " key=" << witness.key
                  << " scan=" << witness.scan << " mods=" << witness.modifiers.toInt()
                  << " text=" << witness.text.toUtf8().toHex().constData() << '\n';
        throw std::runtime_error("native Windows chord produced different Qt key fields");
    }
}
} // namespace termforge::qt::hosted_test
