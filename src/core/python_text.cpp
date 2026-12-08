#include "core/python_text.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <limits>

#include "core/python_text_tables.h"

namespace geolabeller {

namespace {

struct Decoded {
    char32_t character;
    size_t length;
};

bool continues(unsigned char byte) { return (byte & 0xC0) == 0x80; }

// The character starting at text[at]: well-formed UTF-8 only (no overlong
// spelling, no surrogate, nothing past U+10FFFF), else U+FFFD for the one
// byte.
Decoded decode(std::string_view text, size_t at) {
    const auto byte = [&](size_t i) {
        return static_cast<unsigned char>(text[i]);
    };
    const unsigned char lead = byte(at);
    const size_t left = text.size() - at;
    if (lead < 0x80) return {lead, 1};
    if (lead >= 0xC2 && lead <= 0xDF && left >= 2 && continues(byte(at + 1))) {
        return {static_cast<char32_t>(((lead & 0x1F) << 6) |
                                      (byte(at + 1) & 0x3F)),
                2};
    }
    if (lead >= 0xE0 && lead <= 0xEF && left >= 3 &&
        continues(byte(at + 1)) && continues(byte(at + 2))) {
        const unsigned char second = byte(at + 1);
        const bool overlong = lead == 0xE0 && second < 0xA0;
        const bool surrogate = lead == 0xED && second >= 0xA0;
        if (!overlong && !surrogate) {
            return {static_cast<char32_t>(((lead & 0x0F) << 12) |
                                          ((second & 0x3F) << 6) |
                                          (byte(at + 2) & 0x3F)),
                    3};
        }
    }
    if (lead >= 0xF0 && lead <= 0xF4 && left >= 4 &&
        continues(byte(at + 1)) && continues(byte(at + 2)) &&
        continues(byte(at + 3))) {
        const unsigned char second = byte(at + 1);
        const bool overlong = lead == 0xF0 && second < 0x90;
        const bool too_high = lead == 0xF4 && second >= 0x90;
        if (!overlong && !too_high) {
            return {static_cast<char32_t>(((lead & 0x07) << 18) |
                                          ((second & 0x3F) << 12) |
                                          ((byte(at + 2) & 0x3F) << 6) |
                                          (byte(at + 3) & 0x3F)),
                    4};
        }
    }
    return {0xFFFD, 1};
}

bool ascii_digit(char c) { return c >= '0' && c <= '9'; }

// What C's isspace takes in the "C" locale: Python strips these, and no
// others, from the ASCII text of a number.
bool ascii_space(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

char ascii_lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool matches_word(std::string_view text, std::string_view word) {
    return text.size() == word.size() &&
           std::equal(text.begin(), text.end(), word.begin(),
                      [](char a, char b) { return ascii_lower(a) == b; });
}

// str.isprintable() of one character: what repr() writes as it is.
bool printable(char32_t c) {
    if (c < 0x80) return c >= 0x20 && c != 0x7F;
    using python_tables::kUnprintable;
    const auto* after = std::upper_bound(
        std::begin(kUnprintable), std::end(kUnprintable), c,
        [](char32_t point, const python_tables::Run& run) {
            return point < run.first;
        });
    return after == std::begin(kUnprintable) || c > (after - 1)->last;
}

// repr() of a text inside a list or an object.
std::string quoted(const std::string& text) {
    const bool single = text.find('\'') != std::string::npos;
    const bool twice = text.find('"') != std::string::npos;
    const char32_t quote = single && !twice ? U'"' : U'\'';
    static const char* hex = "0123456789abcdef";
    std::string out;
    append_utf8(out, quote);
    for (size_t i = 0; i < text.size();) {
        const Decoded one = decode(text, i);
        const char32_t c = one.character;
        i += one.length;
        if (c == quote || c == U'\\') {
            out += '\\';
            append_utf8(out, c);
        } else if (c == U'\t') {
            out += "\\t";
        } else if (c == U'\n') {
            out += "\\n";
        } else if (c == U'\r') {
            out += "\\r";
        } else if (printable(c)) {
            append_utf8(out, c);
        } else {
            // \xNN, \uNNNN or \UNNNNNNNN, by the size of the character.
            const int digits = c < 0x100 ? 2 : c < 0x10000 ? 4 : 8;
            out += '\\';
            out += digits == 2 ? 'x' : digits == 4 ? 'u' : 'U';
            for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) {
                out += hex[(c >> shift) & 0x0F];
            }
        }
    }
    append_utf8(out, quote);
    return out;
}

std::string repr(const Json& value) {
    return value.is_string() ? quoted(value.get_ref<const std::string&>())
                             : python_str(value);
}

}  // namespace

std::u32string code_points(std::string_view text) {
    std::u32string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const Decoded one = decode(text, i);
        out += one.character;
        i += one.length;
    }
    return out;
}

void append_utf8(std::string& out, char32_t character) {
    const auto c = static_cast<std::uint32_t>(character);
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

std::string utf8(std::u32string_view characters) {
    std::string out;
    out.reserve(characters.size());
    for (const char32_t c : characters) append_utf8(out, c);
    return out;
}

bool python_is_space(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x20) ||
           c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 ||
           c == 0x202F || c == 0x205F || c == 0x3000;
}

int python_decimal_digit(char32_t c) {
    using python_tables::kDecimalZeros;
    const auto* after =
        std::upper_bound(std::begin(kDecimalZeros), std::end(kDecimalZeros), c);
    if (after == std::begin(kDecimalZeros)) return -1;
    const char32_t zero = *(after - 1);
    return c - zero < 10 ? static_cast<int>(c - zero) : -1;
}

std::string python_strip(std::string_view text) {
    size_t first = text.size();     // where the first kept character starts
    size_t last = 0;                // where the last kept character ends
    for (size_t i = 0; i < text.size();) {
        const Decoded one = decode(text, i);
        if (!python_is_space(one.character)) {
            first = std::min(first, i);
            last = i + one.length;
        }
        i += one.length;
    }
    if (first >= last) return {};
    return std::string(text.substr(first, last - first));
}

std::string python_casefold(std::string_view text) {
    using python_tables::CaseFold;
    using python_tables::kCaseFolds;
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const Decoded one = decode(text, i);
        const auto* found = std::lower_bound(
            std::begin(kCaseFolds), std::end(kCaseFolds), one.character,
            [](const CaseFold& fold, char32_t c) { return fold.from < c; });
        if (found != std::end(kCaseFolds) && found->from == one.character) {
            for (const char32_t to : found->to) {
                if (to != 0) append_utf8(out, to);
            }
        } else {
            out.append(text.substr(i, one.length));
        }
        i += one.length;
    }
    return out;
}

std::string python_number_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const Decoded one = decode(text, i);
        const bool malformed = one.character == 0xFFFD && one.length == 1;
        if (one.character < 127) {
            out += static_cast<char>(one.character);
        } else if (!malformed && python_is_space(one.character)) {
            out += ' ';
        } else if (const int digit = python_decimal_digit(one.character);
                   !malformed && digit >= 0) {
            out += static_cast<char>('0' + digit);
        } else {
            out += '?';
        }
        i += one.length;
    }
    return out;
}

std::optional<double> python_float(std::string_view text) {
    std::string s = python_number_text(text);

    // An underscore may stand between two digits, nowhere else.
    if (s.find('_') != std::string::npos) {
        std::string without;
        char previous = '\0';
        for (const char c : s) {
            if (c == '_') {
                if (!ascii_digit(previous)) return std::nullopt;
            } else {
                if (previous == '_' && !ascii_digit(c)) return std::nullopt;
                without += c;
            }
            previous = c;
        }
        if (previous == '_') return std::nullopt;
        s = std::move(without);
    }

    size_t at = 0;
    size_t end = s.size();
    while (at < end && ascii_space(s[at])) ++at;
    while (end > at && ascii_space(s[end - 1])) --end;

    bool negative = false;
    if (at < end && (s[at] == '+' || s[at] == '-')) {
        negative = s[at] == '-';
        ++at;
    }
    const std::string_view body(s.data() + at, end - at);
    if (matches_word(body, "inf") || matches_word(body, "infinity")) {
        const double infinity = std::numeric_limits<double>::infinity();
        return negative ? -infinity : infinity;
    }
    if (matches_word(body, "nan")) {
        return std::numeric_limits<double>::quiet_NaN();
    }

    // digits [. digits] [e [sign] digits], with a digit before or after
    // the point.
    size_t i = 0;
    const auto digits = [&] {
        const size_t from = i;
        while (i < body.size() && ascii_digit(body[i])) ++i;
        return i - from;
    };
    size_t mantissa = digits();
    if (i < body.size() && body[i] == '.') {
        ++i;
        mantissa += digits();
    }
    if (mantissa == 0) return std::nullopt;
    const size_t mantissa_end = i;
    long long exponent = 0;
    if (i < body.size() && (body[i] == 'e' || body[i] == 'E')) {
        ++i;
        bool down = false;
        if (i < body.size() && (body[i] == '+' || body[i] == '-')) {
            down = body[i] == '-';
            ++i;
        }
        const size_t from = i;
        if (digits() == 0) return std::nullopt;
        for (size_t k = from; k < i; ++k) {
            exponent = std::min(exponent * 10 + (body[k] - '0'), 1000000LL);
        }
        if (down) exponent = -exponent;
    }
    if (i != body.size()) return std::nullopt;

    double value = std::numeric_limits<double>::quiet_NaN();
    const auto read = std::from_chars(body.data(), body.data() + body.size(),
                                      value);
    if (read.ec == std::errc::result_out_of_range && std::isnan(value)) {
        // Too large is infinity and too small is zero, as float() has
        // them. Which of the two is told by the power of ten of the first
        // digit that is not zero: 3 in "1234.5", -3 in "0.0012".
        long long whole_digits = 0;
        long long digits_seen = 0;
        long long first_set = -1;
        bool past_point = false;
        for (size_t k = 0; k < mantissa_end; ++k) {
            if (body[k] == '.') {
                past_point = true;
                continue;
            }
            if (first_set < 0 && body[k] != '0') first_set = digits_seen;
            ++digits_seen;
            if (!past_point) ++whole_digits;
        }
        const bool large =
            first_set >= 0 && whole_digits - 1 - first_set + exponent > 0;
        value = large ? std::numeric_limits<double>::infinity() : 0.0;
    }
    return negative ? -value : value;
}

std::string python_fixed(double value, int digits) {
    if (std::isnan(value)) return "nan";
    // The exact value, rounded half to even where it is a tie: to_chars
    // does that itself, whatever the C runtime under the program.
    std::string text(400 + static_cast<size_t>(std::max(digits, 0)), '\0');
    const auto written =
        std::to_chars(text.data(), text.data() + text.size(), value,
                      std::chars_format::fixed, digits);
    text.resize(static_cast<size_t>(written.ptr - text.data()));
    return text;
}

std::string python_grouped(std::int64_t value) {
    const std::string digits = std::to_string(value);
    const size_t start = digits.front() == '-' ? 1 : 0;
    std::string out = digits.substr(0, start);
    const size_t count = digits.size() - start;
    for (size_t i = 0; i < count; ++i) {
        if (i != 0 && (count - i) % 3 == 0) out += ',';
        out += digits[start + i];
    }
    return out;
}

std::string python_percent(double value, int digits) {
    // Python multiplies by 100 in floating point, then formats as "f".
    return python_fixed(value * 100.0, digits) + "%";
}

std::string python_float_repr(double value) {
    if (std::isnan(value)) return "nan";
    if (std::isinf(value)) return value < 0 ? "-inf" : "inf";

    char text[40];
    const auto written = std::to_chars(text, text + sizeof text,
                                       std::abs(value),
                                       std::chars_format::scientific);
    const std::string_view shortest(text,
                                    static_cast<size_t>(written.ptr - text));
    const size_t e = shortest.find('e');
    std::string digits;
    for (const char c : shortest.substr(0, e)) {
        if (c != '.') digits += c;
    }
    int exponent = 0;
    const std::string_view power = shortest.substr(e + 1);
    const size_t skip = power.front() == '+' ? 1 : 0;
    std::from_chars(power.data() + skip, power.data() + power.size(),
                    exponent);

    // Where the decimal point stands, counted in digits from the left of
    // the first one.
    const int point = exponent + 1;
    const int count = static_cast<int>(digits.size());
    std::string out = std::signbit(value) ? "-" : "";
    if (point <= -4 || point > 16) {
        out += digits[0];
        if (count > 1) out += "." + digits.substr(1);
        const int shown = std::abs(point - 1);
        out += point - 1 < 0 ? "e-" : "e+";
        if (shown < 10) out += '0';
        out += std::to_string(shown);
    } else if (point <= 0) {
        out += "0." + std::string(static_cast<size_t>(-point), '0') + digits;
    } else if (point >= count) {
        out += digits + std::string(static_cast<size_t>(point - count), '0') +
               ".0";
    } else {
        out += digits.substr(0, static_cast<size_t>(point)) + "." +
               digits.substr(static_cast<size_t>(point));
    }
    return out;
}

bool python_truthy(const Json& value) {
    if (value.is_null() || value.is_discarded()) return false;
    if (value.is_boolean()) return value.get<bool>();
    if (value.is_number_float()) return value.get<double>() != 0.0;
    if (value.is_number()) return value != 0;
    if (value.is_string()) {
        return !value.get_ref<const std::string&>().empty();
    }
    return !value.empty();
}

std::string python_str(const Json& value) {
    if (value.is_string()) return value.get<std::string>();
    if (value.is_null()) return "None";
    if (value.is_boolean()) return value.get<bool>() ? "True" : "False";
    if (value.is_number_float()) return python_float_repr(value.get<double>());
    if (value.is_number()) return value.dump();
    if (value.is_array()) {
        std::string out = "[";
        for (const Json& item : value) {
            if (out.size() > 1) out += ", ";
            out += repr(item);
        }
        return out + "]";
    }
    if (value.is_object()) {
        std::string out = "{";
        for (const auto& [key, item] : value.items()) {
            if (out.size() > 1) out += ", ";
            out += quoted(key) + ": " + repr(item);
        }
        return out + "}";
    }
    return {};
}

std::string python_repr(std::string_view text) {
    return quoted(std::string(text));
}

std::optional<double> python_float_of(const Json& value) {
    if (value.is_boolean()) return value.get<bool>() ? 1.0 : 0.0;
    if (value.is_number_float()) return value.get<double>();
    if (value.is_number_unsigned()) {
        return static_cast<double>(value.get<std::uint64_t>());
    }
    if (value.is_number_integer()) {
        return static_cast<double>(value.get<std::int64_t>());
    }
    if (value.is_string()) {
        return python_float(value.get_ref<const std::string&>());
    }
    return std::nullopt;
}

namespace {

// int(text) in base 10, as Python reads it; nullopt for no whole number
// and for one beyond 64 bits.
std::optional<std::int64_t> python_int_text(std::string_view text) {
    const std::string s = python_number_text(text);
    size_t at = 0;
    size_t end = s.size();
    while (at < end && ascii_space(s[at])) ++at;
    while (end > at && ascii_space(s[end - 1])) --end;
    bool negative = false;
    if (at < end && (s[at] == '+' || s[at] == '-')) {
        negative = s[at] == '-';
        ++at;
    }
    if (at == end) return std::nullopt;
    // Digits, a single underscore allowed between two of them.
    unsigned long long magnitude = 0;
    bool overflow = false;
    char previous = '\0';
    for (size_t i = at; i < end; ++i) {
        const char c = s[i];
        if (c == '_') {
            if (!ascii_digit(previous)) return std::nullopt;
        } else if (ascii_digit(c)) {
            const unsigned long long digit = static_cast<unsigned long long>(c - '0');
            if (magnitude > (~0ull - digit) / 10) {
                overflow = true;
            } else {
                magnitude = magnitude * 10 + digit;
            }
        } else {
            return std::nullopt;
        }
        previous = c;
    }
    if (previous == '_' || overflow) return std::nullopt;
    constexpr unsigned long long kMaxPositive = 9223372036854775807ull;
    if (negative) {
        if (magnitude > kMaxPositive + 1) return std::nullopt;
        if (magnitude == kMaxPositive + 1) {
            return std::numeric_limits<std::int64_t>::min();
        }
        return -static_cast<std::int64_t>(magnitude);
    }
    if (magnitude > kMaxPositive) return std::nullopt;
    return static_cast<std::int64_t>(magnitude);
}

}  // namespace

std::optional<std::int64_t> python_int_of(const Json& value) {
    if (value.is_boolean()) return value.get<bool>() ? 1 : 0;
    if (value.is_number_integer() && !value.is_number_unsigned()) {
        return value.get<std::int64_t>();
    }
    if (value.is_number_unsigned()) {
        const std::uint64_t n = value.get<std::uint64_t>();
        if (n > static_cast<std::uint64_t>(
                    std::numeric_limits<std::int64_t>::max())) {
            return std::nullopt;
        }
        return static_cast<std::int64_t>(n);
    }
    if (value.is_number_float()) {
        const double n = value.get<double>();
        if (std::isnan(n)) return std::nullopt;
        if (std::isinf(n)) {
            throw PythonOverflowError("cannot convert float infinity to integer");
        }
        const double whole = std::trunc(n);
        // Within 64 bits: below 2^63, and at least -2^63.
        if (whole >= 9223372036854775808.0 || whole < -9223372036854775808.0) {
            return std::nullopt;
        }
        return static_cast<std::int64_t>(whole);
    }
    if (value.is_string()) {
        return python_int_text(value.get_ref<const std::string&>());
    }
    return std::nullopt;
}

}  // namespace geolabeller
