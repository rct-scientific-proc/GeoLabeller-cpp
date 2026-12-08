#pragma once

// The values of one stored pixel: what the status bar shows under the
// cursor, and how a cycle asks whether an object's place is on an image's
// data when no picture of it is in memory.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/display_settings.h"
#include "raster/source.h"

namespace geolabeller::raster {

inline constexpr size_t kProbeMaxBands = 8;     // values shown before "..."

struct Probe {
    // One per band; unset where the pixel holds no data (or the band a
    // value that is not a number).
    std::vector<std::optional<double>> values;
    std::string dtype;
    // When one band is drawn through the file's colour table: which, and
    // the colour its value takes.
    std::optional<int> band;
    std::optional<std::array<std::uint8_t, 3>> colour;

    bool any_data() const;
    // "Value: 3" or "Values: 120, 88, 64" (the colour is the caller's to
    // draw beside it).
    std::string text() const;
};

// The values at stored pixel (px, py) - fractions are cut to the pixel
// they fall in - or nullopt off the image, or when the file cannot be
// read.
std::optional<Probe> read_values(Source& source, double px, double py,
                                 const DisplaySettings& settings);

// The same from a path, on this thread's own handle.
std::optional<Probe> read_values(const std::string& path, double px,
                                 double py, const DisplaySettings& settings);

}  // namespace geolabeller::raster
