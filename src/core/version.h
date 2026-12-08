#pragma once

#include <string>

namespace geolabeller {

// The C++ app's own version (cpp/CMakeLists.txt), not the Python release's.
const char* version();

// Built as the released GeoLabeller, in the Python app's place
// (GEOLABELLER_RELEASE, set by packaging/build_msi.ps1 -TakeOver); else the
// draft, installed beside the Python app.
bool is_release_build();

// What the app calls itself: "GeoLabeller v2.11.7" released, as the Python
// app does; "GeoLabeller (C++ draft 2.11.7)" otherwise.
std::string app_title();

}  // namespace geolabeller
