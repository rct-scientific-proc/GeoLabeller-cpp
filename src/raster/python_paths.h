#pragma once

// Internal to the raster library: not for the app to include.
//
// Paths as the Python app's pathlib and os.path handle them on Windows
// (a drive, either separator read); off Windows they are written with "/".
// The exports build the names of the files they write with Path(...) /
// part, and say what went wrong in Python's words; a copy written here
// goes to the same place under the same name, and a failure reads the
// same.

#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace geolabeller::raster::pypath {

// A path as pathlib holds it: drive ("C:", "\\server\share"), root ("\" or
// nothing) and the parts after them, "." parts and empty ones left out.
struct Parsed {
    std::string drive;
    std::string root;
    std::vector<std::string> tail;

    // The last part, "" when there is none.
    std::string name() const;
};

// Path(path)
Parsed parse_path(const std::string& path);

// Path(first) / more[0] / more[1]...: a part with a root or a drive of its
// own replaces what came before it, as os.path.join has it.
Parsed join_paths(const std::string& first,
                  const std::vector<std::string>& more);

// str(path): the system's separator between the parts ("\" on Windows,
// "/" elsewhere). as_posix(): "/" between them, everywhere.
std::string as_native(const Parsed& path);
std::string as_posix(const Parsed& path);

// os.path.splitext() of a file name: (stem, suffix). A name of dots
// alone, or one that only starts with them, has no suffix.
std::pair<std::string, std::string> split_ext(const std::string& name);

// os.path.basename(): what follows the last separator, a drive never part
// of it.
std::string base_name(const std::string& path);

// repr() of a str.
std::string python_repr(const std::string& text);

// str() of the OSError Python raises when a call of the system fails:
// "[WinError 5] Access is denied: 'C:\\out\\a.tif'", with a second path
// after " -> " for a rename. The sentence is the system's own.
std::string os_error_text(const std::error_code& failure,
                          const std::string& path,
                          const std::string& second = {});

// Path.mkdir(parents=True, exist_ok=True). False with Python's words for
// the failure in ``error``.
bool make_folders(const std::filesystem::path& folder, std::string& error);

}  // namespace geolabeller::raster::pypath
