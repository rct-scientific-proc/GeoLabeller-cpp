#pragma once

// Training and running the detector on a project: the C++ of the Python
// app's app/detection/session.py - the rows of the training set a fit
// learns from (taught_in, choose_rows), the jobs a worker thread runs
// (update_job, train_job, scan_job) and their parts (mine, fit_detector,
// fit_namer, scan_one). The settings and the project's rules are
// core/detection_settings.h, the scores core/detection_scores.h.
//
// Every draw is numpy's Generator's, as the Python app draws them: the
// same seed takes the same rows, tiles and splits. (Bringing the training
// set up to date draws unseeded, in both apps.)
//
// The jobs take ResNet18 loaded (the Python app loads it in each job);
// they tell ``progress`` what they are doing, ask ``stop`` between pieces
// of work and throw LearnCancelled on a stop, LearnRefused where the
// Python app raises ValueError for the user to read.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/chip_source.h"
#include "core/detection_settings.h"
#include "core/detections.h"
#include "core/detector_model.h"
#include "core/json.h"
#include "core/python_random.h"
#include "learn/detector_head.h"
#include "learn/trunk.h"
#include "raster/resampled.h"
#include "raster/training_set.h"
#include "view/detection_update.h"

namespace geolabeller::detection {

// The rows of the training set a fit learns from, by row index.
struct Chosen {
    std::vector<std::int64_t> rows;
    std::vector<std::int64_t> y;        // 0 background, 1.. the classes
    std::vector<std::int64_t> split;    // 0 train, 1 validate, 2 test
    std::vector<std::string> classes;

    // {"train": {"labels", "hard_negatives"}, "validate": ..., "test": ...}
    Json counts() const;
};

// taught_in: the classes taught - kMinLabels label rows or more in the
// file (not removed), not left out - in ``order`` (the project's), then
// the file's others sorted by name.
std::vector<std::string> taught_in(const raster::trainingset::Table& table,
                                   const Settings& settings,
                                   const std::vector<std::string>& order);

// choose_rows: every active label row of ``classes``; and, split by split,
// hard negatives up to floor(``ratio`` times that split's labels): the
// ignored places first (the user's own word), then the detector's mistakes
// up to half of what is left, then background, either kind taking up what
// the other leaves. A kind with more rows than wanted gives a random
// choice of them (numpy's choice without replacement, from ``rng``). In
// row order. std::invalid_argument for a NaN ratio, as Python cannot
// floor one.
Chosen choose_rows(const raster::trainingset::Table& table,
                   const std::vector<std::string>& classes, double ratio,
                   NumpyGenerator& rng);

// signature: what a training learns from (view::detection::signature) with
// the settings that change what is learnt - metres, pixels, the split,
// ratio, batch, epochs, mining, second look, views - and ``classes``.
std::string training_signature(const view::detection::Facts& facts,
                               const Settings& settings,
                               const std::vector<std::string>& classes);

// -- training ---------------------------------------------------------------------

// What update_job did: the rows added and removed, and the file after
// (describe_file).
struct UpdateResult {
    view::detection::Applied applied;
    std::optional<raster::trainingset::FileInfo> held;
    double seconds = 0.0;
};

// update_job: the training set at ``set_path`` (made when there is none)
// brought up to date with ``facts``: plan_update, then apply_update. The
// file's own errors are thrown (TrainingSetError).
UpdateResult update_job(const learn::Trunk& trunk,
                        const view::detection::Facts& facts,
                        const Settings& settings, const std::string& set_path,
                        const LearnProgress& progress = {},
                        const LearnStop& stop = {});

struct TrainResult {
    DetectorModel model;
    view::detection::Applied applied;
    std::optional<raster::trainingset::FileInfo> held;
    double seconds = 0.0;
    std::vector<std::int64_t> mined;    // rows each mining round added
};

// train_job: the training set brought up to date, the detector learnt from
// it (fit_detector), its mistakes on the fully labelled images added as
// hard negatives and learnt from again, up to ``settings.mining`` rounds
// (a round that finds none ends them); scored on the test split; the
// second look learnt when asked (fit_namer). ``order``: the project's
// classes, in order (taught_in). ``signature``: training_signature of what
// it learns from, kept in the model. LearnRefused when no class has
// kMinLabels labels in the file, for a negative seed (numpy's words), and
// as fit_focal refuses.
TrainResult train_job(const learn::Trunk& trunk,
                      const view::detection::Facts& facts,
                      const std::vector<std::string>& order,
                      const Settings& settings, const std::string& set_path,
                      const std::string& signature = "",
                      const LearnProgress& progress = {},
                      const LearnStop& stop = {});

// What fit_detector learnt, and from which rows.
struct FitDetector {
    HeadWeights weights;        // the head with its mean and spread
    // {"epochs", "best_epoch", "validation_loss" (5 places), "labels",
    // "hard_negatives"}
    Json report = Json::object();
    Chosen chosen;
    std::vector<float> X;       // the chosen rows' descriptions
};

// Why a training is refused when the train split holds no hard negative:
// the head would never see ground with nothing on it.
inline constexpr std::string_view kNoGroundToLearn =
    "no hard negatives to learn from: no labelled image has ground half a square or more "
    "from its labels - try a smaller square, or label larger images";

// _fit_detector: choose_rows, then fit_focal on their descriptions with
// the background and each class as outputs. LearnRefused(kNothingToLearn)
// when no row is in the train split, LearnRefused(kNoGroundToLearn) when
// none of them is a hard negative.
FitDetector fit_detector(const raster::trainingset::TrainingSet& training_set,
                         const raster::trainingset::Table& table,
                         const std::vector<std::string>& classes,
                         const Settings& settings, NumpyGenerator& rng,
                         const LearnProgress& progress = {},
                         const LearnStop& stop = {});

// mining_tiles: (image, tile) pairs - the scan's tiles (learn::tile_rects)
// of ``images`` taken in a random order (numpy's permutation) until their
// area is ``area`` resampled pixels; each image's together, in its own
// tile order.
struct MiningTile {
    const view::detection::ImageFacts* image = nullptr;
    std::array<int, 4> rect{};
};
std::vector<MiningTile> mining_tiles(
    const std::vector<const view::detection::ImageFacts*>& images,
    NumpyGenerator& rng, double area = kMiningArea);

// A place mine may keep: how sure the detector was of something there,
// where (the resampled picture's pixels, and the image's own), and - once
// kept - its snippet and description, cut from the tile that found it.
struct Mistake {
    double score = 0.0;
    double rx = 0.0;
    double ry = 0.0;
    double x = 0.0;
    double y = 0.0;
    bool cut = false;
    std::vector<std::uint8_t> chip;
    std::vector<float> described;
};

// surest_mistakes: the surest of ``pool``, at most ``most``, none within
// ``reach`` (across and down, in the image's pixels) of a surer one kept;
// equal scores in the pool's order.
std::vector<Mistake> surest_mistakes(std::vector<Mistake> pool, const PerAxis& reach,
                                     size_t most = kMinedPerImage);

// mine: the detector's surest mistakes on the scan tiles of the fully
// labelled images (mining_tiles: ``area`` resampled pixels taken at
// random), added to the file as hard negatives, split like the rest. A
// mistake is a place it is at least kMinedFloor sure of, further than
// kKeepAway of a snippet from every label and from the hard negatives
// already there. Every tile of an image is looked at, and the image keeps
// its kMinedPerImage surest, none within kKeepAway of a surer one
// (surest_mistakes, after each tile: one dropped is not taken back),
// written top to bottom. A mistake's snippet and description are cut from
// the tile that found it, as the scan saw it. An image that cannot be read
// is passed by. Returns how many rows were added. (2026-12-10, Ryan:
// mining always trains on the most confident errors; before, an image
// kept the first it met in tile order, and once full its other tiles were
// not looked at.)
std::int64_t mine(const learn::Trunk& trunk, const HeadWeights& detector,
                  raster::trainingset::TrainingSet& training_set,
                  const view::detection::Facts& facts,
                  const Settings& settings, NumpyGenerator& rng,
                  const LearnProgress& progress = {},
                  const LearnStop& stop = {}, double area = kMiningArea);

// What the second look learns from: _fit_namer up to its fit.
struct NamerInputs {
    // The labels chosen whose views the file holds, in row order, with
    // their classes (0 the first) and splits.
    std::vector<std::int64_t> rows;
    std::vector<std::int64_t> y;
    std::vector<std::int64_t> split;
    // The rows of the train and validate splits, each as ``settings.views``
    // examples (its first views, one after another): kFeatures numbers an
    // example, with its class and split.
    std::vector<float> X;
    std::vector<int> fit_y;
    std::vector<int> fit_split;
    // class_alphas of the train split's classes, no background.
    std::vector<float> alpha;
    // The test split's rows: each view's descriptions (rows x kFeatures),
    // and their classes.
    std::vector<std::vector<float>> test_views;
    std::vector<std::int64_t> test_y;
};

// namer_inputs: up to kNamerPerClass labels of each class (those already
// described first, each kind in a random order); those not yet described
// have their snippets' kViews views described and kept in the file
// (kLookBatch at a time, ``stop`` asked before each batch). Nothing in
// ``rows`` when no chosen label has its views.
NamerInputs namer_inputs(const learn::Trunk& trunk,
                         raster::trainingset::TrainingSet& training_set,
                         const raster::trainingset::Table& table,
                         const std::vector<std::string>& classes,
                         const Settings& settings, NumpyGenerator& rng,
                         const LearnProgress& progress = {},
                         const LearnStop& stop = {});

// What fit_namer learnt (nothing when no chosen label has its views), and
// its scores on the test split (null when it has none).
struct FitNamer {
    std::optional<NamerWeights> namer;
    Json scores = nullptr;
};

// _fit_namer: the second look (namer_inputs), learnt on the train split,
// kept by the validate split, scored on the test split.
FitNamer fit_namer(const learn::Trunk& trunk,
                   raster::trainingset::TrainingSet& training_set,
                   const raster::trainingset::Table& table,
                   const std::vector<std::string>& classes,
                   const Settings& settings, NumpyGenerator& rng,
                   const LearnProgress& progress = {},
                   const LearnStop& stop = {});

// -- scanning ---------------------------------------------------------------------

// scan_sources: the images of ``images`` a run looks at (needs_scan), each
// drawn by its group's Display Settings, and how many it cannot
// (no georeferencing).
struct ScanSources {
    std::vector<view::detection::Source> sources;
    std::int64_t no_ground = 0;
};
ScanSources scan_sources(const Project& project,
                         const std::vector<const ImageEntry*>& images,
                         const SnippetSpec& spec, const Notes& notes);

// name_proposals: each of ``proposals`` (original pixels on the image
// ``resampled`` reads) given the second look's class and how sure it is
// of it: its snippet of ``size`` px cut, its views described and the
// namer's probabilities averaged over them.
void name_proposals(const learn::Trunk& trunk, const NamerWeights& namer,
                    raster::Resampled& resampled,
                    std::vector<Proposal>& proposals, int size);

// _scan_one: the detector's proposals on one image (learn::find_objects
// at ``threshold``), named again by the model's second look when it has
// one. ``progress`` hears (tiles done, tiles).
std::vector<Proposal> scan_one(
    const learn::Trunk& trunk, const DetectorModel& model,
    const view::detection::Source& source, double threshold,
    const LearnStop& stop = {},
    const std::function<void(size_t, size_t)>& progress = {});

struct ScanResult {
    std::vector<Json> records;          // Model Review's (record_of)
    std::vector<std::string> covered;   // paths of the images looked at
    // (image name, why) for each image that could not be read.
    std::vector<std::pair<std::string, std::string>> unreadable;
    bool stopped = false;
    double seconds = 0.0;
    std::map<std::string, std::vector<Json>> by_image;  // path -> records

    // "3 proposals on 1 image; 2 could not be read; stopped early"
    std::string summary() const;
};

// A detector this app can run: its heads take the network's description
// of a place, learn::kTrunkFeatures numbers. std::invalid_argument saying
// why not - one made for other descriptions (another network, an edited
// file) is refused as it is read, not image by image.
void check_runnable(const DetectorModel& model);

// scan_job: every image of ``sources`` scanned, image by image; a stop
// keeps what is done. Progress "Looking at <name>", in hundredths of an
// image.
ScanResult scan_job(const learn::Trunk& trunk,
                    const std::vector<view::detection::Source>& sources,
                    const DetectorModel& model, double threshold,
                    const LearnProgress& progress = {},
                    const LearnStop& stop = {});

}  // namespace geolabeller::detection
