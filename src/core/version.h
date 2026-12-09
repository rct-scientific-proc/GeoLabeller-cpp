#pragma once

#include <string>

namespace geolabeller {

// The C++ app's own version (cpp/CMakeLists.txt): the Python release's
// number, which the two installers share.
const char* version();

// The product's name. It is a program of its own, installed beside the
// Python app ("GeoLabeller") and released with it: both installers on
// every release page, under different names (Ryan, 2026-12-08). The same
// name is in packaging/GeoLabeller.wxs (ProductName), packaging/
// build_msi.ps1 ($ProductFile, the MSI's file name) and src/app/
// GeoLabeller.rc.in (what Windows says of the file): change them together.
inline constexpr const char* kProductName = "GeoLabeller Slim";

// What the app calls itself: "GeoLabeller Slim v3.0.0", as the Python app
// says "GeoLabeller v3.0.0".
std::string app_title();

}  // namespace geolabeller
