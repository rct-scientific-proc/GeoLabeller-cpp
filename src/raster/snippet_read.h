#pragma once

// Label snippets: the pixels of a file around a label as they lie in the
// file - not warped onto the map - read as the group's Display Settings
// draw them. The framing is the exports' (centered_window, snippet_frame
// in display_read.h), so a snippet shows the ground an exported chip of
// the same label holds.
//
// These are the reads alone: no cache and no thread. A caller that reads
// off the UI thread calls them on its worker; the functions that take a
// path use that thread's own handle on the file (thread_source).

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/display_settings.h"
#include "raster/display_read.h"
#include "raster/source.h"

namespace geolabeller::raster {

// A picture: rows top to bottom, three bytes a pixel - red, green, blue.
// Every pixel is drawn: one that holds no data shows its values as the
// settings draw them (not-a-number black), as the Python app's snippets
// do.
struct RgbImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb;

    const std::uint8_t* at(int x, int y) const {
        return rgb.data() + (static_cast<size_t>(y) * width + x) * 3;
    }
    bool operator==(const RgbImage&) const = default;
};

// ``window`` of the file at its own size, drawn through ``settings``: the
// bands chosen, the file's stretch, its own colour table, then brightness,
// contrast and gamma. A window that leaves the image is cut to the part
// inside it. Empty when every pixel of the window is no data, and when
// none of it is inside the image; Failed (and why in ``error``) when the
// file cannot be read.
ReadResult read_display_window(Source& source, const Window& window,
                               const DisplaySettings& settings, RgbImage& out,
                               std::string* error = nullptr);
ReadResult read_display_window(const std::string& image_path,
                               const Window& window,
                               const DisplaySettings& settings, RgbImage& out,
                               std::string* error = nullptr);

// The snippet around a label: snippet_frame's square of ``size_px`` pixels
// a side - smaller where the image is - read as read_display_window reads
// it.
ReadResult read_label_snippet(Source& source, double pixel_x, double pixel_y,
                              int size_px, const DisplaySettings& settings,
                              RgbImage& out, std::string* error = nullptr);
ReadResult read_label_snippet(const std::string& image_path, double pixel_x,
                              double pixel_y, int size_px,
                              const DisplaySettings& settings, RgbImage& out,
                              std::string* error = nullptr);

// The values of a label's snippet as the file stores them - no stretch, no
// colours - for statistics that must describe the data and not how it is
// drawn.
struct RawWindow {
    Window frame;                   // snippet_frame's
    int bands = 0;
    std::string dtype;              // GDAL's name: Byte, UInt16, Float32...
    // Band after band, each row by row: bands * height * width values.
    std::vector<double> values;
    // Band 1's declared no-data value: raw values alone cannot say which
    // of them mean "nothing here".
    std::optional<double> nodata;

    // The first value of ``band`` (1-based).
    const double* band(int index) const {
        return values.data() +
               static_cast<size_t>(index - 1) * frame.width * frame.height;
    }
};
std::optional<RawWindow> read_label_window_raw(Source& source, double pixel_x,
                                               double pixel_y, int size_px,
                                               std::string* error = nullptr);
std::optional<RawWindow> read_label_window_raw(const std::string& image_path,
                                               double pixel_x, double pixel_y,
                                               int size_px,
                                               std::string* error = nullptr);

// The whole image, shrunk to at most ``max_side`` pixels on its longer
// side (never enlarged; from an overview where the file has one), drawn
// through ``settings`` - for a window that shows where a chip sits on its
// image. ``factor`` is how many of the image's pixels one of the picture's
// stands for. Unlike a snippet it is drawn whatever it holds: a picture of
// nothing but no data is still a picture.
inline constexpr int kOverviewSide = 1600;
struct ImageOverview {
    RgbImage picture;
    double factor = 1.0;
};
std::optional<ImageOverview> read_image_overview(
    Source& source, const DisplaySettings& settings,
    int max_side = kOverviewSide, std::string* error = nullptr);
std::optional<ImageOverview> read_image_overview(
    const std::string& image_path, const DisplaySettings& settings,
    int max_side = kOverviewSide, std::string* error = nullptr);

}  // namespace geolabeller::raster
