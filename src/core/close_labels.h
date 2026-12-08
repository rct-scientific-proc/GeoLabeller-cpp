#pragma once

// Clean Close Labels: two labels on one image within a few pixels of each
// other, found so they can be looked at side by side and thinned. The C++
// counterpart of the search in the Python app's app/close_labels.py (its
// window is not here).
//
// Labels pile up on an object: two people labelled it, an import landed on
// a label already there with Import Options set to keep both, a hand
// slipped. The search finds, on every image, each two labels whose centres
// lie within a distance in pixels of the image, filtered to the same
// class, to different classes, or any, and with or without pairs that are
// already one linked object.
//
// It buckets each image's labels by a grid of the distance, so a project
// of twenty thousand labels is one pass and not a comparison of every
// label with every other.

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "core/duplicates.h"
#include "core/project.h"

namespace geolabeller {

// Which pairs: the names the setting is stored under.
inline constexpr const char* kAnyClasses = "any";
inline constexpr const char* kSameClass = "same";
inline constexpr const char* kDifferentClasses = "different";

struct ClassFilter {
    const char* name;
    const char* text;       // as the window's list words it
};
inline constexpr std::array<ClassFilter, 3> kClassFilters{{
    {kAnyClasses, "Any classes"},
    {kSameClass, "The same class only"},
    {kDifferentClasses, "Different classes only"},
}};

// The sizes, in pixels of the image, of the snippet read around each label
// of a pair.
inline constexpr std::array<int, 5> kCloseLabelChipSizes{96, 128, 160, 224,
                                                         320};
inline constexpr int kDefaultCloseLabelChipPx = 160;

// The Clean Close Labels settings. This logic reads no settings: whoever
// keeps them fills this in and passes it.
struct CloseLabelOptions {
    // Pixels of the image. Until the user sets one it is the Import
    // Options distance (close_label_defaults).
    double distance_px = kDefaultDuplicateDistancePx;
    std::string classes = kAnyClasses;
    bool include_linked = true;
    int chip_px = kDefaultCloseLabelChipPx;

    // As stored settings are read: the distance brought within 0..10000
    // (the default when it is no number), a filter that is none of the
    // three is any, and a chip size not on the list is the default.
    CloseLabelOptions checked() const;
};

// The settings before the user has changed any: the distance starts as
// the Import Options distance.
CloseLabelOptions close_label_defaults(const DuplicateOptions& import_options);

// Two labels on one image within the distance; ``a_id`` is the lower id.
// ``linked``: the two are one object already.
struct ClosePair {
    std::string image_path;
    LabelId a_id = 0;
    LabelId b_id = 0;
    double distance = 0.0;
    bool linked = false;

    std::string image_name() const;
    std::array<LabelId, 2> ids() const { return {a_id, b_id}; }
};

// Every two labels on one image whose centres lie within ``distance``
// pixels of each other: images in project order, and within an image the
// closest pair first (of pairs as close, by the lower id, then the
// higher).
//
// ``classes`` is kAnyClasses, kSameClass (the two of one class) or
// kDifferentClasses; ``include_linked`` false leaves out the pairs that
// are one object. A distance below zero, or that is no number, is zero:
// labels on one spot. A label whose place on the image is no number is in
// no pair.
std::vector<ClosePair> find_close_pairs(const Project& project,
                                        double distance,
                                        std::string_view classes = kAnyClasses,
                                        bool include_linked = true);

// The status line for a search's result.
std::string describe_close_pairs(const std::vector<ClosePair>& pairs);

}  // namespace geolabeller
