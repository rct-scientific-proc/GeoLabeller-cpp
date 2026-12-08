#include "core/json.h"

#include <cmath>
#include <cstdint>
#include <stdexcept>

#include "core/python_text.h"

namespace geolabeller {

std::string dump_as_python(const Json& value) {
    return value.dump(2, ' ', true);
}

std::string dump_canonical(const Json& value) {
    // nlohmann::json keeps its keys sorted; the conversion sorts every
    // object, at every depth.
    const nlohmann::json sorted = value;
    return sorted.dump(-1, ' ', true);
}

namespace {

constexpr const char* kHex = "0123456789abcdef";

void escape_hex4(std::string& out, unsigned int unit) {
    out += "\\u";
    for (int shift = 12; shift >= 0; shift -= 4) out += kHex[(unit >> shift) & 0xF];
}

// json's encode_basestring (ensure_ascii off) and encode_basestring_ascii
// (on), quotes included.
void write_text(std::string& out, const std::string& text, bool ensure_ascii) {
    out += '"';
    if (!ensure_ascii) {
        // Bytes as they are, but for the characters JSON must escape: every
        // byte of a multi-byte character is 0x80 or above, so none of them
        // is mistaken for one of these.
        for (const char c : text) {
            const auto byte = static_cast<unsigned char>(c);
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                default:
                    if (byte < 0x20) {
                        escape_hex4(out, byte);
                    } else {
                        out += c;
                    }
            }
        }
        out += '"';
        return;
    }
    for (const char32_t c : code_points(text)) {
        switch (c) {
            case U'"': out += "\\\""; break;
            case U'\\': out += "\\\\"; break;
            case U'\n': out += "\\n"; break;
            case U'\r': out += "\\r"; break;
            case U'\t': out += "\\t"; break;
            case U'\b': out += "\\b"; break;
            case U'\f': out += "\\f"; break;
            default:
                if (c >= 0x20 && c < 0x7F) {
                    out += static_cast<char>(c);
                } else if (c < 0x10000) {
                    escape_hex4(out, static_cast<unsigned int>(c));
                } else {
                    // A surrogate pair, as Python's encoder writes one.
                    const unsigned int v = static_cast<unsigned int>(c) - 0x10000;
                    escape_hex4(out, 0xD800 | ((v >> 10) & 0x3FF));
                    escape_hex4(out, 0xDC00 | (v & 0x3FF));
                }
        }
    }
    out += '"';
}

// float.__repr__, and the three words json writes for what is no number.
std::string float_text(double value) {
    if (std::isnan(value)) return "NaN";
    if (std::isinf(value)) return value < 0 ? "-Infinity" : "Infinity";
    return python_float_repr(value);
}

// json.encoder's _make_iterencode, one value at nesting ``level``.
void write_value(std::string& out, const Json& value,
                 const std::optional<int>& indent, bool ensure_ascii,
                 int level) {
    const auto new_line = [&](int at) {
        out += '\n';
        out.append(static_cast<size_t>(*indent) * static_cast<size_t>(at), ' ');
    };
    switch (value.type()) {
        case Json::value_t::null:
            out += "null";
            return;
        case Json::value_t::boolean:
            out += value.get<bool>() ? "true" : "false";
            return;
        case Json::value_t::number_integer:
            out += std::to_string(value.get<std::int64_t>());
            return;
        case Json::value_t::number_unsigned:
            out += std::to_string(value.get<std::uint64_t>());
            return;
        case Json::value_t::number_float:
            out += float_text(value.get<double>());
            return;
        case Json::value_t::string:
            write_text(out, value.get_ref<const std::string&>(), ensure_ascii);
            return;
        case Json::value_t::array: {
            if (value.empty()) {
                out += "[]";
                return;
            }
            out += '[';
            bool first = true;
            for (const Json& item : value) {
                if (!first) out += indent ? "," : ", ";
                first = false;
                if (indent) new_line(level + 1);
                write_value(out, item, indent, ensure_ascii, level + 1);
            }
            if (indent) new_line(level);
            out += ']';
            return;
        }
        case Json::value_t::object: {
            if (value.empty()) {
                out += "{}";
                return;
            }
            out += '{';
            bool first = true;
            for (const auto& item : value.items()) {
                if (!first) out += indent ? "," : ", ";
                first = false;
                if (indent) new_line(level + 1);
                write_text(out, item.key(), ensure_ascii);
                out += ": ";
                write_value(out, item.value(), indent, ensure_ascii, level + 1);
            }
            if (indent) new_line(level);
            out += '}';
            return;
        }
        default:
            throw std::invalid_argument(
                "dump_python: a value JSON has no spelling for");
    }
}

}  // namespace

std::string dump_python(const Json& value, std::optional<int> indent,
                        bool ensure_ascii) {
    if (indent && *indent < 0) indent = 0;     // ' ' * -1 is '' in Python
    std::string out;
    write_value(out, value, indent, ensure_ascii, 0);
    return out;
}

}  // namespace geolabeller
