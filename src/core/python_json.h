#pragma once

// Reading JSON as the Python app reads it: json.load() of a file opened
// as UTF-8 text. Where a file from somewhere else is shown to the user
// with Python's own account of what is wrong in it ("Expecting ','
// delimiter: line 3 column 5 (char 41)"), the account has to be the same
// one, and so does what is let through: NaN and Infinity, a number too
// large for a float, the last of two equal keys.
//
// Project files the app wrote itself are read by core/project_io.

#include <stdexcept>
#include <string>
#include <string_view>

#include "core/json.h"

namespace geolabeller {

// The text is not JSON, or not UTF-8. what() is the text of the Python
// exception: json.JSONDecodeError's, UnicodeDecodeError's, or the
// ValueError for an integer of more than 4300 digits.
class PythonJsonError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Arrays and objects may be nested this deep. Python's own limit is the
// stack it runs on (some 14,000 levels on the app's main thread, and the
// error there is one the app does not catch); a project file is under
// ten.
inline constexpr size_t kPythonJsonMaxDepth = 1000;

// The value in ``bytes``, the content of a file. Differences from Python:
// an integer outside 64 bits is kept as a floating-point number, and half
// of a surrogate pair written as an escape becomes U+FFFD.
Json python_json_load(std::string_view bytes);

}  // namespace geolabeller
