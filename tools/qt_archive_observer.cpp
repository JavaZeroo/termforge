// Test-only UI Automation client for a single window on an owned desktop.
// No Qt, SDK files or observer binaries belong in the candidate package.
#include <windows.h>
#include <uiautomation.h>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace {
struct Release {
    void operator()(IUnknown* value) const noexcept { value->Release(); }
};
template<class T> using ComPtr = std::unique_ptr<T, Release>;

void check(HRESULT result) {
    if (FAILED(result)) throw result;
}

struct Log {
    ULONGLONG start = GetTickCount64();
    unsigned attempt = 0;
    std::ofstream file{"uia-observer.log"};
    void mark(const char* phase) {
        file << GetTickCount64() - start << ' ' << attempt << ' ' << phase << std::endl;
    }
};

bool visible_text(HWND window, DWORD process, const wchar_t* expected, Log& log) {
    DWORD owner = 0;
    if (!GetWindowThreadProcessId(window, &owner) || owner != process || !IsWindowVisible(window)) return false;
    IUIAutomation* client = nullptr;
    check(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&client)));
    const ComPtr<IUIAutomation> automation(client);
    log.mark("automation-created");
    IUIAutomationElement* element = nullptr;
    check(automation->ElementFromHandle(window, &element));
    const ComPtr<IUIAutomationElement> root(element);
    if (!root) return false;
    log.mark("window-element-returned");
    VARIANT value{};
    value.vt = VT_BSTR;
    value.bstrVal = SysAllocString(expected);
    if (!value.bstrVal) throw std::bad_alloc();
    IUIAutomationCondition* name = nullptr;
    const auto created = automation->CreatePropertyCondition(UIA_NamePropertyId, value, &name);
    VariantClear(&value);
    check(created);
    const ComPtr<IUIAutomationCondition> condition(name);
    const auto deadline = GetTickCount64() + 5000;
    do {
        ++log.attempt;
        log.mark("find-start");
        IUIAutomationElement* found = nullptr;
        check(root->FindFirst(TreeScope_Descendants, condition.get(), &found));
        const ComPtr<IUIAutomationElement> child(found);
        if (child) {
            log.mark("found");
            BOOL offscreen = TRUE;
            int pid = 0;
            check(child->get_CurrentIsOffscreen(&offscreen));
            check(child->get_CurrentProcessId(&pid));
            if (!offscreen && static_cast<DWORD>(pid) == process) {
                log.mark("visible-exit");
                return true;
            }
            log.mark("offscreen-or-foreign");
        } else {
            log.mark("no-match");
        }
        Sleep(100);
    } while (GetTickCount64() < deadline);
    log.mark("search-expired");
    return false;
}
}

int wmain(int argc, wchar_t** argv) {
    BOOL owned = FALSE;
    if (argc != 4 || !IsProcessInJob(GetCurrentProcess(), nullptr, &owned) || !owned) return 1;
    wchar_t* end = nullptr;
    const auto handle = std::wcstoull(argv[1], &end, 10);
    if (!handle || *end) return 1;
    const auto process = std::wcstoul(argv[2], &end, 10);
    if (!process || *end || !*argv[3]) return 1;
    Log log;
    log.mark("observer-entered");
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 3;
    int result = 3;
    try {
        result = visible_text(reinterpret_cast<HWND>(static_cast<std::uintptr_t>(handle)), process, argv[3], log)
            ? 0 : 2;
    } catch (HRESULT error) {
        log.file << "automation-error " << std::hex << error << std::endl;
    } catch (const std::exception&) {
        log.mark("observer-error");
    }
    CoUninitialize();
    return result;
}
