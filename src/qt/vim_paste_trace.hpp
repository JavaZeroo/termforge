// Diagnostic-only witness for the fixed, single-line hosted Vim paste.
#pragma once
#include <windows.h>
#include <wct.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace vim_paste_trace {
inline std::atomic<bool> armed{false};
inline std::atomic<DWORD> reader_thread{0};
inline std::atomic<DWORD> gui_thread{0};
inline std::atomic<int> current_event{-1};
inline std::atomic<const char*> current_receiver{"outside-Qt-notify"};
inline std::atomic<bool> drawing_han{false};
inline void mark(const char* phase) {
    if (armed.load()) {
        std::fprintf(stderr, "paste-trace tick=%llu tid=%lu phase=%s\n",
            GetTickCount64(), GetCurrentThreadId(), phase);
        std::fflush(stderr);
    }
}
inline void chain(HWCT session, DWORD thread) {
    if (!session || !thread) return;
    WAITCHAIN_NODE_INFO nodes[16]{};
    DWORD count = 16;
    BOOL cycle = FALSE;
    if (!GetThreadWaitChain(session, 0, 0, thread, &count, nodes, &cycle)) {
        std::fprintf(stderr, "paste-wait tid=%lu error=%lu\n", thread, GetLastError());
        return;
    }
    std::fprintf(stderr, "paste-wait tid=%lu cycle=%d count=%lu", thread, cycle, count);
    for (DWORD n = 0; n < count; ++n) {
        const auto& node = nodes[n];
        std::fprintf(stderr, " %u/%u", static_cast<unsigned>(node.ObjectType), static_cast<unsigned>(node.ObjectStatus));
        if (node.ObjectType == WctThreadType && node.ThreadObject.ProcessId == GetCurrentProcessId())
            std::fprintf(stderr, "(own-tid=%lu)", node.ThreadObject.ThreadId);
    }
    std::fprintf(stderr, "\n");
}
class SlowWait {
    HANDLE done_ = nullptr;
    std::thread worker_;
public:
    explicit SlowWait(std::wstring marker = {}) {
        if (!std::getenv("TERMFORGE_VIM_PASTE_TRACE")) return;
        const DWORD gui = GetCurrentThreadId();
        gui_thread.store(gui);
        done_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!done_) return;
        armed.store(true);
        worker_ = std::thread([this, gui, marker = std::move(marker)] {
            bool saw_buffer = false;
            for (DWORD delay : {1800u, 4500u, 10000u}) {
                const auto end = GetTickCount64() + delay;
                while (true) {
                    const auto now = GetTickCount64();
                    if (now >= end) break;
                    auto remaining = static_cast<DWORD>(end - now);
                    if (!marker.empty() && !saw_buffer && remaining > 10) remaining = 10;
                    if (WaitForSingleObject(done_, remaining) != WAIT_TIMEOUT) return;
                    if (!marker.empty() && !saw_buffer && GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        saw_buffer = true;
                        mark("independent-TextChangedI-buffer-marker");
                    }
                }
                DWORD held_by = 0, owned_by = 0;
                HWND lock = GetOpenClipboardWindow(), owner = GetClipboardOwner();
                if (lock) GetWindowThreadProcessId(lock, &held_by);
                if (owner) GetWindowThreadProcessId(owner, &owned_by);
                GUITHREADINFO info{sizeof(info)};
                GetGUIThreadInfo(gui, &info);
                std::fprintf(stderr, "paste-state tick=%llu gui=%lu reader=%lu clipboard_open=%d open_is_self=%d "
                    "owner_is_self=%d gui_flags=%lu sequence=%lu event=%d receiver=%s vim_buffer_marker=%d drawing_han=%d\n",
                    GetTickCount64(), gui, reader_thread.load(),
                    lock != nullptr, held_by == GetCurrentProcessId(), owned_by == GetCurrentProcessId(),
                    info.flags, GetClipboardSequenceNumber(), current_event.load(), current_receiver.load(),
                    !marker.empty() && GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES,
                    drawing_han.load());
                HWCT session = OpenThreadWaitChainSession(0, nullptr);
                chain(session, gui);
                chain(session, reader_thread.load());
                if (session) CloseThreadWaitChainSession(session);
                std::fflush(stderr);
            }
        });
    }
    ~SlowWait() {
        if (done_) {
            SetEvent(done_);
            worker_.join();
            CloseHandle(done_);
            armed.store(false);
        }
    }
};
}
#define TERMFORGE_VIM_PASTE_PHASE(name) ::vim_paste_trace::mark(name)
#define TERMFORGE_VIM_PASTE_DRAW_TIMER
