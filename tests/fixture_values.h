#pragma once

// Reading what the oracle scripts of the exchange modules wrote: files as
// their bytes, numbers that may be "nan", "inf" or "-inf", documents held
// in pieces, and the documents made from one by changing a byte.

#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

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

// A number from its 64 bits as sixteen hexadecimal digits, the sign first:
// how a script writes a number that has to arrive exactly, a NaN's sign
// included.
inline double number_from_bits(const std::string& hex) {
    return std::bit_cast<double>(std::stoull(hex, nullptr, 16));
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

// The bytes of a file as a fixture holds one: {"text": ...}, {"hex": ...}
// where the bytes are not text, or {"parts": [[kind, piece, count], ...]}
// - the pieces in order, each ``count`` times over, a piece being text
// ("t"), hexadecimal ("h") or one of the fixture's named blobs ("b").
inline std::string document_bytes(const Json& entry, const Json& blobs) {
    if (entry.contains("text")) return entry["text"].get<std::string>();
    if (entry.contains("hex")) {
        return from_hex(entry["hex"].get<std::string>());
    }
    std::string out;
    for (const Json& part : entry["parts"]) {
        const std::string kind = part[0].get<std::string>();
        const std::string value = part[1].get<std::string>();
        const std::string piece =
            kind == "t" ? value
            : kind == "h" ? from_hex(value)
                          : from_hex(blobs[value].get<std::string>());
        const auto count = part[2].get<size_t>();
        out.reserve(out.size() + piece.size() * count);
        for (size_t i = 0; i < count; ++i) out += piece;
    }
    return out;
}

// Bytes for a failure's message: ASCII as it is, anything else as \xNN.
inline std::string printable(std::string_view bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (const char c : bytes.substr(0, 1200)) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x20 && byte < 0x7F && c != '\\') {
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out += "\\x";
            out += digits[byte >> 4];
            out += digits[byte & 0x0F];
        }
    }
    if (bytes.size() > 1200) out += " ...";
    return out;
}

// The 64-bit FNV-1a hash of the bytes, as sixteen hexadecimal digits: how
// a result too long to write out is compared with the script's.
inline std::string fnv_hex(std::string_view bytes) {
    std::uint64_t value = 0xCBF29CE484222325ULL;
    for (const char c : bytes) {
        value ^= static_cast<unsigned char>(c);
        value *= 0x100000001B3ULL;
    }
    static const char* digits = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = digits[value & 0x0F];
        value >>= 4;
    }
    return out;
}

// A document cut short at every length; then, byte by byte, that byte
// dropped and that byte changed for each other byte of ``put``; then each
// byte of ``add`` put in at every place. The order the oracle scripts
// walk in: visit(document, cut_or_dropped) is called once for each, the
// flag true for the ones cut short or a byte shorter.
template <class Visit>
void for_each_derived(const std::string& base, const std::string& put,
                      const std::string& add, Visit visit) {
    for (size_t at = 0; at <= base.size(); ++at) {
        visit(base.substr(0, at), true);
    }
    for (size_t at = 0; at < base.size(); ++at) {
        visit(base.substr(0, at) + base.substr(at + 1), true);
        for (const char value : put) {
            if (value == base[at]) continue;
            std::string changed = base;
            changed[at] = value;
            visit(changed, false);
        }
    }
    for (size_t at = 0; at <= base.size(); ++at) {
        for (const char value : add) {
            visit(base.substr(0, at) + value + base.substr(at), false);
        }
    }
}

}  // namespace geolabeller::testing
