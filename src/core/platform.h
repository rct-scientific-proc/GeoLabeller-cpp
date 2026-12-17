#pragma once

// What Windows and Linux do differently, asked for in one place: each
// answer's two forms sit side by side in platform.cpp, and the rest of the
// code has no need of either system's own headers for them.

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace geolabeller {

// The running process's number.
int process_id();

// ``when`` as a calendar date and time, in UTC and in this machine's zone.
std::tm utc_calendar(std::time_t when);
std::tm local_calendar(std::time_t when);

// Python's os.path.normcase. On Windows "/" becomes "\" and the letters
// are lower-cased by the system's own rule (the invariant locale), so two
// spellings of one file come out the same. Elsewhere a file has one
// spelling, and the text comes back as it is.
std::string path_normcase(std::string_view path);

// Python's os.replace(source, target): ``source`` takes ``target``'s place
// in one step. Windows refuses a read-only target, as Python does there.
// The system's error when it fails, none when it worked.
std::error_code replace_file(const std::filesystem::path& source,
                             const std::filesystem::path& target);

// How Python words an OSError of this system for ``error``, without the
// path: "[WinError 5] Access is denied" on Windows, "[Errno 13] Permission
// denied" elsewhere. No full stop or line end.
std::string os_error_words(const std::error_code& error);

// An environment variable holding a path; nothing when unset or empty.
std::optional<std::filesystem::path> environment_path(const char* name);

// Sets an environment variable of this process; an empty value clears it.
// False when the system refused.
bool set_environment(const char* name, const std::filesystem::path& value);

// fopen for a path of any characters ("rb", "wb", ...): null when it
// cannot be opened, errno saying why.
std::FILE* open_file(const std::filesystem::path& file, const char* mode);

// Hands ``file`` to the program this system opens its kind with. False
// when there is none, or the system refused.
bool open_with_system(const std::filesystem::path& file);

}  // namespace geolabeller
