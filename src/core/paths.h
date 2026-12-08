#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace geolabeller {

// Paths cross the app as UTF-8 strings (GDAL, the file dialog and the
// project file all speak UTF-8); std::filesystem::path is used at the edges.
std::string to_utf8(const std::filesystem::path& path);
std::filesystem::path from_utf8(std::string_view text);

// The folder the running executable is in.
std::filesystem::path executable_dir();

// "Windows 11 (10.0.26100)": what a problem report wants to know.
std::string operating_system();

// The command line as UTF-8, program name first. Not argv: on Windows that
// is in the ANSI code page and loses characters outside it.
std::vector<std::string> utf8_args();

// Where the app keeps what it remembers per user. Everything goes through
// here so a test run can point it elsewhere (GEOLABELLER_SETTINGS_DIR) and
// never touch the user's real settings.
std::filesystem::path settings_dir();

}  // namespace geolabeller
