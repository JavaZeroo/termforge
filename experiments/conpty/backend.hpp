// Explicit ConPTY API-family ownership; original implementation, MIT.
#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace tf_conpty {
class Backend {
public:
    enum class GlyphWidth { Default, Console };
private:
    struct Api {
        HMODULE module = nullptr;
        decltype(&::CreatePseudoConsole) create = ::CreatePseudoConsole;
        HRESULT (WINAPI* create_with_queries)(COORD, HANDLE, HANDLE, DWORD, const uint8_t*, HPCON*) = nullptr;
        std::array<uint8_t, 16> query_identity{};
        HRESULT (WINAPI* clear)(HPCON, BOOL) = nullptr;
        decltype(&::ResizePseudoConsole) resize = ::ResizePseudoConsole;
        HRESULT (WINAPI* resize_with_map)(HPCON, COORD, const uint8_t*) = nullptr;
        decltype(&::ClosePseudoConsole) close = ::ClosePseudoConsole;
        ~Api() { if (module) FreeLibrary(module); }
    };
    std::shared_ptr<const Api> api_;
    DWORD creation_flags_ = 0;
    explicit Backend(std::shared_ptr<const Api> api, DWORD flags = 0)
        : api_(std::move(api)), creation_flags_(flags) {}

    // Keep both files open without write/delete sharing from verification
    // through module load, so the checked pair cannot be replaced mid-load.
    class File {
        HANDLE handle_ = INVALID_HANDLE_VALUE;
    public:
        explicit File(const std::filesystem::path& path) {
            handle_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle_ == INVALID_HANDLE_VALUE) throw std::runtime_error("ConPTY backend file unavailable");
        }
        ~File() { if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_); }
        File(const File&) = delete;
        File& operator=(const File&) = delete;
        HANDLE get() const { return handle_; }
    };
    static std::string digest(HANDLE file) {
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        struct Cleanup {
            BCRYPT_ALG_HANDLE& algorithm;
            BCRYPT_HASH_HANDLE& hash;
            ~Cleanup() {
                if (hash) BCryptDestroyHash(hash);
                if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
            }
        } cleanup{algorithm, hash};
        const auto check = [](NTSTATUS status) {
            if (status < 0) throw std::runtime_error("ConPTY backend identity check failed");
        };
        check(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
        check(BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0));
        std::array<unsigned char, 65536> buffer{};
        DWORD count = 0;
        size_t total = 0;
        for (;;) {
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
                throw std::runtime_error("ConPTY backend identity read failed");
            if (!count) break;
            total += count;
            if (total > 8 * 1024 * 1024) throw std::runtime_error("ConPTY backend file too large");
            check(BCryptHashData(hash, buffer.data(), count, 0));
        }
        std::array<unsigned char, 32> bytes{};
        check(BCryptFinishHash(hash, bytes.data(), static_cast<ULONG>(bytes.size()), 0));
        static constexpr char hex[] = "0123456789abcdef";
        std::string value;
        for (const auto byte : bytes) { value += hex[byte >> 4]; value += hex[byte & 15]; }
        return value;
    }
    static Backend load_side_by_side(const std::filesystem::path& directory, GlyphWidth width,
                                     const char* dll_sha256, const char* host_sha256,
                                     const std::array<uint8_t, 16>* query_identity = nullptr) {
        if (sizeof(void*) != 8 || !directory.is_absolute())
            throw std::runtime_error("ConPTY reviewed backend requires x64 and an absolute directory");
        const auto canonical = std::filesystem::canonical(directory);
        const auto dll = canonical / L"conpty.dll";
        File dll_file(dll), host_file(canonical / L"OpenConsole.exe");
        if (digest(dll_file.get()) != dll_sha256 || digest(host_file.get()) != host_sha256)
            throw std::runtime_error("ConPTY reviewed backend identity mismatch");
        auto api = std::make_shared<Api>();
        api->module = LoadLibraryExW(dll.c_str(), nullptr,
                                    LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!api->module) throw std::runtime_error("ConPTY reviewed backend load failed");
        if (query_identity) {
            api->create_with_queries = reinterpret_cast<decltype(api->create_with_queries)>(
                GetProcAddress(api->module, "ConptyCreatePseudoConsoleWithOrderedQueries"));
            if (!api->create_with_queries)
                throw std::runtime_error("Fixed ConPTY is missing ConptyCreatePseudoConsoleWithOrderedQueries");
            api->clear = reinterpret_cast<decltype(api->clear)>(GetProcAddress(api->module, "ConptyClearPseudoConsole"));
            if (!api->clear)
                throw std::runtime_error("Fixed ConPTY is missing ConptyClearPseudoConsole");
            api->query_identity = *query_identity;
        } else {
            api->create = reinterpret_cast<decltype(api->create)>(GetProcAddress(api->module, "ConptyCreatePseudoConsole"));
            if (!api->create) throw std::runtime_error("ConPTY reviewed backend API missing");
        }
        api->resize = reinterpret_cast<decltype(api->resize)>(GetProcAddress(api->module, "ConptyResizePseudoConsole"));
        api->resize_with_map = reinterpret_cast<decltype(api->resize_with_map)>(
            GetProcAddress(api->module, "ConptyResizePseudoConsoleWithMap"));
        api->close = reinterpret_cast<decltype(api->close)>(GetProcAddress(api->module, "ConptyClosePseudoConsole"));
        if (!api->resize || !api->close)
            throw std::runtime_error("ConPTY reviewed backend API missing");
        wchar_t loaded[32768]{};
        const auto count = GetModuleFileNameW(api->module, loaded, 32768);
        if (!count || count >= 32768 || !std::filesystem::equivalent(dll, loaded))
            throw std::runtime_error("ConPTY reviewed backend module identity differs");
        if (width != GlyphWidth::Default && width != GlyphWidth::Console)
            throw std::runtime_error("ConPTY reviewed glyph width policy invalid");
        // The fixed 1.25 conpty.h defines GLYPH_WIDTH_CONSOLE as 0x18.
        return Backend(std::move(api), width == GlyphWidth::Console ? 0x18 : 0);
    }
public:
    static Backend system() {
        static const auto api = std::make_shared<const Api>();
        return Backend(api);
    }
    static Backend reviewed_side_by_side(const std::filesystem::path& directory,
                                        GlyphWidth width = GlyphWidth::Default) {
        // Diagnostic probes can explicitly load the original NuGet pair.
        return load_side_by_side(directory, width,
            "feeef341d891643c62d30b6b07800bc70f0bc148f44cb8c3bee84aa557ae805a",
            "3d66b23d0a71bb8eed2b77edc8b9df9bf54ce6c8fb74c863a30e760997f80586");
    }
private:
    static Backend configured_pair(const std::array<uint8_t, 16>* query_identity) {
#ifdef TERMFORGE_CONPTY_SIDEBYSIDE
        wchar_t image[32768]{};
        const auto count = GetModuleFileNameW(nullptr, image, 32768);
        if (!count || count >= 32768) throw std::runtime_error("ConPTY backend executable location unavailable");
        auto backend = load_side_by_side(std::filesystem::path(image).parent_path() / L"conpty-backend",
                                         GlyphWidth::Console, TERMFORGE_CONPTY_DLL_SHA256, TERMFORGE_CONPTY_HOST_SHA256,
                                         query_identity);
        if (query_identity) backend.creation_flags_ |= 0x40; // Fixed Qt host's bounded mark layout.
#ifdef TERMFORGE_CONPTY_REQUIRE_RESIZE_MAP
        if (!backend.supports_resize_map()) throw std::runtime_error("ConPTY native resize map API missing");
#endif
        return backend;
#else
        if (query_identity) throw std::runtime_error("The Qt product entry requires the fixed bundled ConPTY backend");
        return system();
#endif
    }
public:
    static Backend configured() { return configured_pair(nullptr); }
    static Backend for_qt_product(const std::array<uint8_t, 16>& query_identity) {
        return configured_pair(&query_identity);
    }
    HRESULT create(COORD size, HANDLE input, HANDLE output, DWORD flags, HPCON* console) const {
        if ((creation_flags_ & 0x18) && (flags & 0x18) && (flags & 0x18) != (creation_flags_ & 0x18)) return E_INVALIDARG;
        if (api_->create_with_queries)
            return api_->create_with_queries(size, input, output, flags | creation_flags_, api_->query_identity.data(), console);
        return api_->create(size, input, output, flags | creation_flags_, console);
    }
    HRESULT clear_screen(HPCON console) const {
        return api_->clear ? api_->clear(console, FALSE) : E_NOTIMPL;
    }
    HRESULT resize(HPCON console, COORD size) const { return api_->resize(console, size); }
    HRESULT resize_with_map(HPCON console, COORD size, const std::array<uint8_t, 16>& token) const {
        return api_->resize_with_map ? api_->resize_with_map(console, size, token.data()) : E_NOTIMPL;
    }
    void close(HPCON console) const { api_->close(console); }
    bool side_by_side() const { return api_->module != nullptr; }
    bool supports_resize_map() const { return api_->resize_with_map != nullptr; }
    DWORD creation_flags() const { return creation_flags_; }
};
} // namespace tf_conpty
