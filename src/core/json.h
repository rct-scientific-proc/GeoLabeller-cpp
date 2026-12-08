#pragma once

#include <optional>
#include <string>

#include <nlohmann/json.hpp>

namespace geolabeller {

// Insertion-ordered, as Python's dict is: a file written here lists its
// fields in the order the Python app writes them.
using Json = nlohmann::ordered_json;

// The text json.dumps(value, indent=2) gives in Python: two-space indent,
// non-ASCII characters escaped as \uXXXX, floats in their shortest form
// that reads back the same.
std::string dump_as_python(const Json& value);

// json.dumps(value, sort_keys=True, separators=(",", ":")): one line, keys
// sorted. For fingerprints, not for files.
std::string dump_canonical(const Json& value);

// json.dumps(value, indent=indent, ensure_ascii=ensure_ascii) exactly as
// Python writes it, for a file another program owns that has to come back
// as Python would have written it (a Model Review file, written back):
//
//   - with an indent: every member and item on a line of its own, indented
//     by ``indent`` spaces a level (0 = new lines, no spaces); "," at a
//     line's end and ": " between a key and its value. Without one: one
//     line, ", " and ": ".
//   - an empty list or object as [] and {}.
//   - floats as Python's repr() spells them (1e-05, 1e+16, -0.0, 5e-324,
//     1.7976931348623157e+308), and a float that is a whole number with
//     ".0"; NaN, Infinity and -Infinity as Python writes them (allow_nan).
//   - text: '"', '\' and the control characters escaped (\n, \r, \t, \b,
//     \f, the others as \u00XX in lower case). With ``ensure_ascii`` every
//     character past ASCII, and DEL, as \uXXXX (a surrogate pair above
//     U+FFFF); without it, written as its UTF-8.
//
// Line ends are "\n": the caller writing a file in text mode on Windows
// turns them into "\r\n", as Python's own text-mode write does. An integer
// is written as it is held; python_json_load keeps one beyond 64 bits as a
// float, which comes out in float form (Python keeps the digits).
std::string dump_python(const Json& value, std::optional<int> indent,
                        bool ensure_ascii);

}  // namespace geolabeller
