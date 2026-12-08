#pragma once

// View > Hover Snippet: the snippet around a label, shown beside the
// cursor while Ctrl is held on its marker.
//
// By default it is turned the way the map shows the image - north up, in
// the map's Web Mercator - so that on a survey line flown at an angle the
// snippet does not look turned against the image under the cursor. With
// the switch off, or while Waterfall shows images as stored, it is the
// file's own framing (read_label_snippet). Nothing else - the exports, the
// editor - is turned.
//
// The reads alone are here: the window, its timer and the remembered
// settings are the application's.

#include <array>
#include <optional>
#include <string>

#include "core/display_settings.h"
#include "raster/affine.h"
#include "raster/display_read.h"
#include "raster/snippet_read.h"
#include "raster/source.h"

namespace geolabeller::raster {

// The sizes offered in the View menu - source pixels read, and pixels on
// screen - 0 being Off; the one a new user gets; how far from the cursor
// the window is put; and the names the two choices are remembered under.
inline constexpr int kHoverSizes[] = {0, 96, 128, 192, 256};
inline constexpr int kDefaultHoverPx = 128;
inline constexpr int kHoverOffsetPx = 16;
inline constexpr const char* kHoverSizeKey = "view/hover_snippet_px";
inline constexpr const char* kHoverNorthUpKey = "view/hover_snippet_north_up";

// Is the hover snippet turned north-up just now: the switch on
// (``north_up``), and the canvas showing the map rather than images as
// stored (``raw_display``: Waterfall).
inline bool hover_oriented(bool north_up, bool raw_display) {
    return north_up && !raw_display;
}

// The part of a screen a window may use.
struct ScreenArea {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
};

// Where the hover window goes - its top-left corner - for a cursor at
// (cursor_x, cursor_y) and a window of this size: kHoverOffsetPx below and
// right of the cursor, or on the other side of the cursor where that would
// leave the screen, and never left of or above the screen. ``screen`` is
// the usable area of the screen the cursor is on, when one is known.
std::array<int, 2> hover_place(int cursor_x, int cursor_y, int width,
                               int height,
                               const std::optional<ScreenArea>& screen);

// What the map-oriented read works out before it reads a pixel.
struct MapOrientedPlan {
    // No map to turn to - no coordinate system, no transform, a place the
    // map cannot show - or nothing of the image under the square: the
    // snippet is read as it lies in the file. The rest is then unset.
    bool as_it_lies = true;

    int size = 0;               // pixels a side of the picture
    // The part of the file the north-up square covers: its four corners
    // taken back through the map and the file's own transform, their
    // bounding box, two pixels more all round, kept inside the image.
    Window window;
    Affine source_transform{};  // of that part, in the file's system
    // Of the picture, in the map's: centred on the label, a pixel as long
    // as a pixel of the file is on the map there (the mean of its two
    // sides).
    Affine output_transform{};
};
MapOrientedPlan plan_map_oriented_snippet(Source& source, double pixel_x,
                                          double pixel_y, int size_px);

// The snippet around a label turned the way the map shows the image:
// ``size_px`` across, the planned part of the file read as the settings
// draw it and warped onto the map's grid - bilinear, or nearest for a
// display through the file's colour table, whose colours are classes and
// must not be blended. Black where the image does not reach. Where the
// plan says so, and where the warp fails, it is read_label_snippet's
// picture.
ReadResult read_map_oriented_snippet(Source& source, double pixel_x,
                                     double pixel_y, int size_px,
                                     const DisplaySettings& settings,
                                     RgbImage& out,
                                     std::string* error = nullptr);
ReadResult read_map_oriented_snippet(const std::string& image_path,
                                     double pixel_x, double pixel_y,
                                     int size_px,
                                     const DisplaySettings& settings,
                                     RgbImage& out,
                                     std::string* error = nullptr);

// What the hover reads with: the map-oriented snippet when ``oriented``
// (hover_oriented), else the file's framing.
ReadResult read_hover_snippet(Source& source, double pixel_x, double pixel_y,
                              int size_px, const DisplaySettings& settings,
                              bool oriented, RgbImage& out,
                              std::string* error = nullptr);
ReadResult read_hover_snippet(const std::string& image_path, double pixel_x,
                              double pixel_y, int size_px,
                              const DisplaySettings& settings, bool oriented,
                              RgbImage& out, std::string* error = nullptr);

}  // namespace geolabeller::raster
