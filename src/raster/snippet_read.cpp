#include "raster/snippet_read.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <set>

#include "raster/nodata.h"
#include "raster/rasterio_like.h"
#include "raster/source_impl.h"
#include "raster/stretch.h"

namespace geolabeller::raster {

namespace {

constexpr const char* kNotRead = "The image's pixels could not be read";

ReadResult failed(RgbImage& out, std::string* error, const char* what) {
    out = RgbImage();
    if (error != nullptr) *error = what;
    return ReadResult::Failed;
}

bool every(const std::vector<std::uint8_t>& mask) {
    return !mask.empty() &&
           std::find(mask.begin(), mask.end(), std::uint8_t{0}) == mask.end();
}

void through_lut(RgbImage& picture, const DisplaySettings& settings) {
    const auto lut = settings.lut();
    if (!lut) return;
    const size_t count = picture.rgb.size() / 3;
    for (size_t i = 0; i < count; ++i) {
        std::uint8_t* pixel = picture.rgb.data() + i * 3;
        pixel[0] = (*lut)[0][pixel[0]];
        pixel[1] = (*lut)[1][pixel[1]];
        pixel[2] = (*lut)[2][pixel[2]];
    }
}

// A window as the default settings draw it: the first three bands, or the
// first as grey, bytes as stored and anything else through the file's
// stretch. This is the exports' own read, so every band is read: no data
// is asked of them all.
ReadResult window_pixels(Source& source, const Window& window,
                         RgbImage& out, std::string* error) {
    const int bands = source.bands();
    const int drawn = bands >= 3 ? 3 : 1;
    const size_t count = static_cast<size_t>(window.width) * window.height;
    const auto scaling =
        cached_band_scaling(source, DisplaySettings().stretch);
    out.width = window.width;
    out.height = window.height;
    out.rgb.assign(count * 3, 0);
    NoDataByBand told(source, window, window.width, window.height);
    if (!scaling && source.is_bytes()) {
        std::vector<std::uint8_t> plane;
        for (int band = 1; band <= bands; ++band) {
            if (!source.read(band, window, window.width, window.height,
                             plane)) {
                return failed(out, error, kNotRead);
            }
            told.add(band, plane);
            if (band > drawn) continue;
            for (size_t i = 0; i < count; ++i) {
                out.rgb[i * 3 + (band - 1)] = plane[i];
            }
        }
    } else {
        std::vector<double> plane;
        for (int band = 1; band <= bands; ++band) {
            if (!source.read(band, window, window.width, window.height,
                             plane)) {
                return failed(out, error, kNotRead);
            }
            told.add(band, plane, band <= drawn);
            if (band > drawn) continue;
            // In single precision from the first step to the last, the
            // scale included, as the exports' arithmetic is: the stretch
            // of display_read works its scale out in double, and the two
            // differ by a grey level now and then.
            const bool stretch =
                scaling &&
                band <= static_cast<int>(scaling->lows.size());
            const float low = stretch ? scaling->lows[band - 1] : 0.0f;
            const float scale =
                stretch ? 255.0f / std::max(scaling->highs[band - 1] - low,
                                            1e-6f)
                        : 1.0f;
            for (size_t i = 0; i < count; ++i) {
                float value = static_cast<float>(plane[i]);
                if (stretch) {
                    value -= low;
                    value *= scale;
                }
                out.rgb[i * 3 + (band - 1)] = display_byte(value);
            }
        }
    }
    if (every(told.result())) {
        out = RgbImage();
        return ReadResult::Empty;
    }
    if (drawn == 1) {
        for (size_t i = 0; i < count; ++i) {
            out.rgb[i * 3 + 1] = out.rgb[i * 3];
            out.rgb[i * 3 + 2] = out.rgb[i * 3];
        }
    }
    return ReadResult::Drawn;
}

// ``window`` shrunk to out_width x out_height, drawn through settings that
// are not the default ones, or through the file's colour table. A snippet
// (``whole_picture`` false) is Empty when every pixel is no data; the
// picture of a whole image is drawn whatever it holds.
ReadResult drawn_through(Source& source, const Window& window, int out_width,
                         int out_height, const DisplaySettings& settings,
                         bool whole_picture, RgbImage& out,
                         std::string* error) {
    const size_t count = static_cast<size_t>(out_width) * out_height;
    out.width = out_width;
    out.height = out_height;
    out.rgb.assign(count * 3, 0);
    std::vector<double> plane;

    if (const auto band = paletted_band(settings, source)) {
        // An index is a category, not a quantity: its colour, unstretched;
        // black for no data and for a value the table does not reach.
        if (!source.read(*band, window, out_width, out_height, plane)) {
            return failed(out, error, kNotRead);
        }
        NoDataByBand told(source, window, out_width, out_height);
        told.add(*band, plane);
        const std::vector<std::uint8_t> empty = told.result();
        if (!whole_picture && every(empty)) {
            out = RgbImage();
            return ReadResult::Empty;
        }
        const auto table = colour_table(source, *band);
        for (size_t i = 0; i < count; ++i) {
            if (!empty.empty() && empty[i]) continue;
            if (std::isnan(plane[i])) continue;
            const double index = std::nearbyint(plane[i]);
            if (index < 0.0 || index >= static_cast<double>(table->size())) {
                continue;
            }
            const auto& colour = (*table)[static_cast<size_t>(index)];
            std::copy(colour.begin(), colour.end(), out.rgb.begin() + i * 3);
        }
        through_lut(out, settings);
        return ReadResult::Drawn;
    }

    const std::array<int, 3> chosen = settings.source_bands(source.bands());
    const std::set<int> unique(chosen.begin(), chosen.end());
    const auto scaling = cached_band_scaling(source, settings.stretch);
    NoDataByBand told(source, window, out_width, out_height);
    for (const int band : unique) {
        if (!source.read(band, window, out_width, out_height, plane)) {
            return failed(out, error, kNotRead);
        }
        if (!whole_picture) told.add(band, plane);
        for (int channel = 0; channel < 3; ++channel) {
            if (chosen[channel] != band) continue;
            for (size_t i = 0; i < count; ++i) {
                out.rgb[i * 3 + channel] = display_byte(
                    stretched(plane[i], scaling.get(), band - 1));
            }
        }
    }
    if (!whole_picture && every(told.result())) {
        out = RgbImage();
        return ReadResult::Empty;
    }
    through_lut(out, settings);
    return ReadResult::Drawn;
}

bool inside(const Source& source, const Window& window) {
    return window.width > 0 && window.height > 0 && window.x >= 0 &&
           window.y >= 0 && window.x + window.width <= source.width() &&
           window.y + window.height <= source.height();
}

}  // namespace

ReadResult read_display_window(Source& source, const Window& asked,
                               const DisplaySettings& settings, RgbImage& out,
                               std::string* error) {
    // Cut to the image, as a read that may not leave the image is.
    const auto within = [](std::int64_t value, std::int64_t most) {
        return static_cast<int>(std::clamp<std::int64_t>(value, 0, most));
    };
    const int left = within(asked.x, source.width());
    const int top = within(asked.y, source.height());
    const Window window = {
        left, top,
        within(static_cast<std::int64_t>(asked.x) + asked.width,
               source.width()) - left,
        within(static_cast<std::int64_t>(asked.y) + asked.height,
               source.height()) - top};
    if (!inside(source, window)) {
        out = RgbImage();
        return ReadResult::Empty;
    }
    if (!settings.is_default() || paletted_band(settings, source)) {
        return drawn_through(source, window, window.width, window.height,
                             settings, false, out, error);
    }
    return window_pixels(source, window, out, error);
}

ReadResult read_display_window(const std::string& image_path,
                               const Window& window,
                               const DisplaySettings& settings, RgbImage& out,
                               std::string* error) {
    out = RgbImage();
    Source* source = thread_source(image_path, error);
    if (source == nullptr) return ReadResult::Failed;
    return read_display_window(*source, window, settings, out, error);
}

ReadResult read_label_snippet(Source& source, double pixel_x, double pixel_y,
                              int size_px, const DisplaySettings& settings,
                              RgbImage& out, std::string* error) {
    return read_display_window(
        source,
        snippet_frame(pixel_x, pixel_y, size_px, source.width(),
                      source.height()),
        settings, out, error);
}

ReadResult read_label_snippet(const std::string& image_path, double pixel_x,
                              double pixel_y, int size_px,
                              const DisplaySettings& settings, RgbImage& out,
                              std::string* error) {
    out = RgbImage();
    Source* source = thread_source(image_path, error);
    if (source == nullptr) return ReadResult::Failed;
    return read_label_snippet(*source, pixel_x, pixel_y, size_px, settings,
                              out, error);
}

std::optional<RawWindow> read_label_window_raw(Source& source, double pixel_x,
                                               double pixel_y, int size_px,
                                               std::string* error) {
    RawWindow raw;
    raw.frame = snippet_frame(pixel_x, pixel_y, size_px, source.width(),
                              source.height());
    raw.bands = source.bands();
    raw.dtype = source.dtype();
    raw.nodata = rasterio_nodata(source.impl().band(1));
    if (!inside(source, raw.frame)) {
        if (error != nullptr) *error = "The window is not inside the image";
        return std::nullopt;
    }
    const size_t count =
        static_cast<size_t>(raw.frame.width) * raw.frame.height;
    raw.values.reserve(count * raw.bands);
    std::vector<double> plane;
    for (int band = 1; band <= raw.bands; ++band) {
        if (!source.read(band, raw.frame, raw.frame.width, raw.frame.height,
                         plane)) {
            if (error != nullptr) *error = kNotRead;
            return std::nullopt;
        }
        raw.values.insert(raw.values.end(), plane.begin(), plane.end());
    }
    return raw;
}

std::optional<RawWindow> read_label_window_raw(const std::string& image_path,
                                               double pixel_x, double pixel_y,
                                               int size_px,
                                               std::string* error) {
    Source* source = thread_source(image_path, error);
    if (source == nullptr) return std::nullopt;
    return read_label_window_raw(*source, pixel_x, pixel_y, size_px, error);
}

std::optional<ImageOverview> read_image_overview(
    Source& source, const DisplaySettings& settings, int max_side,
    std::string* error) {
    if (max_side < 1) {
        if (error != nullptr) *error = "The picture has no size";
        return std::nullopt;
    }
    ImageOverview overview;
    overview.factor = std::max(
        1.0, std::max(source.width(), source.height()) /
                 static_cast<double>(max_side));
    const int out_width = std::max(
        1, static_cast<int>(std::nearbyint(source.width() / overview.factor)));
    const int out_height = std::max(
        1,
        static_cast<int>(std::nearbyint(source.height() / overview.factor)));
    if (drawn_through(source, source.whole(), out_width, out_height, settings,
                      true, overview.picture, error) != ReadResult::Drawn) {
        return std::nullopt;
    }
    return overview;
}

std::optional<ImageOverview> read_image_overview(
    const std::string& image_path, const DisplaySettings& settings,
    int max_side, std::string* error) {
    Source* source = thread_source(image_path, error);
    if (source == nullptr) return std::nullopt;
    return read_image_overview(*source, settings, max_side, error);
}

}  // namespace geolabeller::raster
