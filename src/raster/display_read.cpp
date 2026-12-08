#include "raster/display_read.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <utility>

#include "raster/nodata.h"
#include "raster/source_impl.h"

namespace geolabeller::raster {

namespace {

std::mutex g_tables_lock;
std::map<std::pair<std::string, int>, std::shared_ptr<const ColourTable>>
    g_tables;

// The colour of one value: black for a value the table does not reach and
// for not-a-number.
std::array<std::uint8_t, 3> palette_colour(double value,
                                           const ColourTable& table) {
    if (std::isnan(value)) return {0, 0, 0};
    const double index = std::nearbyint(value);
    if (index < 0.0 || index >= static_cast<double>(table.size())) {
        return {0, 0, 0};
    }
    return table[static_cast<size_t>(index)];
}

// The size of a decimated read of the whole image, at most ``max_side``.
std::pair<int, int> decimated_size(const Source& source, int max_side) {
    const double scale = std::max(
        static_cast<double>(std::max(source.width(), source.height())) /
            max_side,
        1.0);
    return {std::max(1, static_cast<int>(source.width() / scale)),
            std::max(1, static_cast<int>(source.height() / scale))};
}

}  // namespace

std::shared_ptr<const ColourTable> colour_table(Source& source, int band) {
    const auto key = std::make_pair(source.path(), band);
    {
        std::lock_guard lock(g_tables_lock);
        const auto found = g_tables.find(key);
        if (found != g_tables.end()) return found->second;
    }
    std::shared_ptr<ColourTable> table;
    if (band >= 1 && band <= source.bands()) {
        if (const GDALColorTable* colours =
                source.impl().band(band)->GetColorTable()) {
            const int count = colours->GetColorEntryCount();
            if (count > 0) {
                table = std::make_shared<ColourTable>(count);
                for (int i = 0; i < count; ++i) {
                    GDALColorEntry entry{};
                    colours->GetColorEntryAsRGB(i, &entry);
                    (*table)[i] = {static_cast<std::uint8_t>(entry.c1),
                                   static_cast<std::uint8_t>(entry.c2),
                                   static_cast<std::uint8_t>(entry.c3)};
                }
            }
        }
    }
    std::lock_guard lock(g_tables_lock);
    return g_tables.emplace(key, table).first->second;
}

std::optional<int> paletted_band(const DisplaySettings& settings,
                                 Source& source) {
    if (settings.palette && !*settings.palette) return std::nullopt;
    const int count = std::max(1, source.bands());
    int band = 1;
    if (settings.mode == DisplaySettings::Mode::Single) {
        band = std::clamp(settings.band, 1, count);
    } else if (settings.bands || count != 1) {
        return std::nullopt;
    }
    if (!colour_table(source, band)) return std::nullopt;
    return band;
}

ReadResult read_display(Source& source, const Window& window, int out_width,
                        int out_height, const DisplaySettings& settings,
                        Pixels& out, std::string* error) {
    const auto failed = [&](const char* what) {
        if (error != nullptr) *error = what;
        return ReadResult::Failed;
    };
    const size_t count = static_cast<size_t>(out_width) * out_height;
    out.width = out_width;
    out.height = out_height;
    out.all_data = true;
    NoDataByBand told(source, window, out_width, out_height);

    if (const auto band = paletted_band(settings, source)) {
        // The file's own colour table: each value's colour. An index is a
        // category, not a quantity, so nothing is stretched.
        std::vector<double> values;
        if (!source.read(*band, window, out_width, out_height, values)) {
            return failed("The image's pixels could not be read");
        }
        told.add(*band, values);
        const std::vector<std::uint8_t> empty = told.result();
        const auto table = colour_table(source, *band);
        out.rgba.assign(count * 4, 0);
        size_t drawn = 0;
        for (size_t i = 0; i < count; ++i) {
            if (!empty.empty() && empty[i]) continue;
            const auto colour = palette_colour(values[i], *table);
            std::uint8_t* pixel = out.rgba.data() + i * 4;
            pixel[0] = colour[0];
            pixel[1] = colour[1];
            pixel[2] = colour[2];
            pixel[3] = 255;
            ++drawn;
        }
        out.all_data = drawn == count;
        return drawn ? ReadResult::Drawn : ReadResult::Empty;
    }

    const std::array<int, 3> chosen = settings.source_bands(source.bands());
    const auto scaling = cached_band_scaling(source, settings.stretch);
    out.rgba.assign(count * 4, 0);

    // Each band once, however many channels draw it.
    std::array<int, 3> from{0, 1, 2};   // channel -> the channel holding it
    for (int channel = 1; channel < 3; ++channel) {
        for (int earlier = 0; earlier < channel; ++earlier) {
            if (chosen[earlier] == chosen[channel]) {
                from[channel] = earlier;
                break;
            }
        }
    }
    if (source.is_bytes() && !scaling) {
        std::vector<std::uint8_t> plane;
        for (int channel = 0; channel < 3; ++channel) {
            if (from[channel] != channel) continue;
            if (!source.read(chosen[channel], window, out_width, out_height,
                             plane)) {
                return failed("The image's pixels could not be read");
            }
            told.add(chosen[channel], plane);
            for (size_t i = 0; i < count; ++i) {
                out.rgba[i * 4 + channel] = plane[i];
            }
        }
    } else {
        std::vector<double> plane;
        for (int channel = 0; channel < 3; ++channel) {
            if (from[channel] != channel) continue;
            if (!source.read(chosen[channel], window, out_width, out_height,
                             plane)) {
                return failed("The image's pixels could not be read");
            }
            told.add(chosen[channel], plane);
            const int band_index = chosen[channel] - 1;
            for (size_t i = 0; i < count; ++i) {
                out.rgba[i * 4 + channel] = display_byte(
                    stretched(plane[i], scaling.get(), band_index));
            }
        }
    }
    for (int channel = 1; channel < 3; ++channel) {
        if (from[channel] == channel) continue;
        for (size_t i = 0; i < count; ++i) {
            out.rgba[i * 4 + channel] = out.rgba[i * 4 + from[channel]];
        }
    }

    const std::vector<std::uint8_t> empty = told.result();
    size_t drawn = count;
    if (empty.empty()) {
        for (size_t i = 0; i < count; ++i) out.rgba[i * 4 + 3] = 255;
    } else {
        for (size_t i = 0; i < count; ++i) {
            std::uint8_t* pixel = out.rgba.data() + i * 4;
            if (empty[i]) {
                pixel[0] = pixel[1] = pixel[2] = pixel[3] = 0;
                --drawn;
            } else {
                pixel[3] = 255;
            }
        }
    }
    out.all_data = drawn == count;
    return drawn ? ReadResult::Drawn : ReadResult::Empty;
}

void apply_lut(
    Pixels& pixels,
    const std::optional<std::array<std::array<std::uint8_t, 256>, 3>>& lut) {
    if (!lut) return;
    const size_t count = static_cast<size_t>(pixels.width) * pixels.height;
    for (size_t i = 0; i < count; ++i) {
        std::uint8_t* pixel = pixels.rgba.data() + i * 4;
        if (pixel[3] == 0) continue;
        pixel[0] = (*lut)[0][pixel[0]];
        pixel[1] = (*lut)[1][pixel[1]];
        pixel[2] = (*lut)[2][pixel[2]];
    }
}

std::array<double, 256> band_histogram(Source& source, int band,
                                       const Scaling* scaling, int max_side) {
    std::array<double, 256> counts{};
    band = std::clamp(band, 1, std::max(1, source.bands()));
    const auto [out_w, out_h] = decimated_size(source, max_side);
    std::vector<double> plane;
    if (!source.read(band, source.whole(), out_w, out_h, plane)) return counts;
    NoDataByBand told(source, source.whole(), out_w, out_h);
    told.add(band, plane);
    const std::vector<std::uint8_t> empty = told.result();
    const bool as_stored = source.is_bytes() && scaling == nullptr;
    for (size_t i = 0; i < plane.size(); ++i) {
        if (!empty.empty() && empty[i]) continue;
        const std::uint8_t byte =
            as_stored ? static_cast<std::uint8_t>(plane[i])
                      : display_byte(stretched(plane[i], scaling, band - 1));
        counts[byte] += 1.0;
    }
    return counts;
}

std::vector<LegendEntry> colour_table_legend(Source& source, int band,
                                             int max_side, int limit) {
    std::vector<LegendEntry> legend;
    const auto table = colour_table(source, band);
    if (!table) return legend;
    band = std::clamp(band, 1, std::max(1, source.bands()));
    const auto [out_w, out_h] = decimated_size(source, max_side);
    std::vector<double> plane;
    if (!source.read(band, source.whole(), out_w, out_h, plane)) return legend;
    NoDataByBand told(source, source.whole(), out_w, out_h);
    told.add(band, plane);
    const std::vector<std::uint8_t> empty = told.result();
    std::map<int, double> counts;
    double total = 0.0;
    for (size_t i = 0; i < plane.size(); ++i) {
        if (!empty.empty() && empty[i]) continue;
        if (std::isnan(plane[i])) continue;
        const double index = std::nearbyint(plane[i]);
        if (index < 0.0 || index >= static_cast<double>(table->size())) {
            continue;
        }
        counts[static_cast<int>(index)] += 1.0;
        total += 1.0;
    }
    for (const auto& [value, count] : counts) {
        legend.push_back({value, (*table)[value], count / total});
    }
    // Most common first; values of equal share in ascending order.
    std::stable_sort(legend.begin(), legend.end(),
                     [](const LegendEntry& a, const LegendEntry& b) {
                         return a.share > b.share;
                     });
    if (static_cast<int>(legend.size()) > limit) legend.resize(limit);
    return legend;
}

std::optional<DataFraction> data_fraction(const Pixels& pixels) {
    // A row or a column counts as holding data when at least this many of
    // its pixels do: a stray speck in an empty margin does not stretch
    // the frame to it.
    constexpr int kMinDataPixels = 2;
    const int width = pixels.width;
    const int height = pixels.height;
    if (width <= 0 || height <= 0 ||
        pixels.rgba.size() < static_cast<size_t>(width) * height * 4) {
        return std::nullopt;
    }
    std::vector<int> per_row(height, 0), per_col(width, 0);
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* row = pixels.at(0, y);
        for (int x = 0; x < width; ++x) {
            if (row[x * 4 + 3] > 0) {
                ++per_row[y];
                ++per_col[x];
            }
        }
    }
    const auto span = [](const std::vector<int>& counts, int at_least) {
        int first = -1, last = -1;
        for (int i = 0; i < static_cast<int>(counts.size()); ++i) {
            if (counts[i] >= at_least) {
                if (first < 0) first = i;
                last = i;
            }
        }
        return std::make_pair(first, last);
    };
    auto rows = span(per_row, kMinDataPixels);
    auto cols = span(per_col, kMinDataPixels);
    if (rows.first < 0 || cols.first < 0) {
        // Data too thin for the rule (a one-pixel line): any data at all.
        rows = span(per_row, 1);
        cols = span(per_col, 1);
        if (rows.first < 0) return std::nullopt;
    }
    const int left = std::max(cols.first - 1, 0);
    const int right = std::min(cols.second + 2, width);
    const int top = std::max(rows.first - 1, 0);
    const int bottom = std::min(rows.second + 2, height);
    if (left == 0 && top == 0 && right == width && bottom == height) {
        return std::nullopt;
    }
    return DataFraction{static_cast<double>(left) / width,
                        static_cast<double>(top) / height,
                        static_cast<double>(right) / width,
                        static_cast<double>(bottom) / height};
}

std::array<int, 2> centered_window(double pixel_x, double pixel_y, int width,
                                   int height, int image_width,
                                   int image_height) {
    int x0 = static_cast<int>(std::nearbyint(pixel_x)) - width / 2;
    int y0 = static_cast<int>(std::nearbyint(pixel_y)) - height / 2;
    x0 = std::min(std::max(x0, 0), std::max(0, image_width - width));
    y0 = std::min(std::max(y0, 0), std::max(0, image_height - height));
    return {x0, y0};
}

Window snippet_frame(double pixel_x, double pixel_y, int size,
                     int image_width, int image_height) {
    const int w = std::min(size, image_width);
    const int h = std::min(size, image_height);
    const auto [x0, y0] =
        centered_window(pixel_x, pixel_y, w, h, image_width, image_height);
    return {x0, y0, w, h};
}

}  // namespace geolabeller::raster
