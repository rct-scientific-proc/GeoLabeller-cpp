#include "view/review_description.h"

#include <algorithm>

#include "core/python_text.h"

namespace geolabeller::view {

namespace {

constexpr char32_t kEllipsis = U'…';

// text[:n].rstrip() + "...", Python's way: n characters, then the white
// space of every script off the end.
std::string cut(const std::u32string& characters, size_t n) {
    std::u32string head = characters.substr(0, n);
    while (!head.empty() && python_is_space(head.back())) head.pop_back();
    head.push_back(kEllipsis);
    return utf8(head);
}

}  // namespace

std::string review_description_fit(const std::string& text, int screen_h,
                                   std::optional<int> heading_h,
                                   const std::function<int(const std::string&)>& height_of) {
    int taken = kDescriptionMargins[1] + kDescriptionMargins[3] + kDescriptionSpacing;
    if (heading_h) taken += *heading_h;
    const int budget = static_cast<int>(screen_h * kDescriptionScreenShare) - taken;
    if (height_of(text) <= budget) return text;
    const std::u32string characters = code_points(text);
    size_t low = 0;
    size_t high = characters.size();       // the longest beginning that fits
    while (low < high) {
        const size_t middle = (low + high + 1) / 2;
        if (height_of(cut(characters, middle)) <= budget) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    return cut(characters, low);
}

std::array<int, 2> review_description_place(std::array<int, 2> where, std::array<int, 2> size,
                                            std::array<int, 4> area) {
    int x = where[0] + kDescriptionOffsetPx;
    int y = where[1] + kDescriptionOffsetPx;
    // QRect's right and bottom are its last pixel's.
    const int right = area[0] + area[2] - 1;
    const int bottom = area[1] + area[3] - 1;
    if (x + size[0] > right) x = where[0] - kDescriptionOffsetPx - size[0];
    if (y + size[1] > bottom) y = where[1] - kDescriptionOffsetPx - size[1];
    return {std::max(area[0], x), std::max(area[1], y)};
}

std::optional<DescriptionPopupText> review_description_popup(
    const ReviewGrid& grid, ChipKey key, int screen_h, int heading_h,
    const std::function<int(const std::string&)>& height_of) {
    const Chip* chip = grid.chip(key);
    const ReviewCell* cell = grid.cell(key);
    if (chip == nullptr || cell == nullptr || chip->description.empty()) return std::nullopt;
    DescriptionPopupText out;
    out.key = key;
    out.heading = cell->hover_text;
    out.text = review_description_fit(
        chip->description, screen_h,
        out.heading.empty() ? std::nullopt : std::optional<int>(heading_h), height_of);
    return out;
}

}  // namespace geolabeller::view
