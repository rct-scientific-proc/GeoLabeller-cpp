#pragma once

// Where a test writes its files: a folder of this process's own, under the
// machine's temporary folder. Two runs at once - two worktrees, or ctest
// running the cases side by side - do not clear or overwrite each other's
// files, as they did when every run used the same folder names.
//
// The folder is removed when the run ends (scratch.cpp).

#include <cstdio>
#include <filesystem>
#include <random>
#include <string>

#include "core/platform.h"

namespace geolabeller::testing {

// This run's name for its folders: the process's number and a token of its
// own. A run that could not remove its folder (a file still open) leaves it
// behind, and a later process given the same number found its files there:
// the chip store test saw its chips saved already and read none.
inline const std::string& run_token() {
    static const std::string token = [] {
        std::random_device random;
        char text[16];
        std::snprintf(text, sizeof text, "%08x", static_cast<unsigned>(random()));
        return std::to_string(geolabeller::process_id()) + "-" + text;
    }();
    return token;
}

inline std::filesystem::path scratch_root() {
    return std::filesystem::temp_directory_path() / "geolabeller_tests" /
           ("run_" + run_token());
}

}  // namespace geolabeller::testing
