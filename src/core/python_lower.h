#pragma once

#include <string>
#include <string_view>

namespace geolabeller {

// Python's str.lower() on UTF-8 text: every code point to its lower case
// by the Unicode tables of the Python the app runs on, a capital sigma at
// the end of a word to the final sigma, U+0130 to "i" and a combining dot.
// Not the C library's tolower, and not Windows' own lower-casing: the
// Python app compares path components and file names lower-cased this
// way, and two names are the same file here exactly when they are there.
// Bytes that are not UTF-8 are passed on as they are.
std::string python_lower(std::string_view text);

}  // namespace geolabeller
