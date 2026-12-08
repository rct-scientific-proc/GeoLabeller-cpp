#include "core/paths.h"

#include <windows.h>
#include <shellapi.h>

#include <cstdlib>

namespace geolabeller {

namespace {

std::string narrow(const wchar_t* wide) {
    if (wide == nullptr || *wide == L'\0') return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0,
                                         nullptr, nullptr);
    std::string out(static_cast<size_t>(size > 0 ? size - 1 : 0), '\0');
    if (size > 1) {
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), size, nullptr,
                            nullptr);
    }
    return out;
}

}  // namespace

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path from_utf8(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::filesystem::path executable_dir() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length < buffer.size()) {
            buffer.resize(length);
            break;
        }
        buffer.resize(buffer.size() * 2);       // a long path: ask again
    }
    return std::filesystem::path(buffer).parent_path();
}

std::string operating_system() {
    // Asked of the system itself: the documented calls answer with the
    // version a program without a manifest is told it runs on.
    using Asked = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    const HMODULE system = GetModuleHandleW(L"ntdll.dll");
    const Asked ask =
        system == nullptr
            ? nullptr
            : reinterpret_cast<Asked>(reinterpret_cast<void*>(
                  GetProcAddress(system, "RtlGetVersion")));
    if (ask == nullptr || ask(&info) != 0) return "Windows";
    const char* name = "Windows";
    if (info.dwMajorVersion == 10) {
        name = info.dwBuildNumber >= 22000 ? "Windows 11" : "Windows 10";
    }
    return std::string(name) + " (" + std::to_string(info.dwMajorVersion) +
           "." + std::to_string(info.dwMinorVersion) + "." +
           std::to_string(info.dwBuildNumber) + ")";
}

std::vector<std::string> utf8_args() {
    std::vector<std::string> args;
    int count = 0;
    wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == nullptr) return args;
    for (int i = 0; i < count; ++i) args.push_back(narrow(wide[i]));
    LocalFree(wide);
    return args;
}

std::filesystem::path settings_dir() {
    if (const wchar_t* chosen = _wgetenv(L"GEOLABELLER_SETTINGS_DIR");
        chosen != nullptr && *chosen != L'\0') {
        return std::filesystem::path(chosen);
    }
    if (const wchar_t* local = _wgetenv(L"LOCALAPPDATA");
        local != nullptr && *local != L'\0') {
        // Not "GeoLabeller": that name is the Python app's.
        return std::filesystem::path(local) / L"GeoLabellerCpp";
    }
    return executable_dir();
}

}  // namespace geolabeller
