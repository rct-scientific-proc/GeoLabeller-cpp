#pragma once

// Reading what the oracle scripts of the exchange modules wrote: files as
// their bytes, and numbers that may be "nan", "inf" or "-inf".

#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>

#include "core/json.h"
#include "core/paths.h"

namespace geolabeller::testing {

// The file's bytes, line ends and all.
inline std::string file_bytes(const std::string& path) {
    std::ifstream in(from_utf8(path), std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

inline Json json_file(const std::string& path) {
    return Json::parse(file_bytes(path));
}

// A number as the scripts write one.
inline double number_of(const Json& value) {
    if (value.is_string()) {
        const std::string text = value.get<std::string>();
        if (text == "inf") return std::numeric_limits<double>::infinity();
        if (text == "-inf") return -std::numeric_limits<double>::infinity();
        return std::numeric_limits<double>::quiet_NaN();
    }
    return value.get<double>();
}

inline std::optional<double> optional_number(const Json& value) {
    if (value.is_null()) return std::nullopt;
    return number_of(value);
}

// The same value to the last bit: -0.0 is not 0.0, and any NaN is NaN.
inline bool same_number(double a, double b) {
    if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

inline bool same_number(std::optional<double> a, std::optional<double> b) {
    if (!a || !b) return !a && !b;
    return same_number(*a, *b);
}

// The bytes a string of hexadecimal digits stands for.
inline std::string from_hex(const std::string& hex) {
    const auto digit = [](char c) {
        return c <= '9' ? c - '0' : c - 'a' + 10;
    };
    std::string out;
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        out += static_cast<char>((digit(hex[i]) << 4) | digit(hex[i + 1]));
    }
    return out;
}

}  // namespace geolabeller::testing
