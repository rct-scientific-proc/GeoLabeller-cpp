#pragma once

// A project file as this window last read or wrote it, to tell before a
// save whether somebody else has saved it since: another window, or
// another person on a shared drive. The Python app's
// MainWindow._file_state and _changed_on_disk.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace geolabeller {

struct FileSeen {
    std::string key;                // file_key of its path
    std::uintmax_t size = 0;
    std::int64_t modified = 0;      // in the file system's own ticks
    std::string digest;             // sha256 of its bytes

    bool operator==(const FileSeen&) const = default;
};

// One spelling of a file's path, to compare two of them by: absolute, its
// separators the system's, and without regard to case.
std::string file_key(const std::filesystem::path& file);

// The file as it is now; nothing when it is not there or cannot be read.
// With ``seen``, an earlier state of it: that same state when the size
// and the time still match, without reading the file.
std::optional<FileSeen> file_state(const std::filesystem::path& file,
                                   const FileSeen* seen = nullptr);

// Is the file no longer the one seen? Its size or time AND its bytes must
// differ: a file touched, or copied back as it was, is the same file, and
// ``seen`` is brought up to date. False when the file is gone or cannot
// be read: the save that follows says so itself.
bool changed_since(const std::filesystem::path& file, FileSeen& seen);

}  // namespace geolabeller
