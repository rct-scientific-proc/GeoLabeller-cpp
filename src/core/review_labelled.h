#pragma once

// Chips against the project's labels: a chip whose centre lies within a
// distance of a label already on its image is "labelled already", and the
// window says so. The C++ counterpart of the Python app's
// app/model_review/labelled.py.
//
// The labels are the truth of what is labelled, so the comparison is made
// again whenever the labels change - a label placed by hand, removed,
// moved, an import undone - and never goes stale as a stored memory did.
// A chip's own label - the one an import made or took over for it, named
// in the file's note - does not count: that chip is imported, not labelled
// by something else.
//
// The labels are bucketed by image and position, so a round of thousands
// of chips against a project of twenty thousand labels is a few lookups
// per chip, not a comparison of each with every label of its image.

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/project.h"
#include "core/review_source.h"
#include "core/settings.h"

namespace geolabeller {

// The Import Options distance: one number means "the same object"
// everywhere - duplicates on import, and this.
double default_distance(const Settings& settings);

// The project's labels, by image path and position (LabelIndex). The
// labels are not copied: the project must outlive the index unchanged.
class LabelIndex {
public:
    LabelIndex(const Project& project, double radius);

    // The labels within the radius of this place on this image, nearest
    // first (ties by id), ``exclude`` (a label id) left out.
    std::vector<Near> near(const std::string& image_path, double pixel_x,
                           double pixel_y,
                           std::optional<LabelId> exclude = std::nullopt) const;

    double radius() const { return radius_; }

private:
    struct Bucket {
        std::string image;
        std::int64_t column = 0;
        std::int64_t row = 0;
        bool operator==(const Bucket&) const = default;
    };
    struct BucketHash {
        size_t operator()(const Bucket& bucket) const noexcept;
    };

    double radius_;
    double cell_;
    std::unordered_map<Bucket, std::vector<const Label*>, BucketHash> buckets_;
};

// near_labels: the labels within ``radius`` of one place, nearest first:
// one image's labels looked through, for a single chip (a re-centre).
std::vector<Near> near_labels(const Project& project,
                              const std::string& image_path, double pixel_x,
                              double pixel_y, double radius,
                              std::optional<LabelId> exclude = std::nullopt);

// mark_near: give every chip its ``near`` list; true when any chip's
// standing changed (labelled already, or no longer).
bool mark_near(std::vector<Chip>& chips, const Project& project, double radius);

}  // namespace geolabeller
