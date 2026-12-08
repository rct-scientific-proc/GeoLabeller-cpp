#pragma once

// The description a review file gives a chip, shown beside the cursor: the
// Python app's DescriptionPopup (app/model_review/description_popup.py)
// and the window's _on_description_rest, without the widget. When the
// mouse rests on a chip kDescriptionRestMs and the chip has a description,
// a frameless dark window beside the cursor shows the chip's hover text as
// a grey heading and the description under it, as plain text (what looks
// like HTML reads as written), wrapped at kDescriptionWrapPx and cut with
// an ellipsis to kDescriptionScreenShare of the screen's height. A chip
// without a description keeps its plain tooltip (ReviewCell::tooltip).
//
// The window takes it down when the mouse leaves the chip, on any click,
// wheel or key, when the grid is rebuilt, and when it loses activation.

#include <array>
#include <functional>
#include <optional>
#include <string>

#include "view/review_grid.h"

namespace geolabeller::view {

inline constexpr int kDescriptionRestMs = 400;      // after the hover rest
inline constexpr int kDescriptionWrapPx = 360;
inline constexpr int kDescriptionOffsetPx = 16;     // from the cursor
inline constexpr double kDescriptionScreenShare = 0.6;
inline constexpr std::array<int, 4> kDescriptionMargins{8, 6, 8, 6};   // l, t, r, b
inline constexpr int kDescriptionSpacing = 4;       // heading to text
inline constexpr Colour kDescriptionBackground{0x1e, 0x1e, 0x1e};
inline constexpr Colour kDescriptionTextColour{255, 255, 255};
inline constexpr Colour kDescriptionHeadingColour{0xb0, 0xb0, 0xb0};

// What the popup shows for a chip of the page.
struct DescriptionPopupText {
    ChipKey key = 0;
    std::string heading;        // the cell's hover text; not shown when ""
    std::string text;           // the description, cut to fit
};

// _on_description_rest: the popup for the chip the mouse rests on, or
// nullopt (no such chip on the page, or no description). The text is cut
// to fit a screen ``screen_h`` high, measured by ``height_of`` (the
// height of a text wrapped at kDescriptionWrapPx), the heading
// ``heading_h`` high.
std::optional<DescriptionPopupText> review_description_popup(
    const ReviewGrid& grid, ChipKey key, int screen_h, int heading_h,
    const std::function<int(const std::string&)>& height_of);

// _fitted: ``text`` cut, an ellipsis after it, to the longest beginning
// that fits under the heading in kDescriptionScreenShare of a screen
// ``screen_h`` high; whole when it fits. ``heading_h`` is the heading's
// height, or nullopt when there is no heading.
std::string review_description_fit(const std::string& text, int screen_h,
                                   std::optional<int> heading_h,
                                   const std::function<int(const std::string&)>& height_of);

// _place: the popup's top-left for a popup ``size`` (w, h) at the cursor
// ``where`` (x, y): below and right of it, or on the other side where that
// would leave the screen's available area (x, y, w, h), and never past its
// top or left.
std::array<int, 2> review_description_place(std::array<int, 2> where, std::array<int, 2> size,
                                            std::array<int, 4> area);

}  // namespace geolabeller::view
