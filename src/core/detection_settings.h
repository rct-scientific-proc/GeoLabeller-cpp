#pragma once

// What a Find Objects training is told, and the rules it reads the project
// by: the parts of the Python app's app/detection/session.py that are
// neither the training set's rows (view/detection_session) nor the scores
// (core/detection_scores).
//
// The settings are kept as the Python app keeps them: Settings::to_dict is
// session.Settings.to_dict (dataclasses.asdict), written into the detector
// file and the app's settings as json.dumps writes it, and from_dict reads
// back what either app wrote, a value of the wrong kind taken as Python's
// int(), float() and bool() take it, and every number held within its
// range.

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/detections.h"
#include "core/json.h"
#include "core/project.h"
#include "core/snippet_spec.h"

namespace geolabeller::detection {

// A class is taught from this many labels.
inline constexpr int kMinLabels = 10;
// Mining looks at scan tiles of the fully labelled images, taken at random
// until their area is this many resampled pixels - not whole images, so a
// round costs the same however large they are (MINING_AREA).
inline constexpr double kMiningArea = 128'000'000.0;
inline constexpr int kMinedPerImage = 100;      // mistakes kept from one image
inline constexpr double kMinedFloor = 0.2;      // a mistake is at least this sure
inline constexpr int kNamerPerClass = 500;      // labels a class the second
                                                // look learns from
inline constexpr int kLookBatch = 32;           // labels' snippets described
                                                // at once
// The second look's views of a snippet (classify.VIEWS): 1 as it is, 2 and
// its mirror, 8 the four quarter turns of each.
inline constexpr int kSecondLookViews = 8;

struct Settings {
    double metres = 30.0;
    int pixels = 100;
    std::vector<std::string> left_out;              // classes not taught
    std::array<std::int64_t, 3> split = {70, 15, 15};   // percent
    double ratio = 10.0;        // hard negatives at most, per label
    std::int64_t batch = 64;
    std::int64_t epochs = 100;  // at most; early stopping ends most sooner
    std::int64_t mining = 1;
    bool second_look = true;
    std::int64_t views = kSecondLookViews;
    double threshold = 0.5;
    std::int64_t seed = 0;

    // std::invalid_argument, in the Python app's words, unless both sizes
    // are above zero.
    SnippetSpec spec() const;
    // The split as fractions: each over their sum.
    std::array<double, 3> shares() const;

    // dataclasses.asdict, in its order: metres, pixels, left_out, split,
    // ratio, batch, epochs, mining, second_look, views, threshold, seed.
    Json to_dict() const;

    // from_dict: the defaults with what ``data`` holds of them. A value
    // that int(), float() or (for the split) int() of each item cannot
    // take - an infinite number for a whole one included - is passed by;
    // a list of left-out classes is read as str() spells each; the second
    // look is true, false, 1, 0, "true" or "false" in any case, or passed
    // by; anything but an object is the defaults. Then: a square that is
    // not a finite number above zero, or a snippet size not above zero,
    // is the defaults whole; a split that is not three shares of at least
    // 0 summing to 100, the first above 0, is 70 / 15 / 15; views other
    // than 1, 2 and 8 are 8; a NaN ratio or threshold, or a negative
    // seed, is the default (2026-12-10: a NaN passed, and a negative seed
    // made every training fail); mining is held to 0..5, the ratio to
    // 1..100, the batch to 8..4096, the epochs to 1..1000 and the
    // threshold to 0.05..0.99.
    static Settings from_dict(const Json& data);

    bool operator==(const Settings&) const = default;
};

// -- the project, read on the GUI thread ----------------------------------------

// class_counts: the labels of each class that could be taught (not
// rejected).
std::map<std::string, std::int64_t> class_counts(const Project& project);

// class_order: the project's classes, then those only labels name, sorted.
std::vector<std::string> class_order(const Project& project);

// taught_classes: the classes a training would teach - kMinLabels labels
// or more, and not left out - in class_order's order.
std::vector<std::string> taught_classes(const Project& project,
                                        const Settings& settings);

// is_complete: every object on the image is labelled (Ryan, 2026-12-09:
// any label means all are) - unless every label on it came from the
// detector's own proposals (``notes``' imported), which say only what the
// detector found; or the user marked it a hard negative source (no
// objects at all).
bool is_complete(const ImageEntry& image, const Notes& notes);

// needs_scan: an image a run looks at - not fully labelled, and not a
// hard negative source (all background, by the user's word).
bool needs_scan(const ImageEntry& image, const Notes& notes);

// square_px: the snippet's square in the image's own pixels, for an image
// resampled by ``scale`` (scale_of): pixels / max(scale across, 1e-9).
double square_px(const PerAxis& scale, const SnippetSpec& spec);

}  // namespace geolabeller::detection
