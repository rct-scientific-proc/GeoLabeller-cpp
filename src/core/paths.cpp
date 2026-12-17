#include "core/paths.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <sys/utsname.h>

#include <fstream>
#include <iterator>
#endif

#include <cstdlib>

#include "core/platform.h"

namespace geolabeller {

namespace {

#ifdef _WIN32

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

#else

// PRETTY_NAME of /etc/os-release ("Ubuntu 26.04 LTS"), or nothing.
std::string distribution_name() {
    std::ifstream release("/etc/os-release");
    std::string line;
    while (std::getline(release, line)) {
        constexpr std::string_view key = "PRETTY_NAME=";
        if (line.rfind(key, 0) != 0) continue;
        std::string name = line.substr(key.size());
        if (name.size() >= 2 && name.front() == '"' && name.back() == '"') {
            name = name.substr(1, name.size() - 2);
        }
        return name;
    }
    return {};
}

#endif

}  // namespace

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path from_utf8(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::filesystem::path executable_dir() {
#ifdef _WIN32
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
#else
    std::error_code error;
    const std::filesystem::path self =
        std::filesystem::read_symlink("/proc/self/exe", error);
    if (error || self.empty()) return std::filesystem::current_path(error);
    return self.parent_path();
#endif
}

std::string operating_system() {
#ifdef _WIN32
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
#else
    // "Ubuntu 26.04 LTS (Linux 6.8.0-45-generic)": the distribution, and
    // the kernel it runs on.
    utsname kernel{};
    const std::string running =
        uname(&kernel) == 0
            ? std::string(kernel.sysname) + " " + kernel.release
            : std::string("Linux");
    const std::string distribution = distribution_name();
    if (distribution.empty()) return running;
    return distribution + " (" + running + ")";
#endif
}

std::vector<std::string> utf8_args() {
    std::vector<std::string> args;
#ifdef _WIN32
    int count = 0;
    wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == nullptr) return args;
    for (int i = 0; i < count; ++i) args.push_back(narrow(wide[i]));
    LocalFree(wide);
#else
    // The arguments as the process was given them, a null after each.
    std::ifstream line("/proc/self/cmdline", std::ios::binary);
    const std::string all((std::istreambuf_iterator<char>(line)),
                          std::istreambuf_iterator<char>());
    size_t begin = 0;
    while (begin < all.size()) {
        size_t end = all.find('\0', begin);
        if (end == std::string::npos) end = all.size();
        args.push_back(all.substr(begin, end - begin));
        begin = end + 1;
    }
#endif
    return args;
}

std::filesystem::path settings_dir() {
    if (const auto chosen = environment_path("GEOLABELLER_SETTINGS_DIR")) {
        return *chosen;
    }
    // Not "GeoLabeller": that name is the Python app's.
#ifdef _WIN32
    if (const auto local = environment_path("LOCALAPPDATA")) {
        return *local / L"GeoLabellerCpp";
    }
#else
    // Where a desktop keeps a program's settings: $XDG_CONFIG_HOME, which
    // is ~/.config when it is not set.
    if (const auto config = environment_path("XDG_CONFIG_HOME")) {
        return *config / "GeoLabellerCpp";
    }
    if (const auto home = environment_path("HOME")) {
        return *home / ".config" / "GeoLabellerCpp";
    }
#endif
    return executable_dir();
}

}  // namespace geolabeller
