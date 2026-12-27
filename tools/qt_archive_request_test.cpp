// Distinguish a published request from an incompatible open and malformed data.
#include "qt_archive_request.hpp"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {
constexpr char request[] = "request-1-2";

void require(bool value) {
    if (!value) throw std::runtime_error("unexpected publication test result");
}

void put(const char* name, const std::string& contents) {
    std::ofstream stream(name, std::ios::binary);
    stream << contents;
    stream.close();
    require(stream.good());
}

void check_grid() {
    const auto [op, width, height] = termforge::archive::read_request(request);
    require(op == 'G' && width == 72 && height == 21);
}

void expect_error(const std::string& expected) {
    try {
        termforge::archive::read_request(request);
    } catch (const std::runtime_error& failure) {
        require(expected == failure.what());
        return;
    }
    throw std::runtime_error("unexpectedly accepted a request");
}

void verify_publication() {
    put("request.tmp", "G 72 21");
    const auto publisher = CreateFileW(L"request.tmp", DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(publisher != INVALID_HANDLE_VALUE);
    const auto path = std::filesystem::absolute(request).wstring();
    const auto bytes = static_cast<DWORD>(path.size() * sizeof(wchar_t));
    std::vector<unsigned char> storage(sizeof(FILE_RENAME_INFO) + bytes);
    auto& info = *reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
    info.FileNameLength = bytes;
    std::memcpy(info.FileName, path.data(), bytes);
    require(SetFileInformationByHandle(publisher, FileRenameInfo, &info, static_cast<DWORD>(storage.size())) != FALSE);
    require(GetFileAttributesA(request) != INVALID_FILE_ATTRIBUTES);

    // The name is visible before the publishing handle closes. A reader
    // that omits FILE_SHARE_DELETE still sees a sharing violation here.
    const auto previous = CreateFileA(request, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(previous == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION);
    check_grid();
    require(CloseHandle(publisher) != FALSE);
    check_grid();

    const auto exclusive = CreateFileA(request, GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(exclusive != INVALID_HANDLE_VALUE);
    expect_error("request-open-" + std::to_string(ERROR_SHARING_VIOLATION));
    require(CloseHandle(exclusive) != FALSE);
    check_grid();
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        require(std::filesystem::create_directory(argv[1]));
        std::filesystem::current_path(argv[1]);
        verify_publication();
        for (const auto invalid : {"G", "G 72", "G 0 24", "G 80 501", "G 72 21!"}) {
            put(request, invalid);
            expect_error("request-size");
        }
        put(request, "");
        expect_error("request-read");
        put(request, std::string(16, 'g'));
        expect_error("request-read");
        put(request, "gg");
        expect_error("request-format");
        put(request, "g");
        require(termforge::archive::read_request(request).action == 'g');
        std::puts("Published request, sharing violation and malformed input controls passed.");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
