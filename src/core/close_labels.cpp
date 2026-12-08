#include "core/close_labels.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

#include "core/canonical_path.h"
#include "core/hypot.h"

namespace geolabeller {

namespace {

// floor(value) as an integer. Python's are unbounded; here one past any
// image a file could hold stays put, with room left to step to the square
// beside it.
std::int64_t floor_index(double value) {
    constexpr std::int64_t limit = 4'000'000'000'000'000'000;
    const double whole = std::floor(value);
    if (whole > static_cast<double>(limit)) return limit;
    if (whole < -static_cast<double>(limit)) return -limit;
    return static_cast<std::int64_t>(whole);
}

struct Square {
    std::int64_t column = 0;
    std::int64_t row = 0;
    bool operator==(const Square&) const = default;
};

struct SquareHash {
    size_t operator()(const Square& square) const noexcept {
        const std::uint64_t a = static_cast<std::uint64_t>(square.column);
        const std::uint64_t b = static_cast<std::uint64_t>(square.row);
        return static_cast<size_t>((a * 0x9E3779B97F4A7C15ull) ^
                                   (b + 0x7F4A7C159E3779B9ull + (a << 6) +
                                    (a >> 2)));
    }
};

// The labels of one grid square, in the order they are on the image.
struct Bucket {
    Square square;
    std::vector<const Label*> labels;
};

// One pair before another in the list, as Python compares the tuples
// (distance, lower id, higher id): by the first part that differs.
bool listed_before(const ClosePair& p, const ClosePair& q) {
    if (p.distance != q.distance) return p.distance < q.distance;
    if (p.a_id != q.a_id) return p.a_id < q.a_id;
    return p.b_id < q.b_id;
}

}  // namespace

CloseLabelOptions CloseLabelOptions::checked() const {
    CloseLabelOptions out;
    if (!std::isnan(distance_px)) {
        // min(max(value, 0.0), 10000.0)
        double value = 0.0 > distance_px ? 0.0 : distance_px;
        if (kMaxDuplicateDistancePx < value) value = kMaxDuplicateDistancePx;
        out.distance_px = value;
    }
    for (const ClassFilter& known : kClassFilters) {
        if (classes == known.name) out.classes = classes;
    }
    out.include_linked = include_linked;
    if (std::find(kCloseLabelChipSizes.begin(), kCloseLabelChipSizes.end(),
                  chip_px) != kCloseLabelChipSizes.end()) {
        out.chip_px = chip_px;
    }
    return out;
}

CloseLabelOptions close_label_defaults(
    const DuplicateOptions& import_options) {
    CloseLabelOptions options;
    options.distance_px = import_options.checked().distance_px;
    return options;
}

std::string ClosePair::image_name() const { return base_name(image_path); }

std::vector<ClosePair> find_close_pairs(const Project& project,
                                        double distance,
                                        std::string_view classes,
                                        bool include_linked) {
    // max(0.0, distance) and max(distance, 0.5) as Python works them out:
    // a distance that is no number is 0.
    distance = distance > 0.0 ? distance : 0.0;
    const double cell = 0.5 > distance ? 0.5 : distance;
    const bool same_only = classes == kSameClass;
    const bool different_only = classes == kDifferentClasses;

    std::vector<ClosePair> pairs;
    for (const auto& image : project.images()) {
        const std::vector<Label>& labels = image->labels;
        if (labels.size() < 2) continue;

        // The squares in the order their first label is met.
        std::vector<Bucket> buckets;
        std::unordered_map<Square, size_t, SquareHash> bucket_of;
        for (const Label& label : labels) {
            // A label with no place on the image is close to nothing (the
            // Python app stops here with an error).
            if (!std::isfinite(label.pixel_x) ||
                !std::isfinite(label.pixel_y)) {
                continue;
            }
            const Square square{floor_index(label.pixel_x / cell),
                                floor_index(label.pixel_y / cell)};
            const auto [found, added] =
                bucket_of.try_emplace(square, buckets.size());
            if (added) buckets.push_back({square, {}});
            buckets[found->second].labels.push_back(&label);
        }

        std::vector<ClosePair> found;
        for (const Bucket& bucket : buckets) {
            for (std::int64_t dx = -1; dx <= 1; ++dx) {
                for (std::int64_t dy = -1; dy <= 1; ++dy) {
                    const auto other = bucket_of.find(
                        {bucket.square.column + dx, bucket.square.row + dy});
                    if (other == bucket_of.end()) continue;
                    for (const Label* a : bucket.labels) {
                        for (const Label* b : buckets[other->second].labels) {
                            // Each pair once, from the side of the lower
                            // id (a square against itself included).
                            if (a->id >= b->id) continue;
                            const double d =
                                python_hypot(a->pixel_x - b->pixel_x,
                                             a->pixel_y - b->pixel_y);
                            if (d > distance) continue;
                            const bool same = a->class_name == b->class_name;
                            if (same_only && !same) continue;
                            if (different_only && same) continue;
                            const bool linked = !a->object_id.empty() &&
                                                a->object_id == b->object_id;
                            if (linked && !include_linked) continue;
                            found.push_back(
                                {image->path, a->id, b->id, d, linked});
                        }
                    }
                }
            }
        }
        std::stable_sort(found.begin(), found.end(), listed_before);
        pairs.insert(pairs.end(), std::make_move_iterator(found.begin()),
                     std::make_move_iterator(found.end()));
    }
    return pairs;
}

std::string describe_close_pairs(const std::vector<ClosePair>& pairs) {
    if (pairs.empty()) {
        return "No two labels within the distance on one image.";
    }
    std::unordered_set<std::string_view> images;
    size_t linked = 0;
    for (const ClosePair& pair : pairs) {
        images.insert(pair.image_path);
        if (pair.linked) ++linked;
    }
    std::string text = std::to_string(pairs.size()) + " pair" +
                       (pairs.size() == 1 ? "" : "s") + " on " +
                       std::to_string(images.size()) + " image" +
                       (images.size() == 1 ? "" : "s");
    if (linked > 0) {
        text += ", " + std::to_string(linked) + " of them one linked object";
    }
    return text + ".";
}

}  // namespace geolabeller
