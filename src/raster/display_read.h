#pragma once

// Pixels as they are drawn: a window of a file read through a group's
// Display Settings - the bands chosen, the file's stretch, its own colour
// table - into red, green, blue and alpha bytes.
//
// The brightness / contrast / gamma tables are NOT applied here: the map
// applies them as it draws (a shader), so moving a slider redraws without
// reading anything again. apply_lut is for the readers that want finished
// pixels (a hover snippet, an exported chip).

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/display_settings.h"
#include "raster/source.h"
#include "raster/stretch.h"

namespace geolabeller::raster {

// Rows top to bottom, four bytes a pixel: red, green, blue, alpha. A
// pixel that holds no data is (0, 0, 0, 0).
struct Pixels {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
    bool all_data = true;       // no pixel is transparent

    std::uint8_t* at(int x, int y) {
        return rgba.data() + (static_cast<size_t>(y) * width + x) * 4;
    }
    const std::uint8_t* at(int x, int y) const {
        return rgba.data() + (static_cast<size_t>(y) * width + x) * 4;
    }
};

// A colour for each pixel value, as a classified raster or an
// indexed-colour image carries.
using ColourTable = std::vector<std::array<std::uint8_t, 3>>;

// The band's embedded colour table, or nullptr when it has none. Read once
// per file and band.
std::shared_ptr<const ColourTable> colour_table(Source& source, int band = 1);

// The band drawn through the file's own colour table, or nullopt: in
// single-band mode the band chosen, by default a one-band file's only
// band, when it carries a table and the settings do not say no.
std::optional<int> paletted_band(const DisplaySettings& settings,
                                 Source& source);

enum class ReadResult {
    Drawn,          // ``out`` holds the picture
    Empty,          // every pixel of the window is no data
    Failed,         // the file could not be read; see ``error``
};

// ``window`` of the file, shrunk or stretched to out_width x out_height
// (nearest stored pixel; from an overview where one fits), drawn through
// ``settings``.
ReadResult read_display(Source& source, const Window& window, int out_width,
                        int out_height, const DisplaySettings& settings,
                        Pixels& out, std::string* error = nullptr);

// ``pixels`` through the three lookup tables; alpha as it is.
void apply_lut(
    Pixels& pixels,
    const std::optional<std::array<std::array<std::uint8_t, 256>, 3>>& lut);

// 256 counts of ``band``'s display values, from a decimated read with no
// data left out: what Display Settings draws behind each channel, and
// what Auto works from.
std::array<double, 256> band_histogram(Source& source, int band,
                                       const Scaling* scaling,
                                       int max_side = 512);

// The values of ``band`` present in a decimated read, each with its colour
// from the band's colour table and its share of the pixels, most common
// first, at most ``limit``. Empty when the band carries no table.
struct LegendEntry {
    int value = 0;
    std::array<std::uint8_t, 3> colour{};
    double share = 0.0;
};
std::vector<LegendEntry> colour_table_legend(Source& source, int band = 1,
                                             int max_side = 512,
                                             int limit = 24);

// Where a picture's data is, for framing it: (left, top, right, bottom) of
// its opaque pixels as fractions of its width and height, one pixel wider
// all round. nullopt when the whole picture is data, or none of it is.
struct DataFraction {
    double left = 0.0, top = 0.0, right = 1.0, bottom = 1.0;
    bool operator==(const DataFraction&) const = default;
};
std::optional<DataFraction> data_fraction(const Pixels& pixels);

// The top-left of the width x height window centred on a label's pixel:
// the label pixel rounded to a whole pixel, the window placed evenly
// around it, then shifted (never cropped) to stay inside the image. The
// one definition of "centred on a label" for every snippet and export.
std::array<int, 2> centered_window(double pixel_x, double pixel_y, int width,
                                   int height, int image_width,
                                   int image_height);

// The exact crop a snippet uses: a square of ``size`` pixels a side,
// smaller where the image is.
Window snippet_frame(double pixel_x, double pixel_y, int size,
                     int image_width, int image_height);

}  // namespace geolabeller::raster
