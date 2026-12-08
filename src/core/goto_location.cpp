#include "core/goto_location.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/python_text.h"

namespace geolabeller {

namespace {

bool capital(char32_t c) { return c >= U'A' && c <= U'Z'; }

bool digit(char32_t c) { return python_decimal_digit(c) >= 0; }

// A minus that a text editor has prettified: Word, Google Docs and most
// web pages put U+2212 or a dash where a hyphen was typed. Read as a
// separator, the sign would be dropped and the place mirrored into the
// other hemisphere.
bool minus_mark(char32_t c) {
    return (c >= 0x2010 && c <= 0x2015) || c == 0x2212 || c == 0xFE58 ||
           c == 0xFE63 || c == 0xFF0D;
}

// Degree, minute and second marks, the typographic ones included: only
// separators once the numbers are found.
bool degree_mark(char32_t c) {
    return c == 0x00B0 || c == 0x00BA || c == U'\'' || c == 0x2032 ||
           c == 0x2019 || c == U'"' || c == 0x2033 || c == 0x201D;
}

// text.upper(), as far as the grammar below can tell: it looks only at
// the letters A-Z, so only the characters whose capital form holds one
// are spelled out (the dotless i, the long s, the sharp s and the
// ligatures); every other character past ASCII is left as it is.
void append_upper(std::u32string& out, char32_t c) {
    if (c >= U'a' && c <= U'z') {
        out += static_cast<char32_t>(c - U'a' + U'A');
        return;
    }
    switch (c) {
    case 0x00DF: out += U"SS"; break;
    case 0x0131: out += U'I'; break;
    case 0x0149: out += U"ʼN"; break;
    case 0x017F: out += U'S'; break;
    case 0x01F0: out += U"J̌"; break;
    case 0x1E96: out += U"H̱"; break;
    case 0x1E97: out += U"T̈"; break;
    case 0x1E98: out += U"W̊"; break;
    case 0x1E99: out += U"Y̊"; break;
    case 0x1E9A: out += U"Aʾ"; break;
    case 0xFB00: out += U"FF"; break;
    case 0xFB01: out += U"FI"; break;
    case 0xFB02: out += U"FL"; break;
    case 0xFB03: out += U"FFI"; break;
    case 0xFB04: out += U"FFL"; break;
    case 0xFB05:
    case 0xFB06: out += U"ST"; break;
    default: out += c; break;
    }
}

// The words a coordinate may carry, in the order they are tried: a longer
// word before the one it starts with. A word stands alone - matched
// inside another, the N of "Lon" made "Lat: 51.5, Lon: -0.12" a latitude
// of -0.12. Each is given with the token it becomes.
struct Word {
    std::u32string_view spelling;
    const char* token;
};
constexpr std::array<Word, 13> kWords = {{
    {U"LATITUDE", "LAT"}, {U"LAT", "LAT"},   {U"LONGITUDE", "LON"},
    {U"LONG", "LON"},     {U"LON", "LON"},   {U"NORTH", "N"},
    {U"SOUTH", "S"},      {U"EAST", "E"},    {U"WEST", "W"},
    {U"N", "N"},          {U"S", "S"},       {U"E", "E"},
    {U"W", "W"},
}};

bool is_letter(std::string_view token) {
    return token == "N" || token == "S" || token == "E" || token == "W";
}

bool is_axis(std::string_view token) {
    return token == "LAT" || token == "LON";
}

// The tokens of the cleaned text, left to right: numbers as typed, words
// as the token they stand for, and commas.
std::vector<std::string> tokens_of(const std::u32string& text) {
    std::vector<std::string> tokens;
    const size_t size = text.size();
    const auto at = [&](size_t i) { return i < size ? text[i] : U'\0'; };
    size_t i = 0;
    while (i < size) {
        // A number: an optional sign, then digits with an optional
        // fraction, or a fraction alone (".98" is not 98).
        size_t start = i;
        if (at(start) == U'-' || at(start) == U'+') ++start;
        size_t end = start;
        while (digit(at(end))) ++end;
        if (end > start) {
            if (at(end) == U'.' && digit(at(end + 1))) {
                end += 2;
                while (digit(at(end))) ++end;
            }
        } else if (at(start) == U'.' && digit(at(start + 1))) {
            end = start + 2;
            while (digit(at(end))) ++end;
        }
        if (end > start) {
            tokens.push_back(utf8(std::u32string_view(text).substr(i, end - i)));
            i = end;
            continue;
        }

        const Word* found = nullptr;
        if (i == 0 || !capital(text[i - 1])) {
            for (const Word& word : kWords) {
                const size_t length = word.spelling.size();
                if (text.compare(i, length, word.spelling) == 0 &&
                    !capital(at(i + length))) {
                    found = &word;
                    break;
                }
            }
        }
        if (found != nullptr) {
            tokens.emplace_back(found->token);
            i += found->spelling.size();
        } else {
            if (text[i] == U',') tokens.emplace_back(",");
            ++i;
        }
    }
    return tokens;
}

}  // namespace

bool is_number_token(std::string_view token) {
    return !is_letter(token) && !is_axis(token);
}

std::optional<std::vector<CoordinateGroup>> tokenise_coordinates(
    std::string_view text) {
    std::u32string cleaned;
    for (const char32_t c : code_points(text)) append_upper(cleaned, c);
    for (char32_t& c : cleaned) {
        if (minus_mark(c)) {
            c = U'-';
        } else if (degree_mark(c)) {
            c = U' ';
        }
    }

    std::vector<CoordinateGroup> groups;
    CoordinateGroup current;
    bool saw_mark = false;
    const auto has_number = [&] {
        return std::any_of(current.begin(), current.end(), is_number_token);
    };
    const auto close = [&] {
        groups.push_back(std::move(current));
        current.clear();
    };
    for (std::string& token : tokens_of(cleaned)) {
        if (token == ",") {
            if (!current.empty()) close();
        } else if (is_axis(token)) {
            // "Lat" or "Lon" opens a coordinate, as a leading letter does.
            saw_mark = true;
            if (has_number()) close();
            current.push_back(std::move(token));
        } else if (is_letter(token)) {
            saw_mark = true;
            const bool has_letter =
                std::any_of(current.begin(), current.end(), is_letter);
            if (has_letter) {
                // Already lettered, so this letter opens the next
                // coordinate: "N40 W73".
                close();
                current.push_back(std::move(token));
            } else if (has_number()) {
                // A trailing letter closes the coordinate it follows:
                // "40N 73W".
                current.push_back(std::move(token));
                close();
            } else {
                current.push_back(std::move(token));
            }
        } else {
            current.push_back(std::move(token));
        }
    }
    if (!current.empty()) close();

    if (groups.size() == 1 && !saw_mark) {
        // "40.75 -73.98" or "40 45 12 73 58 59": no separator at all, so
        // the numbers are split down the middle.
        const CoordinateGroup numbers = std::move(groups[0]);
        if (numbers.size() % 2 != 0) return std::nullopt;
        const auto middle =
            numbers.begin() + static_cast<std::ptrdiff_t>(numbers.size() / 2);
        groups = {CoordinateGroup(numbers.begin(), middle),
                  CoordinateGroup(middle, numbers.end())};
    }
    if (groups.size() != 2) return std::nullopt;
    return groups;
}

std::optional<CoordinateValue> group_to_degrees(const CoordinateGroup& group) {
    std::string hemisphere;
    std::string axis;
    std::vector<double> numbers;
    for (const std::string& token : group) {
        if (is_letter(token)) {
            hemisphere = token;
        } else if (is_axis(token)) {
            axis = token;
        } else {
            const auto number = python_float(token);
            if (!number) return std::nullopt;
            numbers.push_back(*number);
        }
    }
    if (numbers.empty() || numbers.size() > 3) return std::nullopt;
    // Only the degrees carry the sign.
    for (size_t i = 1; i < numbers.size(); ++i) {
        if (numbers[i] < 0.0) return std::nullopt;
    }
    // By the sign, not by "< 0": -0 degrees is negative too, and
    // "-0 7 39" must not come back as +0.1275.
    const bool negative = std::signbit(numbers[0]);
    double value = std::abs(numbers[0]);
    if (numbers.size() > 1) value += numbers[1] / 60.0;
    if (numbers.size() > 2) value += numbers[2] / 3600.0;
    if (negative || hemisphere == "S" || hemisphere == "W") value = -value;
    return CoordinateValue{value, hemisphere.empty() ? axis : hemisphere};
}

std::optional<LatLon> parse_lat_lon(std::string_view text) {
    const auto groups = tokenise_coordinates(text);
    if (!groups) return std::nullopt;
    const auto first = group_to_degrees((*groups)[0]);
    const auto second = group_to_degrees((*groups)[1]);
    if (!first || !second) return std::nullopt;

    // A mark names its axis, so "W73.98, N40.75" and "Lon 10, Lat 45"
    // work too.
    enum class Axis { none, lat, lon };
    const auto axis_of = [](const std::string& mark) {
        if (mark == "N" || mark == "S" || mark == "LAT") return Axis::lat;
        if (mark == "E" || mark == "W" || mark == "LON") return Axis::lon;
        return Axis::none;
    };
    const Axis first_axis = axis_of(first->mark);
    const Axis second_axis = axis_of(second->mark);
    // Two latitudes or two longitudes name no place, and a guess used to
    // hand back a confident wrong one ("40N 75N" as 75N 40E).
    if (first_axis != Axis::none && first_axis == second_axis) {
        return std::nullopt;
    }
    LatLon place{first->degrees, second->degrees};
    if (first_axis == Axis::lon || second_axis == Axis::lat) {
        place = LatLon{second->degrees, first->degrees};
    }
    if (!(-90.0 <= place.lat && place.lat <= 90.0) ||
        !(-180.0 <= place.lon && place.lon <= 180.0)) {
        return std::nullopt;
    }
    return place;
}

std::string format_lat_lon(LatLon place) {
    return python_fixed(std::abs(place.lat), 6) + "\xC2\xB0 " +
           (place.lat < 0.0 ? "S" : "N") + ", " +
           python_fixed(std::abs(place.lon), 6) + "\xC2\xB0 " +
           (place.lon < 0.0 ? "W" : "E");
}

}  // namespace geolabeller
