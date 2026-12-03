// Diagnostic-only witness for the fixed, single-line hosted Vim paste.
#pragma once
#include <windows.h>
#include <wct.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace vim_paste_trace {
inline std::atomic<bool> armed{false};
inline std::atomic<DWORD> reader_thread{0};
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
    SlowWait() {
        if (!std::getenv("TERMFORGE_VIM_PASTE_TRACE")) return;
        const DWORD gui = GetCurrentThreadId();
        done_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!done_) return;
        armed.store(true);
        worker_ = std::thread([this, gui] {
            for (DWORD delay : {1800u, 4500u, 10000u}) {
                if (WaitForSingleObject(done_, delay) != WAIT_TIMEOUT) return;
                DWORD held_by = 0, owned_by = 0;
                HWND lock = GetOpenClipboardWindow(), owner = GetClipboardOwner();
                if (lock) GetWindowThreadProcessId(lock, &held_by);
                if (owner) GetWindowThreadProcessId(owner, &owned_by);
                GUITHREADINFO info{sizeof(info)};
                GetGUIThreadInfo(gui, &info);
                std::fprintf(stderr, "paste-state tick=%llu gui=%lu reader=%lu clipboard_open=%d open_is_self=%d "
                    "owner_is_self=%d gui_flags=%lu sequence=%lu\n", GetTickCount64(), gui, reader_thread.load(),
                    lock != nullptr, held_by == GetCurrentProcessId(), owned_by == GetCurrentProcessId(),
                    info.flags, GetClipboardSequenceNumber());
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
