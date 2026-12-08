#include "core/python_lower.h"

#include <algorithm>
#include <iterator>
#include <vector>

#include "core/python_lower_tables.h"

namespace geolabeller {

namespace {

using lower_tables::LowerRun;
using lower_tables::Range;

// A byte that is not part of any UTF-8 sequence, carried through the
// lower-casing above the last code point so it is written back unchanged.
constexpr char32_t kRawByte = 0x110000;

constexpr char32_t kCapitalSigma = 0x3A3;
constexpr char32_t kSmallSigma = 0x3C3;
constexpr char32_t kFinalSigma = 0x3C2;
constexpr char32_t kCapitalDottedI = 0x130;

std::vector<char32_t> decoded(std::string_view text) {
    std::vector<char32_t> out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        size_t length = 1;
        char32_t code = lead;
        char32_t smallest = 0;
        if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            code = lead & 0x1F;
            smallest = 0x80;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            code = lead & 0x0F;
            smallest = 0x800;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            code = lead & 0x07;
            smallest = 0x10000;
        }
        bool whole = length == 1 ? lead < 0x80 : i + length <= text.size();
        for (size_t k = 1; whole && k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            whole = (next & 0xC0) == 0x80;
            code = (code << 6) | (next & 0x3F);
        }
        if (whole && length > 1) {
            whole = code >= smallest && code <= 0x10FFFF &&
                    !(code >= 0xD800 && code <= 0xDFFF);
        }
        if (whole) {
            out.push_back(code);
            i += length;
        } else {
            out.push_back(kRawByte + lead);
            ++i;
        }
    }
    return out;
}

void encode(char32_t code, std::string& out) {
    if (code >= kRawByte) {
        out += static_cast<char>(code - kRawByte);
    } else if (code < 0x80) {
        out += static_cast<char>(code);
    } else if (code < 0x800) {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

// The entry of a sorted table that ``code`` falls in, or null.
template <typename Entry, size_t Count>
const Entry* containing(const Entry (&table)[Count], char32_t code) {
    const Entry* after = std::upper_bound(
        std::begin(table), std::end(table), code,
        [](char32_t value, const Entry& entry) { return value < entry.first; });
    if (after == std::begin(table)) return nullptr;
    const Entry* entry = after - 1;
    return code <= entry->last ? entry : nullptr;
}

char32_t lower_of(char32_t code) {
    if (code < 0x80) {
        return code >= 'A' && code <= 'Z' ? code + 32 : code;
    }
    const LowerRun* run = containing(lower_tables::kLower, code);
    if (run == nullptr || (code - run->first) % run->step != 0) return code;
    return static_cast<char32_t>(static_cast<std::int32_t>(code) + run->delta);
}

bool cased(char32_t code) {
    return containing(lower_tables::kCased, code) != nullptr;
}

bool ignorable(char32_t code) {
    return containing(lower_tables::kIgnorable, code) != nullptr;
}

// Is the capital sigma at ``at`` the last letter of its word: a cased
// letter before it and none after, case-ignorable characters (an
// apostrophe, a combining accent) looked through on both sides?
bool ends_a_word(const std::vector<char32_t>& text, size_t at) {
    size_t before = at;
    while (before > 0 && ignorable(text[before - 1])) --before;
    if (before == 0 || !cased(text[before - 1])) return false;
    size_t after = at + 1;
    while (after < text.size() && ignorable(text[after])) ++after;
    return after == text.size() || !cased(text[after]);
}

}  // namespace

std::string python_lower(std::string_view text) {
    const bool ascii = std::all_of(text.begin(), text.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x80;
    });
    std::string out;
    out.reserve(text.size());
    if (ascii) {
        for (const char c : text) {
            out += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        }
        return out;
    }
    const std::vector<char32_t> codes = decoded(text);
    for (size_t i = 0; i < codes.size(); ++i) {
        const char32_t code = codes[i];
        if (code == kCapitalSigma) {
            encode(ends_a_word(codes, i) ? kFinalSigma : kSmallSigma, out);
        } else if (code == kCapitalDottedI) {
            encode('i', out);
            encode(0x307, out);
        } else {
            encode(lower_of(code), out);
        }
    }
    return out;
}

}  // namespace geolabeller
