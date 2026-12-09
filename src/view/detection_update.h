#pragma once

// Bringing Find Objects' training set (raster/training_set.h) up to date
// with the project: the Python app's app/detection/update.py.
//
// What the project says is read on the GUI thread (project_facts) into
// ImageFacts - plain copies - and the rest runs on the worker:
//
// plan_update (no reading, no network) compares the file's rows with the
// facts and says which rows are no longer right and which to add:
//
//   - every label with a class that was not rejected is a row of its
//     class, cut at its place. A label deleted, rejected, given another
//     class, linked or unlinked, or moved more than kSamePlacePx marks its
//     row removed, and a label without a row (new, moved, re-classed,
//     relinked) gets one;
//   - every proposal a person ignored in Model Review is a hard negative
//     row;
//   - on a fully labelled image (any label a person placed: Ryan,
//     2026-12-09) the ground away from every label is background: hard
//     negative rows cut at random places more than kKeepAway of a snippet
//     from any label, in squares of kBackgroundSquare resampled pixels (one
//     run of the network reads a square), as many in all as ``ratio``
//     times the labels, shared out over the images by their area. A
//     background row that a new label now sits near, or on an image no
//     longer fully labelled, is removed;
//   - an image whose pixels would now come out otherwise - its Display
//     Settings or its ground size changed (image_mark) - has every row
//     removed and is cut again; so has an image that left the project.
//
// New rows get their split at random, every class near the shares asked
// (trainingset::assign_splits): the labels of one linked object together.
//
// apply_update then reads the new rows' snippets and descriptions image by
// image (learn::read_places) and writes each image's as it is done, so a
// Stop keeps what was read.
//
// The random draws are numpy's, number for number: given the generator
// the Python app's session would pass, seeded alike, plan_update draws the
// same background places and splits.

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/chip_source.h"
#include "core/detections.h"
#include "core/display_settings.h"
#include "core/json.h"
#include "core/project.h"
#include "core/python_random.h"
#include "core/snippet_spec.h"
#include "learn/places.h"
#include "learn/trunk.h"
#include "raster/training_set.h"

namespace geolabeller::view::detection {

inline constexpr double kSamePlacePx = 0.5;     // a label moved less keeps its row
inline constexpr double kKeepAway = 0.5;        // of a snippet: background no nearer a label
inline constexpr int kBackgroundSquare = 512;   // resampled px: background cut in squares
inline constexpr int kPerSquare = 40;           // background places in one square at most

// A place on an image, in its original pixels.
struct Place {
    double x = 0.0;
    double y = 0.0;
    bool operator==(const Place&) const = default;
};

struct FactLabel {
    LabelId id = 0;
    std::string object_id;      // "" when not linked
    double x = 0.0;             // original pixels
    double y = 0.0;
    std::string class_name;
    bool operator==(const FactLabel&) const = default;
};

// One image as the detector sees it (the Python app's train.Source), for
// the scan and the miner. Places are original pixels.
struct Source {
    struct Object {
        double x = 0.0;
        double y = 0.0;
        std::string class_name;
        bool operator==(const Object&) const = default;
    };
    std::string path;
    std::string name;
    std::string group;
    int width = 0;              // original pixels
    int height = 0;
    PerAxis scale;              // resampled px per original px (scale_of)
    DisplaySettings display;    // the group's
    std::vector<Object> objects;    // taught
    std::vector<Place> others;      // not background, not taught (rejected,
                                    // or a class left out)
    std::vector<Place> ignored;     // background
    bool complete = false;          // every object on it is labelled
};

// One image as training sees it, copied on the GUI thread.
struct ImageFacts {
    std::string path;
    std::string name;
    std::string group;
    int width = 0;              // original pixels
    int height = 0;
    PerAxis scale;              // resampled px per original px
    DisplaySettings display;
    std::string mark;           // image_mark: how its pixels come out
    bool complete = false;      // every object on it is labelled
    std::vector<FactLabel> labels;
    std::vector<Place> others;  // rejected labels, labels with no class, and
                                // labels of the reserved class hard_negative
    std::vector<Place> ignored;

    // As the scan and the miner want it: ``taught`` classes' labels are its
    // objects, every other label one of its others (no ``taught``: every
    // label an object).
    Source source(const std::set<std::string>* taught = nullptr) const;
    // The resampled size over the original size, across and down.
    PerAxis factors() const;
    // The resampled image's area in pixels.
    double area() const;
    // Every label's place, original pixels: the labels, then the others.
    void near(std::vector<double>& xs, std::vector<double>& ys) const;
};

// A fingerprint of how an image's snippets come out: its Display Settings
// (``display``; null, the Python app's None), its ground size and the
// network that describes them. A row cut under another mark is cut again.
// The first 20 hex digits of SHA-256 of image_mark_text, which is
// json.dumps({"network", "display", "scale" (each round(s, 9)), "size"},
// sort_keys=True) to the character, so both apps mark an image alike.
std::string image_mark(const ImageEntry& image, const PerAxis& scale,
                       const DisplaySettings* display);
std::string image_mark_text(const ImageEntry& image, const PerAxis& scale,
                            const DisplaySettings* display);

// Every object on the image is labelled (Ryan, 2026-12-09: any label means
// all are) - unless every label on it came from the detector's own
// proposals (``imported``), which say only what the detector found; or the
// user marked it a hard negative source (no objects at all).
bool is_complete(const ImageEntry& image, const std::set<LabelId>& imported);

struct Facts {
    std::vector<ImageFacts> images;     // by path
    std::int64_t no_ground = 0;         // images left out: not georeferenced

    // Path -> its facts (a path twice: the later).
    std::map<std::string, const ImageFacts*> by_path() const;
    // Each class's labels, in the order the classes are first met.
    std::vector<std::pair<std::string, std::int64_t>> label_counts() const;
};

// Every image training can learn from: one with labels, a hard negative
// source, or one with ignored proposals on it (``notes``) - and
// georeferenced, the square being measured in metres. Each drawn by its
// group's Display Settings. In path order. A label rejected in review,
// with no class, or of the reserved class hard_negative is one of the
// image's others: kept away from, not learnt.
Facts project_facts(const Project& project, const SnippetSpec& spec,
                    const geolabeller::detection::Notes& notes);

// A fingerprint of what a training learns from: each image's labels
// (places, classes), ignored places, whether it is fully labelled and how
// its pixels come out; with ``extra`` (settings that change what is
// learnt), a JSON array standing for Python's tuple of them - numbers,
// texts, true and false, lists. Equal fingerprints, nothing new to learn.
// SHA-256 of Python's repr() of each, as the Python app writes it, so a
// detector made in either app knows whether the labels changed since.
std::string signature(const Facts& facts, const Json& extra = Json::array());
// The repr() text the signature hashes, one piece after another.
std::string signature_text(const Facts& facts,
                           const Json& extra = Json::array());

// -- the plan ---------------------------------------------------------------------

struct Plan {
    std::vector<std::int64_t> remove;                   // rows to mark removed, in order
    std::vector<raster::trainingset::NewRow> add;       // splits set
    std::int64_t keep = 0;                              // rows that stay

    // How many rows to remove ("remove") and to add of each kind
    // ("label", "background", "ignored", "mistake").
    std::map<std::string, std::int64_t> counts() const;
};

// For each (xs[i], ys[i]): further than ``distance`` from every near
// place (all true when there are none).
std::vector<bool> far(const std::vector<double>& xs,
                      const std::vector<double>& ys,
                      const std::vector<double>& near_x,
                      const std::vector<double>& near_y, double distance);

// kKeepAway of a snippet of ``pixels`` in the image's own pixels, across
// and down.
PerAxis keep_away_px(const ImageFacts& facts, int pixels);

// Far by an ellipse (``reach`` across and down) from every near place.
std::vector<bool> far_px(const std::vector<double>& xs,
                         const std::vector<double>& ys,
                         const std::vector<double>& near_x,
                         const std::vector<double>& near_y,
                         const PerAxis& reach);

// What to remove and add to bring the file to the project (see the top of
// this file). ``pixels``: the snippet's side; ``ratio``: background rows
// wanted, times the labels; ``shares``: train, validate, test. Draws the
// background places, then the splits, from ``rng``.
Plan plan_update(const raster::trainingset::Table& table, const Facts& facts,
                 int pixels, double ratio, const std::array<double, 3>& shares,
                 NumpyGenerator& rng);

// The table as it will be with ``remove`` removed.
raster::trainingset::Table without(const raster::trainingset::Table& table,
                                   const std::vector<std::int64_t>& remove);

// ``count`` rows of background on ``f`` at most: random squares of
// kBackgroundSquare resampled px (the whole image where it is smaller), up
// to kPerSquare random places in each more than kKeepAway of a snippet from
// every label. Fewer when the image is crowded: 3 x ceil(count /
// kPerSquare) + 3 squares are tried, no more.
std::vector<raster::trainingset::NewRow> background_places(
    const ImageFacts& f, std::int64_t count, int pixels, NumpyGenerator& rng);

// -- reading and writing ----------------------------------------------------------

struct Applied {
    std::map<std::string, std::int64_t> added;      // kind name -> rows
    std::int64_t removed = 0;
    std::int64_t unread = 0;    // rows on no data, or on an image not read
    // (image name, why) for each image that could not be read.
    std::vector<std::pair<std::string, std::string>> unreadable;
};

// Marks the plan's removed rows, then reads and adds its new rows image by
// image (in the order the plan first names each), each image's written
// when it is read. ``progress`` hears (text, rows done, rows in all);
// ``stop`` is asked before each square read. A stop throws LearnCancelled
// once the images done are in the file. An image that cannot be read is
// passed over and named in Applied::unreadable; a row on no data is left
// out (Applied::unread). The file's own errors are thrown.
Applied apply_update(const learn::Trunk& trunk,
                     raster::trainingset::TrainingSet& training_set,
                     const Plan& plan, const Facts& facts,
                     const LearnProgress& progress = {},
                     const LearnStop& stop = {});

// The snippets, descriptions and reads of ``rows`` on the image ``f``
// (learn::read_places through its raster::Resampled). Throws what opening
// the image throws, and LearnCancelled on a stop.
learn::Places read_rows(const learn::Trunk& trunk, const ImageFacts& f,
                        const std::vector<raster::trainingset::NewRow>& rows,
                        int pixels, const LearnStop& stop = {});

}  // namespace geolabeller::view::detection
