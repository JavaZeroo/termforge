#pragma once
// Diagnostic branch only. The CI supervisor creates this mapping per run.
// Log size changes and record counts, never key contents. All accesses
// occur under the existing console lock.
namespace r28
{
    inline unsigned* trace() noexcept
    {
        static auto* const page = []() noexcept -> unsigned* {
            wchar_t name[128]{};
            const auto n = GetEnvironmentVariableW(L"TF_R28_MAP", name, 128);
            if (!n || n >= 128) return nullptr;
            const auto handle = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
            if (!handle) return nullptr;
            const auto result = static_cast<unsigned*>(MapViewOfFile(handle, FILE_MAP_WRITE, 0, 0, 65536));
            CloseHandle(handle);
            return result;
        }();
        return page;
    }
    inline bool defer = false;
    inline bool changed = false;
    inline bool active = false;
    inline void record(unsigned op, int x = 0, int y = 0, size_t n = 0) noexcept
    {
        if (auto p = trace(); p && active)
        {
            if (p[0] >= 4095) { p[2] = 1; return; }
            const auto at = 4 + 4 * p[0]++;
            p[at] = op;
            p[at+1] = static_cast<unsigned>(x);
            p[at+2] = static_cast<unsigned>(y);
            p[at+3] = static_cast<unsigned>(n);
        }
    }
}
