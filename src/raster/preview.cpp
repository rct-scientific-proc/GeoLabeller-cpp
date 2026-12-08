#include "raster/preview.h"

#include <algorithm>
#include <cmath>

#include <cpl_error.h>
#include <gdal_priv.h>

#include "raster/open_dataset.h"

namespace geolabeller::raster {

namespace {

// The value ``fraction`` of the way up the sorted values (0..1).
float percentile(std::vector<float>& values, double fraction) {
    const size_t index = static_cast<size_t>(
        std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), values.begin() + index, values.end());
    return values[index];
}

}  // namespace

std::optional<Preview> read_preview(const std::string& path, int max_side,
                                    std::string* error) {
    GDALDatasetUniquePtr dataset = open_raster(path, error);
    if (!dataset) return std::nullopt;
    const int full_w = dataset->GetRasterXSize();
    const int full_h = dataset->GetRasterYSize();
    const double scale = std::min(
        1.0, static_cast<double>(std::max(1, max_side)) /
                 static_cast<double>(std::max(full_w, full_h)));
    const int w = std::max(1, static_cast<int>(std::lround(full_w * scale)));
    const int h = std::max(1, static_cast<int>(std::lround(full_h * scale)));
    const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
    const int shown = dataset->GetRasterCount() >= 3 ? 3 : 1;

    Preview out;
    out.width = w;
    out.height = h;
    out.rgba.assign(pixels * 4, 0);
    std::vector<float> plane(pixels);
    std::vector<float> valid;
    std::vector<std::uint8_t> has_data(pixels, 0);

    for (int channel = 0; channel < shown; ++channel) {
        GDALRasterBand* band = dataset->GetRasterBand(channel + 1);
        // A shrunk read: GDAL takes it from the nearest overview.
        if (band->RasterIO(GF_Read, 0, 0, full_w, full_h, plane.data(), w, h,
                           GDT_Float32, 0, 0, nullptr) != CE_None) {
            if (error != nullptr) {
                *error = last_error("The image's pixels could not be read");
            }
            return std::nullopt;
        }
        int has_nodata = 0;
        const float nodata =
            static_cast<float>(band->GetNoDataValue(&has_nodata));
        const auto is_data = [&](float value) {
            return std::isfinite(value) && !(has_nodata && value == nodata);
        };

        float low = 0.0f;
        float high = 255.0f;
        if (band->GetRasterDataType() != GDT_Byte) {
            valid.clear();
            for (const float value : plane) {
                if (is_data(value)) valid.push_back(value);
            }
            if (!valid.empty()) {
                low = percentile(valid, 0.02);
                high = percentile(valid, 0.98);
            }
        }
        const float span = high > low ? high - low : 1.0f;

        for (size_t i = 0; i < pixels; ++i) {
            const float value = plane[i];
            if (!is_data(value)) continue;
            has_data[i] = 1;
            const auto level = static_cast<std::uint8_t>(std::clamp(
                (value - low) / span * 255.0f, 0.0f, 255.0f));
            if (shown == 1) {
                out.rgba[i * 4 + 0] = level;
                out.rgba[i * 4 + 1] = level;
                out.rgba[i * 4 + 2] = level;
            } else {
                out.rgba[i * 4 + channel] = level;
            }
        }
    }
    for (size_t i = 0; i < pixels; ++i) {
        out.rgba[i * 4 + 3] = has_data[i] ? 255 : 0;
    }
    return out;
}

}  // namespace geolabeller::raster
