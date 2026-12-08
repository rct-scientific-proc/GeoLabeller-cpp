#pragma once

// No data: the one definition, as the Python app has it (app/snippets.py,
// bug hunt 2026-11-16). A pixel holds no data when
//
//   - the file says so, as GDAL reads it: by its alpha band or its mask
//     band where it has one, otherwise where EVERY band holds its declared
//     no-data value (dark water whose red alone is 0 is water, not a
//     hole); or
//   - its value in a band the reader goes on to use is not finite.
//
// Nothing else in the application decides this.

#include <cstdint>
#include <vector>

#include "raster/source.h"

namespace geolabeller::raster {

enum class ValidityKind {
    None,       // every pixel is data
    Mask,       // a mask GDAL keeps for the whole dataset; read band's mask
    Alpha,      // an alpha band a declared no-data value hides from GDAL
    NoData,     // a no-data value on every band
};

struct FileValidity {
    ValidityKind kind = ValidityKind::None;
    int band = 0;                   // Mask, Alpha: which band
    std::vector<double> values;     // NoData: per band
};

// How the file itself tells data from no data.
const FileValidity& file_validity(Source& source);

// Does no_data go by the values of the bands a reader uses - a no-data
// value to find in every one of them, or floats that may not be finite?
bool told_from_bands(Source& source);

// no_data told band by band, as a reader reads them: add() each band as it
// is read, result() answers for all of them. The planes are all of one
// read: the same window at the same size.
class NoDataByBand {
public:
    NoDataByBand(Source& source, const Window& window, int out_width,
                 int out_height);

    // ``used``: the reader goes on to use this band's values, so a value
    // that is not finite makes the pixel no data.
    void add(int band, const std::vector<double>& plane, bool used = true);
    void add(int band, const std::vector<std::uint8_t>& plane);

    // One byte a pixel, 1 = no data; empty when every pixel holds data, so
    // the caller can skip the work.
    std::vector<std::uint8_t> result();

private:
    template <typename T>
    void compare(int band, const std::vector<T>& plane);

    Source& source_;
    Window window_;
    int width_;
    int height_;
    const FileValidity& validity_;
    std::vector<bool> seen_;            // by band, [0] unused
    std::vector<std::uint8_t> every_;   // every band so far at its value
    bool have_every_ = false;
    bool settled_ = false;              // ...and no pixel is
    std::vector<std::uint8_t> alpha_;   // the alpha band's zeros
    std::vector<std::uint8_t> bad_;     // not finite in a band used
};

}  // namespace geolabeller::raster
