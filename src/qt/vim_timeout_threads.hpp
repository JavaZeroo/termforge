#pragma once
// Diagnostic workflow only. Inspect the staged Vim in this invocation's
// private Job after the failure, and report only the known worker roles,
// MSYS return offsets and the two relevant Windows API names.
#include <processsnapshot.h>
#include <dbghelp.h>
#include <filesystem>
#include <sstream>
#include <cstring>
#pragma comment(lib,"Dbghelp.lib")

static void sample_test_vim(HANDLE process, DWORD pid) {
    HPSS snap{};
    const DWORD error = PssCaptureSnapshot(process, PSS_CAPTURE_THREADS | PSS_CAPTURE_THREAD_CONTEXT, CONTEXT_FULL, &snap);
    if (error) {
        std::cerr << "thread snapshot failed " << error << '\n';
        return;
    }
    HPSSWALK walk{};
    if (PssWalkMarkerCreate(nullptr, &walk) == ERROR_SUCCESS) {
        PSS_THREAD_ENTRY entry{};
        while (PssWalkSnapshot(snap, PSS_WALK_THREADS, walk, &entry, sizeof entry) == ERROR_SUCCESS) {
            if (entry.ProcessId != pid || !entry.ContextRecord || entry.Flags != PSS_THREAD_FLAGS_NONE) continue;
            const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.ThreadId);
            if (!thread) continue;
            PWSTR desc{};
            if (GetProcessIdOfThread(thread) != pid || FAILED(GetThreadDescription(thread, &desc)) || !desc) {
                CloseHandle(thread);
                continue;
            }
            const std::wstring role(desc);
            LocalFree(desc);
            if (role == L"vim" || role == L"conssel" || role == L"consm") {
                std::ostringstream line;
                line << "r28-worker " << std::string(role.begin(),role.end());
                CONTEXT ctx = *entry.ContextRecord;
                STACKFRAME64 frame{};
                frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
                frame.AddrPC.Offset = ctx.Rip;
                frame.AddrFrame.Offset = ctx.Rbp;
                frame.AddrStack.Offset = ctx.Rsp;
                for (int j = 0; j < 16; ++j) {
                    const auto pc = frame.AddrPC.Offset;
                    if (!pc) break;
                    IMAGEHLP_MODULE64 mod{};
                    mod.SizeOfStruct = sizeof mod;
                    if (SymGetModuleInfo64(process,pc,&mod)) {
                        if (!_stricmp(mod.ModuleName,"msys-2.0")) {
                            line << " msys+" << std::hex << (pc - mod.BaseOfImage);
                        } else if (!_stricmp(mod.ModuleName,"kernelbase")) {
                            alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + MAX_SYM_NAME]{};
                            const auto symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
                            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
                            symbol->MaxNameLen = MAX_SYM_NAME;
                            DWORD64 offset{};
                            if (SymFromAddr(process,pc,&offset,symbol) && offset < 0x200 &&
                                (!std::strcmp(symbol->Name,"ReadConsoleInputW") ||
                                 !std::strcmp(symbol->Name,"WaitForSingleObjectEx")))
                                line << ' ' << symbol->Name;
                        }
                    }
                    if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64,process,thread,&frame,&ctx,
                                     nullptr,SymFunctionTableAccess64,SymGetModuleBase64,nullptr)) break;
                }
                std::cerr << line.str() << '\n';
            }
            CloseHandle(thread);
        }
        PssWalkMarkerFree(walk);
    }
    PssFreeSnapshot(GetCurrentProcess(),snap);
}

static void trace_timeout(const std::filesystem::path& fixture) {
    // The supervisor assigns this host to its own Job before GO.
    alignas(JOBOBJECT_BASIC_PROCESS_ID_LIST) char data[2048]{};
    const auto list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(data);
    if (!QueryInformationJobObject(nullptr, JobObjectBasicProcessIdList, data, sizeof(data), nullptr) ||
        list->NumberOfProcessIdsInList > 8) return;
    for (DWORD i=0;i<list->NumberOfProcessIdsInList;++i) {
        const auto pid = static_cast<DWORD>(list->ProcessIdList[i]);
        const HANDLE p = OpenProcess(PROCESS_VM_READ|PROCESS_QUERY_INFORMATION,FALSE,pid);
        if (!p) continue;
        wchar_t path[2048]{};
        DWORD size = 2048;
        BOOL member = FALSE;
        std::error_code ec;
        if (IsProcessInJob(p,nullptr,&member) && member && QueryFullProcessImageNameW(p,0,path,&size) &&
            std::filesystem::equivalent(path,fixture,ec)) {
            SymSetOptions(SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS | SYMOPT_DEFERRED_LOADS);
            if (SymInitialize(p,".",TRUE)) {
                sample_test_vim(p,pid);
                Sleep(250);
                sample_test_vim(p,pid);
                SymCleanup(p);
            }
        }
        CloseHandle(p);
    }
}
