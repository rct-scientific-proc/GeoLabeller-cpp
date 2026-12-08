#include "core/python_json.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

#include "core/python_text.h"

namespace geolabeller {

namespace {

bool continues(unsigned char byte) { return (byte & 0xC0) == 0x80; }

[[noreturn]] void undecodable(std::string_view bytes, size_t from, size_t to,
                              const char* reason) {
    char text[160];
    if (to - from == 1) {
        std::snprintf(text, sizeof text,
                      "'utf-8' codec can't decode byte 0x%02x in position "
                      "%zu: %s",
                      static_cast<unsigned>(
                          static_cast<unsigned char>(bytes[from])),
                      from, reason);
    } else {
        std::snprintf(text, sizeof text,
                      "'utf-8' codec can't decode bytes in position "
                      "%zu-%zu: %s",
                      from, to - 1, reason);
    }
    throw PythonJsonError(text);
}

// The file as Python's open(path, encoding="utf-8") hands it over: the
// characters, with "\r\n" and a lone "\r" each read as "\n". A byte that
// is not UTF-8 is refused in the decoder's own words (CPython's, which
// tell a bad first byte from a bad following one and from a cut-off end).
std::u32string decoded_text(std::string_view bytes) {
    constexpr const char* kStart = "invalid start byte";
    constexpr const char* kContinuation = "invalid continuation byte";
    constexpr const char* kEnd = "unexpected end of data";
    std::u32string out;
    out.reserve(bytes.size());
    const size_t size = bytes.size();
    const auto byte = [&](size_t i) {
        return static_cast<unsigned char>(bytes[i]);
    };
    size_t i = 0;
    while (i < size) {
        const unsigned char lead = byte(i);
        const size_t left = size - i;
        char32_t c = 0;
        size_t length = 1;
        if (lead < 0x80) {
            c = lead;
        } else if (lead < 0xE0) {
            if (lead < 0xC2) undecodable(bytes, i, i + 1, kStart);
            if (left < 2) undecodable(bytes, i, size, kEnd);
            if (!continues(byte(i + 1))) {
                undecodable(bytes, i, i + 1, kContinuation);
            }
            c = ((lead & 0x1Fu) << 6) | (byte(i + 1) & 0x3Fu);
            length = 2;
        } else if (lead < 0xF0) {
            if (left >= 2) {
                const unsigned char second = byte(i + 1);
                // Not a following byte, an overlong form or a surrogate.
                if (!continues(second) ||
                    (second < 0xA0 ? lead == 0xE0 : lead == 0xED)) {
                    undecodable(bytes, i, i + 1, kContinuation);
                }
            }
            if (left < 3) undecodable(bytes, i, size, kEnd);
            if (!continues(byte(i + 2))) {
                undecodable(bytes, i, i + 2, kContinuation);
            }
            c = ((lead & 0x0Fu) << 12) | ((byte(i + 1) & 0x3Fu) << 6) |
                (byte(i + 2) & 0x3Fu);
            length = 3;
        } else if (lead < 0xF5) {
            if (left >= 2) {
                const unsigned char second = byte(i + 1);
                // Not a following byte, an overlong form or past U+10FFFF.
                if (!continues(second) ||
                    (second < 0x90 ? lead == 0xF0 : lead == 0xF4)) {
                    undecodable(bytes, i, i + 1, kContinuation);
                }
            }
            if (left >= 3 && !continues(byte(i + 2))) {
                undecodable(bytes, i, i + 2, kContinuation);
            }
            if (left < 4) undecodable(bytes, i, size, kEnd);
            if (!continues(byte(i + 3))) {
                undecodable(bytes, i, i + 3, kContinuation);
            }
            c = ((lead & 0x07u) << 18) | ((byte(i + 1) & 0x3Fu) << 12) |
                ((byte(i + 2) & 0x3Fu) << 6) | (byte(i + 3) & 0x3Fu);
            length = 4;
        } else {
            undecodable(bytes, i, i + 1, kStart);
        }
        i += length;
        if (c == U'\r') {
            if (i < size && bytes[i] == '\n') ++i;
            c = U'\n';
        }
        out += c;
    }
    return out;
}

bool digit(char32_t c) { return c >= U'0' && c <= U'9'; }

bool blank(char32_t c) {
    return c == U' ' || c == U'\t' || c == U'\n' || c == U'\r';
}

class Reader {
public:
    explicit Reader(std::u32string text) : text_(std::move(text)) {}

    Json read() {
        if (!text_.empty() && text_[0] == 0xFEFF) {
            fail("Unexpected UTF-8 BOM (decode using utf-8-sig)", 0);
        }
        size_t at = skip_blank(0);
        Json value = read_value(at);
        at = skip_blank(at);
        if (at != size()) fail("Extra data", at);
        return value;
    }

private:
    size_t size() const { return text_.size(); }

    [[noreturn]] void fail(const char* message, size_t at) const {
        size_t line = 1;
        size_t line_start = 0;
        for (size_t i = 0; i < at; ++i) {
            if (text_[i] == U'\n') {
                ++line;
                line_start = i + 1;
            }
        }
        throw PythonJsonError(std::string(message) + ": line " +
                              std::to_string(line) + " column " +
                              std::to_string(at - line_start + 1) +
                              " (char " + std::to_string(at) + ")");
    }

    size_t skip_blank(size_t at) const {
        while (at < size() && blank(text_[at])) ++at;
        return at;
    }

    bool word_at(size_t at, std::u32string_view word) const {
        return text_.compare(at, word.size(), word) == 0;
    }

    // An array or an object being filled, and for an object the name the
    // next value goes under.
    struct Open {
        Json value;
        std::string name;
    };

    // The value at ``at``, which moves past it. Arrays and objects are
    // kept on a list of their own rather than on the call stack, so a
    // deeply nested file cannot overflow it.
    Json read_value(size_t& at) {
        std::vector<Open> open;
        for (;;) {
            // A value starts here: a container opens, or a scalar is read.
            if (at < size() && (text_[at] == U'{' || text_[at] == U'[')) {
                const bool object = text_[at] == U'{';
                at = skip_blank(at + 1);
                const bool closed =
                    at < size() && text_[at] == (object ? U'}' : U']');
                if (!closed) {
                    if (open.size() >= kPythonJsonMaxDepth) {
                        throw PythonJsonError(
                            "nested more than " +
                            std::to_string(kPythonJsonMaxDepth) +
                            " deep, which is not read here");
                    }
                    open.push_back({object ? Json::object() : Json::array(),
                                    {}});
                    if (object) read_name(at, open.back().name);
                    continue;
                }
                ++at;
                Json empty = object ? Json::object() : Json::array();
                if (place(std::move(empty), at, open)) return empty;
                continue;
            }
            Json value = read_scalar(at);
            if (place(std::move(value), at, open)) return value;
        }
    }

    // Put a finished value where it belongs and read on to where the
    // next value starts. True when it was the outermost one, which is
    // then left in ``value``.
    bool place(Json&& value, size_t& at, std::vector<Open>& open) {
        for (;;) {
            if (open.empty()) return true;
            Open& top = open.back();
            const bool object = top.value.is_object();
            if (object) {
                top.value[top.name] = std::move(value);
            } else {
                top.value.push_back(std::move(value));
            }
            at = skip_blank(at);
            if (at < size() && text_[at] == (object ? U'}' : U']')) {
                ++at;
                value = std::move(top.value);
                open.pop_back();
                continue;
            }
            if (at >= size() || text_[at] != U',') {
                fail("Expecting ',' delimiter", at);
            }
            const size_t comma = at;
            at = skip_blank(at + 1);
            if (at < size() && text_[at] == (object ? U'}' : U']')) {
                fail(object ? "Illegal trailing comma before end of object"
                            : "Illegal trailing comma before end of array",
                     comma);
            }
            if (object) read_name(at, top.name);
            return false;
        }
    }

    // "name" : of an object, up to where the value starts.
    void read_name(size_t& at, std::string& name) {
        if (at >= size() || text_[at] != U'"') {
            fail("Expecting property name enclosed in double quotes", at);
        }
        ++at;
        name = read_string(at);
        at = skip_blank(at);
        if (at >= size() || text_[at] != U':') {
            fail("Expecting ':' delimiter", at);
        }
        at = skip_blank(at + 1);
    }

    Json read_scalar(size_t& at) {
        if (at >= size()) fail("Expecting value", at);
        switch (text_[at]) {
        case U'"':
            ++at;
            return read_string(at);
        case U'n':
            if (word_at(at, U"null")) {
                at += 4;
                return nullptr;
            }
            break;
        case U't':
            if (word_at(at, U"true")) {
                at += 4;
                return true;
            }
            break;
        case U'f':
            if (word_at(at, U"false")) {
                at += 5;
                return false;
            }
            break;
        case U'N':
            if (word_at(at, U"NaN")) {
                at += 3;
                return std::numeric_limits<double>::quiet_NaN();
            }
            break;
        case U'I':
            if (word_at(at, U"Infinity")) {
                at += 8;
                return std::numeric_limits<double>::infinity();
            }
            break;
        case U'-':
            if (word_at(at, U"-Infinity")) {
                at += 9;
                return -std::numeric_limits<double>::infinity();
            }
            break;
        default:
            break;
        }
        return read_number(at);
    }

    Json read_number(size_t& at) {
        const size_t start = at;
        const size_t last = size() - 1;
        size_t i = at;
        if (text_[i] == U'-') {
            ++i;
            if (i > last) fail("Expecting value", start);
        }
        if (text_[i] >= U'1' && text_[i] <= U'9') {
            ++i;
            while (i <= last && digit(text_[i])) ++i;
        } else if (text_[i] == U'0') {
            ++i;
        } else {
            fail("Expecting value", start);
        }
        bool real = false;
        if (i < last && text_[i] == U'.' && digit(text_[i + 1])) {
            real = true;
            i += 2;
            while (i <= last && digit(text_[i])) ++i;
        }
        if (i < last && (text_[i] == U'e' || text_[i] == U'E')) {
            const size_t exponent = i;
            ++i;
            if (i < last && (text_[i] == U'-' || text_[i] == U'+')) ++i;
            while (i <= last && digit(text_[i])) ++i;
            if (digit(text_[i - 1])) {
                real = true;
            } else {
                i = exponent;
            }
        }
        std::string number;
        for (size_t k = start; k < i; ++k) {
            number += static_cast<char>(text_[k]);
        }
        at = i;
        if (!real) {
            const size_t digits = number.size() - (number[0] == '-' ? 1 : 0);
            if (digits > 4300) {
                throw PythonJsonError(
                    "Exceeds the limit (4300 digits) for integer string "
                    "conversion: value has " + std::to_string(digits) +
                    " digits; use sys.set_int_max_str_digits() to increase "
                    "the limit");
            }
            const char* first = number.data();
            const char* end = first + number.size();
            std::int64_t whole = 0;
            if (std::from_chars(first, end, whole).ec == std::errc()) {
                return whole;
            }
            std::uint64_t large = 0;
            if (std::from_chars(first, end, large).ec == std::errc()) {
                return large;
            }
        }
        return python_float(number).value_or(0.0);
    }

    char32_t hexadecimal(size_t from, size_t report) const {
        char32_t value = 0;
        for (size_t i = from; i < from + 4; ++i) {
            const char32_t c = text_[i];
            char32_t digit_value = 0;
            if (digit(c)) {
                digit_value = c - U'0';
            } else if (c >= U'a' && c <= U'f') {
                digit_value = c - U'a' + 10;
            } else if (c >= U'A' && c <= U'F') {
                digit_value = c - U'A' + 10;
            } else {
                fail("Invalid \\uXXXX escape", report);
            }
            value = (value << 4) | digit_value;
        }
        return value;
    }

    // The text of a string from just inside its opening quote; ``at``
    // moves past the closing one.
    std::string read_string(size_t& at) const {
        const size_t begin = at - 1;
        std::string out;
        size_t end = at;
        for (;;) {
            size_t next = end;
            char32_t c = 0;
            for (; next < size(); ++next) {
                c = text_[next];
                if (c == U'"' || c == U'\\') break;
                if (c <= 0x1F) fail("Invalid control character at", next);
            }
            if (next == size()) fail("Unterminated string starting at", begin);
            for (size_t i = end; i < next; ++i) append_utf8(out, text_[i]);
            ++next;
            if (c == U'"') {
                end = next;
                break;
            }
            if (next == size()) fail("Unterminated string starting at", begin);
            c = text_[next];
            if (c != U'u') {
                end = next + 1;
                switch (c) {
                case U'"':
                case U'\\':
                case U'/':
                    break;
                case U'b': c = U'\b'; break;
                case U'f': c = U'\f'; break;
                case U'n': c = U'\n'; break;
                case U'r': c = U'\r'; break;
                case U't': c = U'\t'; break;
                default: fail("Invalid \\escape", end - 2);
                }
            } else {
                ++next;
                end = next + 4;
                if (end > size()) fail("Invalid \\uXXXX escape", next - 1);
                c = hexadecimal(next, end - 5);
                const bool high = c >= 0xD800 && c <= 0xDBFF;
                if (high && end + 6 < size() && text_[end] == U'\\' &&
                    text_[end + 1] == U'u') {
                    const char32_t low = hexadecimal(end + 2, end + 1);
                    if (low >= 0xDC00 && low <= 0xDFFF) {
                        c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                        end += 6;
                    }
                }
                // Half a pair alone is no character UTF-8 can carry.
                if (c >= 0xD800 && c <= 0xDFFF) c = 0xFFFD;
            }
            append_utf8(out, c);
        }
        at = end;
        return out;
    }

    std::u32string text_;
};

}  // namespace

Json python_json_load(std::string_view bytes) {
    return Reader(decoded_text(bytes)).read();
}

}  // namespace geolabeller
