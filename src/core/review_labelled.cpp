#include "core/review_labelled.h"

#include <algorithm>

#include "core/hypot.h"
#include "core/numbers.h"
#include "core/tool_settings.h"

namespace geolabeller {

namespace {

// Sorted by (distance, label_id), as Python sorts them: stable, so two
// labels at one distance with one id stay in the order met.
void nearest_first(std::vector<Near>& found) {
    std::stable_sort(found.begin(), found.end(), [](const Near& a, const Near& b) {
        if (a.distance != b.distance) return a.distance < b.distance;
        return a.label_id < b.label_id;
    });
}

Near near_of(const Label& label, double distance) {
    return {label.id, label.class_name, label.pixel_x, label.pixel_y, distance};
}

}  // namespace

double default_distance(const Settings& settings) {
    return import_options(settings).distance_px;
}

size_t LabelIndex::BucketHash::operator()(const Bucket& bucket) const noexcept {
    const size_t a = std::hash<std::string>()(bucket.image);
    const auto b = static_cast<std::uint64_t>(bucket.column);
    const auto c = static_cast<std::uint64_t>(bucket.row);
    return a ^ static_cast<size_t>(b * 0x9E3779B97F4A7C15ull) ^
           static_cast<size_t>((c + 0x7F4A7C159E3779B9ull) * 0xC2B2AE3D27D4EB4Full);
}

LabelIndex::LabelIndex(const Project& project, double radius)
    // max(0.0, radius): a NaN is 0, as Python's max has it.
    : radius_(radius > 0.0 ? radius : 0.0),
      cell_(1e-6 > radius_ ? 1e-6 : radius_) {
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            buckets_[{image->path,
                      review_square(python_floordiv(label.pixel_x, cell_)),
                      review_square(python_floordiv(label.pixel_y, cell_))}]
                .push_back(&label);
        }
    }
}

std::vector<Near> LabelIndex::near(const std::string& image_path,
                                   double pixel_x, double pixel_y,
                                   std::optional<LabelId> exclude) const {
    const std::int64_t column = review_square(python_floordiv(pixel_x, cell_));
    const std::int64_t row = review_square(python_floordiv(pixel_y, cell_));
    std::vector<Near> found;
    for (std::int64_t dx = -1; dx <= 1; ++dx) {
        for (std::int64_t dy = -1; dy <= 1; ++dy) {
            const auto bucket = buckets_.find({image_path, column + dx, row + dy});
            if (bucket == buckets_.end()) continue;
            for (const Label* label : bucket->second) {
                if (exclude && label->id == *exclude) continue;
                const double distance = python_hypot(label->pixel_x - pixel_x,
                                                     label->pixel_y - pixel_y);
                if (distance <= radius_) found.push_back(near_of(*label, distance));
            }
        }
    }
    nearest_first(found);
    return found;
}

std::vector<Near> near_labels(const Project& project,
                              const std::string& image_path, double pixel_x,
                              double pixel_y, double radius,
                              std::optional<LabelId> exclude) {
    std::vector<Near> found;
    const ImageEntry* image = project.image(image_path);
    if (image == nullptr) return found;
    for (const Label& label : image->labels) {
        if (exclude && label.id == *exclude) continue;
        const double distance =
            python_hypot(label.pixel_x - pixel_x, label.pixel_y - pixel_y);
        if (distance <= radius) found.push_back(near_of(label, distance));
    }
    nearest_first(found);
    return found;
}

bool mark_near(std::vector<Chip>& chips, const Project& project, double radius) {
    const LabelIndex index(project, radius);
    bool changed = false;
    for (Chip& chip : chips) {
        // The chip's own label is left out while the note stands; a note
        // that does not - its label gone, or of another class now - is no
        // claim on the label there.
        const std::optional<LabelId> own =
            chip.reviewed_before() ? chip.earlier->label_id : std::nullopt;
        const bool before = chip.labelled_already();
        chip.near = index.near(chip.image_path, chip.pixel_x, chip.pixel_y, own);
        if (chip.labelled_already() != before) changed = true;
    }
    return changed;
}

}  // namespace geolabeller
