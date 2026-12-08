#pragma once

// The display stretch of 16-bit and floating-point imagery.
//
// A plain cast of such values to bytes wraps them into noise. Instead each
// file is sampled once (a decimated read, from overviews where it has
// them, no-data left out) and, per band, its value at every tenth of a
// percentile is kept. Any percentile window Display Settings asks for is
// then a lookup in that table, and every tile and snippet of the image
// goes through one linear mapping. 8-bit imagery is drawn as stored and
// never sampled.

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/display_settings.h"
#include "raster/source.h"

namespace geolabeller::raster {

constexpr int kQuantiles = 1001;        // 0.0, 0.1, ... 100.0 percent

// Per band: its value at each tenth of a percentile. All NaN for a band
// with nothing to sample.
using QuantileTable = std::vector<std::array<float, kQuantiles>>;

// The low and high value of each band that map to display 0 and 255.
struct Scaling {
    std::vector<float> lows;
    std::vector<float> highs;
    bool operator==(const Scaling&) const = default;
};

// The table from a fresh sample of the file; nullptr for 8-bit imagery.
std::shared_ptr<const QuantileTable> band_quantiles(Source& source);

// The same, sampled once per file however many threads ask at once.
std::shared_ptr<const QuantileTable> cached_band_quantiles(Source& source);

// What a stretch means for one file: per-band lows and highs from its
// table - or nullptr when there is nothing to stretch (no table, and the
// stretch is by percentiles). A fixed range of values is one window for
// every band and needs no table. ``count``: the file's bands.
std::shared_ptr<const Scaling> scaling_for(const QuantileTable* table,
                                           const Stretch& stretch, int count);

// The file's display stretch as ``stretch`` means it; nullptr for 8-bit
// imagery. One cache for every surface that draws the file, so it shows
// the same contrast everywhere.
std::shared_ptr<const Scaling> cached_band_scaling(Source& source,
                                                   const Stretch& stretch);

// One value through the stretch: 0..255 for values inside the window,
// beyond for those outside (the caller clips). ``band_index`` is 0-based.
// A band without a recorded stretch passes through.
inline float stretched(double value, const Scaling* scaling, int band_index) {
    const float as_float = static_cast<float>(value);
    if (scaling == nullptr ||
        band_index >= static_cast<int>(scaling->lows.size())) {
        return as_float;
    }
    const float low = scaling->lows[band_index];
    const float high = scaling->highs[band_index];
    const double span = static_cast<double>(high) - static_cast<double>(low);
    const float scale =
        static_cast<float>(255.0 / (span > 1e-6 ? span : 1e-6));
    return (as_float - low) * scale;
}

// A stretched value as the display byte: not-a-number draws black, the
// rest is clipped to 0..255 and cut to a whole number.
inline std::uint8_t display_byte(float value) {
    if (!(value > 0.0f)) return 0;          // also NaN and -inf
    if (value >= 255.0f) return 255;
    return static_cast<std::uint8_t>(value);
}

// A sampled value as a person reads it: 0.000 rather than 6.6e-07, 5590
// rather than 5589.9995, 0.3529 rather than 0.35294118.
std::string readable_value(double value);

// What a file's values look like, for the Display Settings window to say
// and to suggest a fixed range from.
struct SampledValues {
    std::string name;           // the file's name
    std::string dtype;          // numpy's name: uint16, float32...
    bool is_bytes = false;
    std::optional<double> low;  // lowest and highest sampled value, when
    std::optional<double> high; // anything was sampled

    // Values that already lie within 0 to 1.
    bool unit_range() const;
    // The fixed range to offer: 0 to 1 for unit-range data, else the
    // sampled range, else the byte range.
    std::pair<double, double> suggested_range() const;
    std::string describe() const;
};
SampledValues sampled_values(Source& source);

}  // namespace geolabeller::raster
