#pragma once

#include <string>
#include <string_view>

namespace geolabeller {

// One spelling for one file, so an image cannot become two: the path with
// "..", "." and doubled separators settled, and "/" as the separator. The
// same answer as the Python app's labels.canonical_path on Windows, which
// is what project files hold. Letter case is kept as given.
std::string canonical_path(std::string_view path);

// The last component of a path, either separator: "D:/a/b.tif" -> "b.tif".
std::string base_name(std::string_view path);

// The last component without its extension: "D:/a/b.tif" -> "b".
std::string stem(std::string_view path);

// The extension without its dot, lower case: "D:/a/B.TIF" -> "tif".
std::string extension_lower(std::string_view path);

}  // namespace geolabeller
