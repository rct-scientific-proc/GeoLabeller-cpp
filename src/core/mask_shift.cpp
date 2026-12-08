#include "core/mask_shift.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>

namespace geolabeller {

namespace {

constexpr std::int64_t kIntMax = std::numeric_limits<std::int64_t>::max();

// Python's int() of text: white space round it, a sign, digits, single
// underscores between digits. nullopt for anything else, and for a number
// too large to hold.
std::optional<std::int64_t> whole_from_text(std::string_view text) {
    const auto is_space = [](char c) {
        return c == ' ' || (c >= '\t' && c <= '\r') ||
               (c >= '\x1c' && c <= '\x1f');
    };
    while (!text.empty() && is_space(text.front())) text.remove_prefix(1);
    while (!text.empty() && is_space(text.back())) text.remove_suffix(1);
    bool negative = false;
    if (!text.empty() && (text.front() == '+' || text.front() == '-')) {
        negative = text.front() == '-';
        text.remove_prefix(1);
    }
    if (text.empty()) return std::nullopt;
    std::int64_t value = 0;
    bool after_digit = false;
    for (const char c : text) {
        if (c == '_') {
            if (!after_digit) return std::nullopt;
            after_digit = false;
            continue;
        }
        if (c < '0' || c > '9') return std::nullopt;
        const int digit = c - '0';
        if (value > (kIntMax - digit) / 10) return std::nullopt;
        value = value * 10 + digit;
        after_digit = true;
    }
    if (!after_digit) return std::nullopt;      // ended on an underscore
    return negative ? -value : value;
}

// Python's int() of a value read from JSON: a number cut towards zero, a
// bool as 0 or 1, text read as a whole number.
std::optional<std::int64_t> whole(const Json& value) {
    if (value.is_boolean()) return value.get<bool>() ? 1 : 0;
    if (value.is_number_unsigned()) {
        const auto n = value.get<std::uint64_t>();
        if (n > static_cast<std::uint64_t>(kIntMax)) return std::nullopt;
        return static_cast<std::int64_t>(n);
    }
    if (value.is_number_integer()) return value.get<std::int64_t>();
    if (value.is_number_float()) {
        const double n = std::trunc(value.get<double>());
        if (!std::isfinite(n) || std::abs(n) >= 9.2e18) return std::nullopt;
        return static_cast<std::int64_t>(n);
    }
    if (value.is_string()) {
        return whole_from_text(value.get_ref<const std::string&>());
    }
    return std::nullopt;
}

// One of the four numbers of an entry's window. An image is never wider
// or taller than an int holds, so neither is a window worth reading.
std::optional<std::int64_t> window_number(const Json& entry, const char* key) {
    const auto found = entry.find(key);
    if (found == entry.end()) return std::nullopt;
    const auto value = whole(*found);
    if (!value || *value < std::numeric_limits<int>::min() ||
        *value > std::numeric_limits<int>::max()) {
        return std::nullopt;
    }
    return value;
}

// Python's a // b: towards minus infinity.
std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    const std::int64_t quotient = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? quotient - 1 : quotient;
}

// Whole-image runs built from spans of 1s that arrive in reading order:
// (row, first column, one past the last column), in image coordinates.
// Parts outside the image are clipped, and spans that touch become one
// run.
class FullImageRuns {
public:
    FullImageRuns(std::int64_t width, std::int64_t height)
        : width_(width), height_(height) {}

    // False when a span starts before the end of the one before it.
    bool add(std::int64_t row, std::int64_t c0, std::int64_t c1) {
        if (row < 0 || row >= height_) return true;
        c0 = std::max<std::int64_t>(0, c0);
        c1 = std::min(width_, c1);
        if (c1 <= c0) return true;
        const std::int64_t start = row * width_ + c0;
        const std::int64_t length = c1 - c0;
        const std::int64_t gap = start - position_;
        if (gap < 0) return false;
        if (gap == 0 && !runs_.empty()) {
            runs_.back() += length;
        } else {
            runs_.push_back(gap);
            runs_.push_back(length);
        }
        position_ = start + length;
        return true;
    }

    Json entry(const Json& name) {
        const std::int64_t tail = width_ * height_ - position_;
        if (tail != 0) runs_.push_back(tail);
        if (runs_.empty()) runs_.push_back(width_ * height_);
        std::string text;
        for (const std::int64_t run : runs_) {
            if (!text.empty()) text += ',';
            text += std::to_string(run);
        }
        Json out = Json::object();
        out["name"] = name;
        out["x0"] = 0;
        out["y0"] = 0;
        out["width"] = width_;
        out["height"] = height_;
        out["rle"] = std::move(text);
        return out;
    }

private:
    std::int64_t width_;
    std::int64_t height_;
    std::int64_t position_ = 0;
    std::vector<std::int64_t> runs_;
};

// The entry's 1s as spans in image coordinates, moved by (-dx, -dy) and
// handed to ``runs`` in reading order. False when the entry cannot be
// read, or lies about its window; nothing has been handed over then.
bool move_spans(const Json& entry, std::int64_t dx, std::int64_t dy,
                FullImageRuns& runs) {
    const auto width = window_number(entry, "width");
    const auto height = window_number(entry, "height");
    const auto x0 = window_number(entry, "x0");
    const auto y0 = window_number(entry, "y0");
    const auto stored = entry_runs(entry);
    if (!width || !height || !x0 || !y0 || !stored) return false;

    const std::int64_t total = *width * *height;
    std::int64_t covered = 0;
    for (const std::int64_t run : *stored) {
        if (run < 0 || total < 0 || run > total - covered) return false;
        covered += run;
    }
    if (covered != total) return false;

    std::int64_t position = 0;
    bool ones = false;
    for (const std::int64_t run : *stored) {
        if (ones && run != 0) {
            const std::int64_t start = position;
            const std::int64_t end = position + run;
            const std::int64_t first_row = floor_div(start, *width);
            const std::int64_t last_row = floor_div(end - 1, *width);
            for (std::int64_t row = first_row; row <= last_row; ++row) {
                const std::int64_t c0 =
                    row == first_row ? start - row * *width : 0;
                const std::int64_t c1 =
                    row == last_row ? end - row * *width : *width;
                if (!runs.add(*y0 + row - dy, *x0 + c0 - dx, *x0 + c1 - dx)) {
                    return false;
                }
            }
        }
        position += run;
        ones = !ones;
    }
    return true;
}

}  // namespace

std::optional<std::vector<std::int64_t>> entry_runs(const Json& entry) {
    if (!entry.is_object()) return std::nullopt;
    const auto found = entry.find("rle");
    if (found == entry.end()) return std::nullopt;
    std::vector<std::int64_t> runs;
    if (found->is_string()) {
        const std::string& text = found->get_ref<const std::string&>();
        size_t begin = 0;
        for (;;) {
            const size_t comma = text.find(',', begin);
            const std::string_view token =
                std::string_view(text).substr(
                    begin, comma == std::string::npos ? std::string::npos
                                                      : comma - begin);
            if (!token.empty()) {
                const auto run = whole_from_text(token);
                if (!run) return std::nullopt;
                runs.push_back(*run);
            }
            if (comma == std::string::npos) break;
            begin = comma + 1;
        }
        return runs;
    }
    if (found->is_array()) {
        for (const Json& item : *found) {
            const auto run = whole(item);
            if (!run) return std::nullopt;
            runs.push_back(*run);
        }
        return runs;
    }
    return std::nullopt;
}

std::optional<Json> entry_to_full_image(const Json& entry, int image_width,
                                        int image_height) {
    if (!entry.is_object()) return std::nullopt;
    const auto x0 = window_number(entry, "x0");
    const auto y0 = window_number(entry, "y0");
    const auto width = window_number(entry, "width");
    const auto height = window_number(entry, "height");
    if (!x0 || !y0 || !width || !height) return std::nullopt;
    if (*x0 == 0 && *y0 == 0 && *width == image_width &&
        *height == image_height) {
        return std::optional<Json>(std::in_place, entry);
    }
    return shift_entry(entry, 0, 0, image_width, image_height);
}

std::optional<Json> shift_entry(const Json& entry, std::int64_t dx,
                                std::int64_t dy, int new_width,
                                int new_height) {
    if (!entry.is_object()) return std::nullopt;
    const auto name = entry.find("name");
    if (name == entry.end()) return std::nullopt;
    // Further than this and nothing of any image is left, whatever the
    // number: kept small enough that the arithmetic below cannot overflow.
    constexpr std::int64_t far = std::int64_t{1} << 40;
    dx = std::clamp(dx, -far, far);
    dy = std::clamp(dy, -far, far);
    FullImageRuns runs(new_width, new_height);
    if (!move_spans(entry, dx, dy, runs)) return std::nullopt;
    return runs.entry(*name);
}

}  // namespace geolabeller
