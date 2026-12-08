#pragma once

// Where a test writes its files: a folder of this process's own, under the
// machine's temporary folder. Two runs at once - two worktrees, or ctest
// running the cases side by side - do not clear or overwrite each other's
// files, as they did when every run used the same folder names.
//
// The folder is removed when the run ends (scratch.cpp).

#include <filesystem>
#include <string>

#include <process.h>

namespace geolabeller::testing {

inline std::filesystem::path scratch_root() {
    return std::filesystem::temp_directory_path() / "geolabeller_tests" /
           ("run_" + std::to_string(_getpid()));
}

}  // namespace geolabeller::testing
