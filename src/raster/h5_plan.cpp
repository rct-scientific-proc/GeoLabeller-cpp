#include "raster/h5_plan.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <stdexcept>

#include "core/python_random.h"
#include "core/python_text.h"
#include "raster/display_read.h"

namespace geolabeller::raster {

const Choices<int>& split_choices() {
    static const Choices<int> choices = {
        {"Train (0)", 0}, {"Validate (1)", 1}, {"Test (2)", 2}};
    return choices;
}

const Choices<int>& channel_choices() {
    static const Choices<int> choices = {{"RGB (3 channels)", 3},
                                         {"Grayscale (1 channel)", 1}};
    return choices;
}

const Choices<std::string>& compression_choices() {
    static const Choices<std::string> choices = {
        {"None", ""}, {"gzip", "gzip"}, {"lzf", "lzf"}};
    return choices;
}

const Choices<std::string>& pixel_format_choices() {
    static const Choices<std::string> choices = {
        {"uint8 (stretched 0-255)", "uint8"},
        {"float32 grayscale (native / 0-1)", "float32"},
        {"float16 grayscale (native / 0-1, half precision)", "float16"}};
    return choices;
}

bool is_float_format(const std::string& pixel_dtype) {
    return pixel_dtype == "float32" || pixel_dtype == "float16";
}

std::vector<std::int64_t> snippet_positions(std::int64_t total,
                                            std::int64_t window,
                                            std::int64_t step) {
    std::vector<std::int64_t> positions;
    if (total < window) return positions;
    const std::int64_t stride = std::max<std::int64_t>(1, step);
    for (std::int64_t x = 0; x <= total - window; x += stride) {
        positions.push_back(x);
    }
    if (positions.back() != total - window) positions.push_back(total - window);
    return positions;
}

std::int64_t grid_step(int side, double overlap) {
    // Python's round(): halves to the even neighbour, as nearbyint does in
    // the default rounding mode.
    const double step = std::nearbyint(side * (1.0 - overlap));
    return std::max<std::int64_t>(1, static_cast<std::int64_t>(step));
}

namespace {

// int(round(value)), with the words Python raises in for what is not a
// number.
std::int64_t rounded(double value) {
    if (std::isnan(value)) {
        throw std::invalid_argument("cannot convert float NaN to integer");
    }
    if (std::isinf(value)) {
        throw std::invalid_argument(
            "cannot convert float infinity to integer");
    }
    return static_cast<std::int64_t>(std::nearbyint(value));
}

std::int64_t floor_half(int side) {
    // width // 2 of a size that is never negative.
    return side / 2;
}

}  // namespace

std::vector<Crop> positive_windows(const std::vector<LabelPoint>& points,
                                   int image_width, int image_height,
                                   int width, int height, int offset) {
    std::vector<Crop> crops;
    const std::int64_t max_x = static_cast<std::int64_t>(image_width) - width;
    const std::int64_t max_y =
        static_cast<std::int64_t>(image_height) - height;
    if (max_x < 0 || max_y < 0) return crops;

    // Where each spot's crop sits in the list, and how far its label is
    // from the crop's centre.
    std::map<std::pair<std::int64_t, std::int64_t>, std::pair<size_t, double>>
        held;
    const auto offer = [&](std::int64_t x0, std::int64_t y0, size_t index) {
        x0 = std::min(std::max<std::int64_t>(x0, 0), max_x);
        y0 = std::min(std::max<std::int64_t>(y0, 0), max_y);
        const LabelPoint& point = points[index];
        const double away =
            std::max(std::abs(point.x - (static_cast<double>(x0) +
                                         width / 2.0)),
                     std::abs(point.y - (static_cast<double>(y0) +
                                         height / 2.0)));
        const auto found = held.find({x0, y0});
        if (found == held.end()) {
            held[{x0, y0}] = {crops.size(), away};
            crops.push_back(
                {x0, y0, point.class_index, point.object_id, index});
        } else if (away < found->second.second) {
            // The nearer label takes the crop, which keeps its place.
            found->second.second = away;
            Crop& crop = crops[found->second.first];
            crop.class_index = point.class_index;
            crop.object_id = point.object_id;
            crop.owner = index;
        }
    };

    // Pass 1: the crop centred on every label, as the sub-image export and
    // the snippets frame it - first in the file, before any shifted copy.
    std::vector<std::array<std::int64_t, 2>> centres;
    centres.reserve(points.size());
    for (size_t index = 0; index < points.size(); ++index) {
        const LabelPoint& point = points[index];
        const std::int64_t round_x = rounded(point.x);
        const std::int64_t round_y = rounded(point.y);
        const auto [base_x, base_y] = centered_window(
            point.x, point.y, width, height, image_width, image_height);
        centres.push_back({round_x - floor_half(width),
                           round_y - floor_half(height)});
        offer(base_x, base_y, index);
    }

    // Pass 2: the eight copies, measured from the crop centred on the
    // label BEFORE the edge pushed it inside; each copy is pushed inside on
    // its own. Measured from the pushed crop, a label near an edge had
    // copies pushed clean off it (Python 2.9.11).
    if (offset > 0) {
        for (size_t index = 0; index < points.size(); ++index) {
            for (const int dy : {-offset, 0, offset}) {
                for (const int dx : {-offset, 0, offset}) {
                    if (dx == 0 && dy == 0) continue;
                    offer(centres[index][0] + dx, centres[index][1] + dy,
                          index);
                }
            }
        }
    }
    return crops;
}

std::vector<std::uint8_t> excluded_grid(
    const std::vector<std::array<std::int64_t, 2>>& positions,
    const std::vector<std::int64_t>& xs, const std::vector<std::int64_t>& ys,
    int width, int height) {
    std::vector<std::uint8_t> mask(xs.size() * ys.size(), 0);
    if (positions.empty() || mask.empty()) return mask;
    for (const auto& [px, py] : positions) {
        // numpy's searchsorted: "right" counts the offsets at or below,
        // "left" those strictly below.
        const auto ix0 = static_cast<size_t>(
            std::upper_bound(xs.begin(), xs.end(), px - width) - xs.begin());
        const auto ix1 = static_cast<size_t>(
            std::lower_bound(xs.begin(), xs.end(), px + width) - xs.begin());
        const auto iy0 = static_cast<size_t>(
            std::upper_bound(ys.begin(), ys.end(), py - height) - ys.begin());
        const auto iy1 = static_cast<size_t>(
            std::lower_bound(ys.begin(), ys.end(), py + height) - ys.begin());
        for (size_t iy = iy0; iy < iy1; ++iy) {
            for (size_t ix = ix0; ix < ix1; ++ix) {
                mask[iy * xs.size() + ix] = 1;
            }
        }
    }
    return mask;
}

std::vector<std::uint8_t> negative_split_pool(
    std::int64_t count, const std::array<double, 3>& ratio,
    NumpyGenerator& rng) {
    std::vector<std::uint8_t> pool;
    if (count <= 0) return pool;
    // Exact quotas, so a handful of negatives still splits in proportion;
    // cumulative bounds keep every share at or above none. (A negative
    // ratio, which the dialog cannot give, is not answered as Python's
    // slices would.)
    const double whole = static_cast<double>(count);
    const std::int64_t train = std::clamp<std::int64_t>(
        static_cast<std::int64_t>(std::nearbyint(whole * ratio[0])), 0,
        count);
    const std::int64_t upto_validate = std::clamp<std::int64_t>(
        std::max(static_cast<std::int64_t>(
                     std::nearbyint(whole * (ratio[0] + ratio[1]))),
                 train),
        0, count);
    pool.assign(static_cast<size_t>(count), 2);
    std::fill(pool.begin(), pool.begin() + train, std::uint8_t{0});
    std::fill(pool.begin() + train, pool.begin() + upto_validate,
              std::uint8_t{1});
    rng.shuffle(pool);
    return pool;
}

namespace {

std::vector<std::array<std::int64_t, 2>> places(
    const std::vector<Crop>& crops) {
    std::vector<std::array<std::int64_t, 2>> out;
    out.reserve(crops.size());
    for (const Crop& crop : crops) out.push_back({crop.x0, crop.y0});
    return out;
}

}  // namespace

std::optional<Estimate> estimate_export(
    const std::vector<ExportImage>& images, int width, int height,
    double overlap, int channels, int positive_offset,
    const std::string& pixel_dtype,
    const std::vector<std::string>* class_names) {
    try {
        const int offset = std::max(0, positive_offset);
        const std::int64_t step_x = grid_step(width, overlap);
        const std::int64_t step_y = grid_step(height, overlap);
        Estimate estimate;
        std::vector<std::pair<std::string, std::int64_t>> spread;
        const auto count_class = [&](const std::string& name) {
            for (auto& [known, count] : spread) {
                if (known == name) {
                    ++count;
                    return;
                }
            }
            spread.emplace_back(name, 1);
        };
        for (const ExportImage& request : images) {
            const int src_w = request.src_width;
            const int src_h = request.src_height;
            std::vector<Crop> crops;
            const bool fits = src_w >= width && src_h >= height;
            if (fits) {
                // A crop is counted under the class of the label it is
                // framed on - the label its object id comes from in the
                // export.
                std::vector<LabelPoint> points;
                for (const Label& label : request.labels) {
                    points.push_back({label.pixel_x, label.pixel_y, 0, ""});
                }
                crops = positive_windows(points, src_w, src_h, width, height,
                                         offset);
                for (const Crop& crop : crops) {
                    count_class(request.labels[crop.owner].class_name);
                }
                estimate.examples += static_cast<std::int64_t>(crops.size());
            } else if (src_w <= 0 || src_h <= 0) {
                // Unknown: every label still yields a crop at least; how
                // the ring merges at the edges cannot be told.
                for (const Label& label : request.labels) {
                    count_class(label.class_name);
                }
                estimate.examples +=
                    static_cast<std::int64_t>(request.labels.size());
            }
            // Known to be smaller than a snippet: the export writes nothing
            // from it, so nothing is counted (it was one crop a label
            // before 3.0.0).

            if (request.examples_only || !fits) continue;
            std::vector<std::array<std::int64_t, 2>> guarded = places(crops);
            if (!request.protect.empty()) {
                std::vector<LabelPoint> points;
                for (const Label& label : request.protect) {
                    points.push_back({label.pixel_x, label.pixel_y, 0, ""});
                }
                for (const auto& place :
                     places(positive_windows(points, src_w, src_h, width,
                                             height, offset))) {
                    guarded.push_back(place);
                }
            }
            const auto xs = snippet_positions(src_w, width, step_x);
            const auto ys = snippet_positions(src_h, height, step_y);
            const auto blocked = excluded_grid(guarded, xs, ys, width, height);
            estimate.negatives += static_cast<std::int64_t>(
                std::count(blocked.begin(), blocked.end(), std::uint8_t{0}));
        }

        const int stored_channels = is_float_format(pixel_dtype) ? 1 : channels;
        const int itemsize = pixel_dtype == "float32"   ? 4
                             : pixel_dtype == "float16" ? 2
                                                        : 1;
        estimate.total = estimate.examples + estimate.negatives;
        if (class_names != nullptr && !class_names->empty()) {
            // A dict comprehension: a name listed twice is one entry.
            for (const std::string& name : *class_names) {
                const auto listed = std::find_if(
                    estimate.per_class.begin(), estimate.per_class.end(),
                    [&](const auto& entry) { return entry.first == name; });
                if (listed != estimate.per_class.end()) continue;
                for (const auto& [known, count] : spread) {
                    if (known == name && count) {
                        estimate.per_class.emplace_back(name, count);
                        break;
                    }
                }
            }
        } else {
            estimate.per_class = std::move(spread);
        }
        estimate.bytes = estimate.total * width * height * stored_channels *
                         itemsize;
        return estimate;
    } catch (const std::invalid_argument&) {
        return std::nullopt;
    }
}

std::string format_estimate(const Estimate& estimate) {
    if (!estimate.total) return "Nothing to export with these settings.";
    std::string readable;
    if (estimate.bytes < 1024) {
        readable = std::to_string(estimate.bytes) + " bytes";
    } else {
        double size = static_cast<double>(estimate.bytes);
        const char* units[] = {"bytes", "KB", "MB", "GB", "TB"};
        for (int unit = 0; unit < 5; ++unit) {
            if (size < 1024.0 || unit == 4) {
                readable = python_fixed(size, 1) + " " + units[unit];
                break;
            }
            size /= 1024.0;
        }
    }
    std::string line = python_grouped(estimate.total) + " snippets";
    line += "  ·  " + python_grouped(estimate.examples) + " examples";
    line += "  ·  " + python_grouped(estimate.negatives) +
            " hard negatives";
    line += "  ·  ~" + readable;
    std::string spread;
    for (const auto& [name, count] : estimate.per_class) {
        if (!spread.empty()) spread += ", ";
        spread += name + " " + python_grouped(count);
    }
    if (!spread.empty()) line += "\n" + spread;
    return line;
}

}  // namespace geolabeller::raster
