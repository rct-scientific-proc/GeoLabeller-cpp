#include "core/platform.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>

#ifdef _WIN32
#include <windows.h>

#include <process.h>
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace geolabeller {

namespace {

// The system's sentence for an error, as Python trims it: without the full
// stop and the line end Windows puts after it.
std::string trimmed_message(const std::error_code& error) {
    std::string text = error.message();
    while (!text.empty() &&
           (static_cast<unsigned char>(text.back()) <= ' ' || text.back() == '.')) {
        text.pop_back();
    }
    return text;
}

#ifdef _WIN32

std::wstring widen(std::string_view text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(std::max(size, 0)), L'\0');
    if (size > 0) {
        MultiByteToWideChar(CP_UTF8, 0, text.data(),
                            static_cast<int>(text.size()), wide.data(), size);
    }
    return wide;
}

std::string narrow(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int size = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0,
        nullptr, nullptr);
    std::string text(static_cast<size_t>(std::max(size, 0)), '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                            static_cast<int>(wide.size()), text.data(), size,
                            nullptr, nullptr);
    }
    return text;
}

#endif

}  // namespace

int process_id() {
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

std::tm utc_calendar(std::time_t when) {
    std::tm parts{};
#ifdef _WIN32
    gmtime_s(&parts, &when);
#else
    gmtime_r(&when, &parts);
#endif
    return parts;
}

std::tm local_calendar(std::time_t when) {
    std::tm parts{};
#ifdef _WIN32
    localtime_s(&parts, &when);
#else
    localtime_r(&when, &parts);
#endif
    return parts;
}

std::string path_normcase(std::string_view path) {
    std::string text(path);
#ifdef _WIN32
    std::replace(text.begin(), text.end(), '/', '\\');
    if (text.empty()) return text;
    const std::wstring wide = widen(text);
    if (wide.empty()) return text;
    // The call Python's os.path.normcase makes.
    const int size =
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.data(),
                      static_cast<int>(wide.size()), nullptr, 0, nullptr,
                      nullptr, 0);
    if (size <= 0) return text;
    std::wstring lowered(static_cast<size_t>(size), L'\0');
    const int mapped =
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.data(),
                      static_cast<int>(wide.size()), lowered.data(), size,
                      nullptr, nullptr, 0);
    if (mapped <= 0) return text;
    lowered.resize(static_cast<size_t>(mapped));
    return narrow(lowered);
#else
    return text;
#endif
}

std::error_code replace_file(const std::filesystem::path& source,
                             const std::filesystem::path& target) {
#ifdef _WIN32
    // MoveFileExW with MOVEFILE_REPLACE_EXISTING, as Python calls it. Not
    // std::filesystem::rename, which replaces a read-only file.
    if (MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        return {};
    }
    return {static_cast<int>(GetLastError()), std::system_category()};
#else
    if (::rename(source.c_str(), target.c_str()) == 0) return {};
    return {errno, std::generic_category()};
#endif
}

std::string os_error_words(const std::error_code& error) {
#ifdef _WIN32
    return "[WinError " + std::to_string(error.value()) + "] " +
           trimmed_message(error);
#else
    return "[Errno " + std::to_string(error.value()) + "] " +
           trimmed_message(error);
#endif
}

std::optional<std::filesystem::path> environment_path(const char* name) {
#ifdef _WIN32
    const wchar_t* value = _wgetenv(widen(name).c_str());
    if (value == nullptr || *value == L'\0') return std::nullopt;
    return std::filesystem::path(value);
#else
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') return std::nullopt;
    return std::filesystem::path(value);
#endif
}

bool set_environment(const char* name, const std::filesystem::path& value) {
#ifdef _WIN32
    // An empty value takes the variable away.
    return _wputenv_s(widen(name).c_str(), value.c_str()) == 0;
#else
    if (value.empty()) return ::unsetenv(name) == 0;
    return ::setenv(name, value.c_str(), 1) == 0;
#endif
}

std::FILE* open_file(const std::filesystem::path& file, const char* mode) {
#ifdef _WIN32
    return _wfopen(file.c_str(), widen(mode).c_str());
#else
    return std::fopen(file.c_str(), mode);
#endif
}

bool open_with_system(const std::filesystem::path& file) {
#ifdef _WIN32
    const HINSTANCE result = ShellExecuteW(
        nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    // No program registered for it, or the shell refused: 32 or less.
    return reinterpret_cast<INT_PTR>(result) > 32;
#else
    // xdg-open, which a desktop has. On some it stays until the reader is
    // closed, and the window must not wait for that: a shell starts it in
    // the background and answers at once - 127 when there is no xdg-open.
    char shell[] = "sh";
    char flag[] = "-c";
    char script[] =
        "command -v xdg-open >/dev/null 2>&1 || exit 127; "
        "xdg-open \"$1\" >/dev/null 2>&1 &";
    char name[] = "sh";
    std::string argument = file.string();
    char* const arguments[] = {shell, flag, script, name, argument.data(), nullptr};
    pid_t child = 0;
    if (posix_spawnp(&child, shell, nullptr, nullptr, arguments, environ) != 0) {
        return false;
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

}  // namespace geolabeller
