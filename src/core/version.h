#pragma once

#include <string>

namespace geolabeller {

// The C++ app's own version (CMakeLists.txt). Until 3.0.3 it was the
// Python release's number; from 3.0.4 Slim is released by itself and
// numbered by itself.
const char* version();

// The product's name. It is a program of its own, installed beside the
// Python app ("GeoLabeller"), under a different name (Ryan, 2026-12-08).
// The same name is in packaging/GeoLabeller.wxs (ProductName), packaging/
// build_msi.ps1 ($ProductFile, the MSI's file name) and src/app/
// GeoLabeller.rc.in (what Windows says of the file): change them together.
inline constexpr const char* kProductName = "GeoLabeller Slim";

// What the app calls itself: "GeoLabeller Slim v3.0.0", as the Python app
// says "GeoLabeller v3.0.0".
std::string app_title();

// What the program says of its licence, from 3.0.4: the notices the GNU
// General Public License asks a program to show (section 5 d, and "How
// to Apply These Terms"), in the Python app's words (its app/about.py).
// README.md says the same; tests/test_licence.cpp holds the two together.
inline constexpr const char* kLicenceId = "GPL-3.0-or-later";
inline constexpr const char* kLicenceName = "GNU General Public License";
inline constexpr const char* kLicenceUrl =
    "https://www.gnu.org/licenses/gpl-3.0.html";
inline constexpr const char* kSourceUrl =
    "https://github.com/rct-scientific-proc/GeoLabeller-cpp";
inline constexpr const char* kCopyright =
    "Copyright (C) 2026 RCT Scientific Processing";
// A line each: the About window does not wrap its text.
inline constexpr const char* kLegalNotice[] = {
    "This program is free software: you can redistribute it and/or modify it",
    "under the terms of the GNU General Public License as published by the",
    "Free Software Foundation, either version 3 of the License, or (at your",
    "option) any later version. It comes with ABSOLUTELY NO WARRANTY, to the",
    "extent permitted by law. License... shows the license.",
};

// What License... says when the licence's file is not beside the program:
// a damaged install must still say its licence.
std::string licence_missing_text(const std::string& file);

}  // namespace geolabeller
