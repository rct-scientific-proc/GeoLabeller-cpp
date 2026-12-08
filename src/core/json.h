#pragma once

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

}  // namespace geolabeller
