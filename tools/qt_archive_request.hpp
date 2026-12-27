#pragma once

#include <windows.h>
#include <sstream>
#include <stdexcept>
#include <string>

namespace termforge::archive {
struct GridRequest {
    char action{};
    int columns{};
    int rows{};
};

// The driver renames a closed .tmp file into place. Windows can report the
// new name while the renaming handle still has DELETE access. Admit that
// handle, but never request write access or permit a live writer.
inline GridRequest read_request(const std::string& name) {
    const auto file = CreateFileA(name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        throw std::runtime_error("request-open-" + std::to_string(error));
    }
    char data[16]{};
    DWORD count{};
    const auto read = ReadFile(file, data, static_cast<DWORD>(sizeof(data)), &count, nullptr);
    const auto closed = CloseHandle(file);
    if (!read || !closed || count == 0 || count >= sizeof(data))
        throw std::runtime_error("request-read");
    GridRequest result{data[0]};
    if (result.action == 'G') {
        std::istringstream sizes(std::string(data + 1, count - 1));
        if (!(sizes >> result.columns >> result.rows) || !sizes.eof() ||
            result.columns < 12 || result.columns > 500 || result.rows < 12 || result.rows > 500)
            throw std::runtime_error("request-size");
    } else if (count != 1) {
        throw std::runtime_error("request-format");
    }
    return result;
}
} // namespace termforge::archive
