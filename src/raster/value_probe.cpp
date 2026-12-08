#include "raster/value_probe.h"

#include <cmath>
#include <cstdio>

#include "raster/display_read.h"
#include "raster/nodata.h"
#include "raster/stretch.h"

namespace geolabeller::raster {

bool Probe::any_data() const {
    for (const auto& value : values) {
        if (value) return true;
    }
    return false;
}

std::string Probe::text() const {
    std::string joined;
    for (size_t i = 0; i < values.size() && i < kProbeMaxBands; ++i) {
        if (i != 0) joined += ", ";
        const auto& value = values[i];
        if (!value) {
            joined += "nodata";
        } else if (std::floor(*value) != *value) {
            joined += readable_value(*value);
        } else {
            char whole[32];
            std::snprintf(whole, sizeof whole, "%.0f", *value);
            joined += whole;
        }
    }
    if (values.size() > kProbeMaxBands) joined += ", ...";
    return (values.size() == 1 ? "Value: " : "Values: ") + joined;
}

std::optional<Probe> read_values(Source& source, double px, double py,
                                 const DisplaySettings& settings) {
    if (!std::isfinite(px) || !std::isfinite(py)) return std::nullopt;
    const double column = std::floor(px);
    const double row = std::floor(py);
    if (column < 0 || row < 0 || column >= source.width() ||
        row >= source.height()) {
        return std::nullopt;
    }
    const Window window{static_cast<int>(column), static_cast<int>(row), 1, 1};
    Probe probe;
    probe.dtype = source.dtype();
    // The pixel is no data where the file says so, by the one definition -
    // as the map draws it: a band at its no-data value in a pixel that
    // holds data reads as its value.
    NoDataByBand told(source, window, 1, 1);
    std::vector<double> plane;
    std::vector<double> read;
    for (int band = 1; band <= source.bands(); ++band) {
        if (!source.read(band, window, 1, 1, plane) || plane.empty()) {
            return std::nullopt;
        }
        told.add(band, plane, false);
        read.push_back(plane[0]);
    }
    const bool hollow = !told.result().empty();
    for (const double value : read) {
        if (hollow || std::isnan(value)) {
            probe.values.emplace_back();
        } else {
            probe.values.emplace_back(value);
        }
    }
    if (const auto band = paletted_band(settings, source)) {
        const size_t index = static_cast<size_t>(*band - 1);
        if (index < probe.values.size() && probe.values[index]) {
            const auto table = colour_table(source, *band);
            const double value = std::nearbyint(*probe.values[index]);
            probe.band = *band;
            if (table && value >= 0 &&
                value < static_cast<double>(table->size())) {
                probe.colour = (*table)[static_cast<size_t>(value)];
            } else {
                probe.colour = {0, 0, 0};       // beyond the table: black
            }
        }
    }
    return probe;
}

std::optional<Probe> read_values(const std::string& path, double px,
                                 double py, const DisplaySettings& settings) {
    Source* source = thread_source(path);
    if (source == nullptr) return std::nullopt;
    return read_values(*source, px, py, settings);
}

}  // namespace geolabeller::raster
