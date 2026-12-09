#pragma once

// Find Objects' training set, as the Python app keeps it
// (app/detection/trainingset.py): the snippet of every label, cut at the
// square's size in metres and resampled to the snippet size, and snippets
// of the ground nobody labelled on fully labelled images - the hard
// negatives - in an HDF5 file that grows as labels are added. A file made
// by either program opens, reads and takes appends in the other.
//
// It is a file in MIC's format (MIC/h5_format.md), so the ML team's trainer
// reads it as it is:
//
//   images         (N, P, P, 3)  uint8, chunks of one row, gzip 4
//   labels         (N,)  uint16  an index into classes
//   gt             (N,)  bool    true for a label's row
//   split          (N,)  uint8   0 train, 1 validate, 2 test
//   removed        (N,)  bool    a row no longer wanted
//   classes        (K,)  text    hard_negative always last
//
// and beside those, aligned to the rows (chunks of kMetaChunk):
//
//   label_ids (int64, -1 for none), kinds (uint8, kLabel...), sources
//   (int32, an index into source_paths / source_marks), xs and ys (float64,
//   the image's own pixels), object_ids (text, "" for none), and features
//   (N, 512) float16 in chunks of kFeatureChunk rows: each row's
//   description as the scan computes one, so a training reads no imagery.
//
// The second look's descriptions of label rows are a table of their own:
// look_rows (int64) and look_features (L, kViews, 512) float16. The images
// read are the sources table: source_paths and source_marks (text, chunks
// of 256), a path read with other display settings being a new entry.
//
// The file's attributes: geolabeller_training (the format, kFormat),
// metres, pixels, height, width, channels, trunk (kNetwork, written again
// with every append), rows, looks, sources_count and created.
//
// Rows are only ever added. A row's count is written last, so an update
// cut short leaves the file as it was: the rows, looks and sources past
// the counts are dropped when it is next opened.
//
// Every call into HDF5 is made under the library's one lock
// (h5_library.h): a training set may be used on a worker thread while
// another thread exports.

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace geolabeller {
class NumpyGenerator;
}

namespace geolabeller::raster::trainingset {

inline constexpr int kFormat = 1;
// The attribute that says a file is one (its value the format).
inline constexpr const char* kMark = "geolabeller_training";
// MIC's class, always last.
inline constexpr const char* kHardNegative = "hard_negative";

// What kind of row: a label's snippet, or one of the three kinds of hard
// negative (ground nobody labelled, a proposal the user set aside, a
// detector's mistake).
inline constexpr int kLabel = 0;
inline constexpr int kBackground = 1;
inline constexpr int kIgnored = 2;
inline constexpr int kMistake = 3;
// KIND_NAMES: "label", "background", "ignored", "mistake"; "" for another.
std::string kind_name(int kind);

inline constexpr int kTrain = 0;
inline constexpr int kValidate = 1;
inline constexpr int kTest = 2;
inline constexpr std::array<const char*, 3> kSplitNames = {"train", "validate",
                                                           "test"};

inline constexpr int kFeatures = 512;
inline constexpr int kViews = 8;           // the second look's, all kept
inline constexpr int kMetaChunk = 4096;
inline constexpr int kFeatureChunk = 256;
inline constexpr int kSourceChunk = 256;
inline constexpr int kLookChunk = 64;
inline constexpr int kImageGzip = 4;
// The network the rows' descriptions came from: the Python app's
// features.NETWORK (ResNet18 on ImageNet, its weights at half precision).
// An image's rows are cut again when it changes.
inline constexpr const char* kNetwork = "resnet18-imagenet-fp16";

// What the Python app raises as ValueError: the base of the refusals.
class TrainingSetError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// The file holds something else (an HDF5 export, say).
class NotATrainingSet : public TrainingSetError {
public:
    using TrainingSetError::TrainingSetError;
};

// The file holds snippets of another square or snippet size: "it holds 24
// m snippets at 100 px".
class OtherSize : public TrainingSetError {
public:
    OtherSize(double metres, std::int64_t pixels);
    double metres() const { return metres_; }
    std::int64_t pixels() const { return pixels_; }

private:
    double metres_;
    std::int64_t pixels_;
};

// FileNotFoundError: no file where one was to be opened, not made. what()
// is the path, as Python's str(path) spells it.
class TrainingSetMissing : public TrainingSetError {
public:
    using TrainingSetError::TrainingSetError;
};

// OSError, KeyError: HDF5 could not open, read or write the file, or a
// dataset or attribute is missing. what() is h5py's message.
class TrainingSetFileError : public TrainingSetError {
public:
    using TrainingSetError::TrainingSetError;
};

// The training set beside a project for a square and snippet size (unless
// the user chose another file): one a size, so a change of the square
// starts another and going back finds the first again.
// "C:\p\survey.training-24m-100px.h5" for "C:/p/survey.geolabel", 24, 100:
// Python's Path.with_name, its separators the system's.
std::string default_path(const std::string& project_path, double metres,
                         int pixels);

// A row to add: where it is cut, what it is.
struct NewRow {
    std::string path;
    double x = 0.0;                 // the image's own pixels
    double y = 0.0;
    std::string class_name;         // kHardNegative for every kind but kLabel
    int kind = kLabel;
    int split = kTrain;
    std::int64_t label_id = -1;
    std::string object_id;
};

// Every row's facts (no pixels, no descriptions).
struct Table {
    std::vector<std::string> classes;
    std::vector<std::uint16_t> labels;
    std::vector<bool> gt;
    std::vector<std::uint8_t> split;
    std::vector<bool> removed;
    std::vector<std::int64_t> label_ids;
    std::vector<std::uint8_t> kinds;
    std::vector<std::int32_t> sources;
    std::vector<double> xs;
    std::vector<double> ys;
    std::vector<std::string> object_ids;
    std::vector<std::string> source_paths;
    std::vector<std::string> source_marks;
    // The rows the second look has described, in the order added.
    std::vector<std::int64_t> looked;

    size_t size() const { return labels.size(); }
    // Each row's class name (std::out_of_range for an index past classes).
    std::vector<std::string> class_names() const;
    // Not removed.
    std::vector<bool> active() const;
};

// [start, stop): the rows an append added.
struct RowRange {
    std::int64_t start = 0;
    std::int64_t stop = 0;
    std::int64_t size() const { return stop - start; }
};

// An open training set. Opening makes one where there is none (or the file
// is empty) when ``create``; else TrainingSetMissing. Throws
// NotATrainingSet for a folder or another kind of file - an HDF5 export,
// one from a newer format - and OtherSize for one of another square or
// snippet size (``metres`` nullopt: any size). An open file has its rows,
// looks and sources past the committed counts dropped. Closed when it goes
// (or by close()); a closed set throws std::logic_error when used.
class TrainingSet {
public:
    TrainingSet(const std::string& path, std::optional<double> metres,
                int pixels, bool create = true);
    ~TrainingSet();
    TrainingSet(TrainingSet&&) noexcept;
    TrainingSet& operator=(TrainingSet&&) noexcept;
    TrainingSet(const TrainingSet&) = delete;
    TrainingSet& operator=(const TrainingSet&) = delete;

    void close();
    const std::string& path() const;
    // The file's own square and snippet size.
    double metres() const;
    int pixels() const;

    // -- reading ----------------------------------------------------------

    // The rows committed (attrs["rows"]).
    std::int64_t size() const;
    std::vector<std::string> classes() const;
    Table table() const;
    // (rows.size(), kFeatures) floats, row after row, in the order given
    // (a row may come more than once). std::out_of_range for a row the
    // file does not hold.
    std::vector<float> features(const std::vector<std::int64_t>& rows) const;
    // (rows.size(), pixels, pixels, 3) bytes, likewise.
    std::vector<std::uint8_t> images(
        const std::vector<std::int64_t>& rows) const;
    // row -> (kViews, kFeatures) floats, for those of ``rows`` the second
    // look described (the latest description of a row described twice).
    std::map<std::int64_t, std::vector<float>> looks(
        const std::vector<std::int64_t>& rows) const;

    // -- writing ----------------------------------------------------------

    // The class list with ``names`` in it, before hard_negative (MIC:
    // always last); the hard negatives' rows follow it to its new index.
    // "" and hard_negative are not added. TrainingSetError when the file
    // has no hard_negative class.
    std::vector<std::string> ensure_classes(
        const std::vector<std::string>& names);
    // The index of ``path`` in the source table, read with display
    // ``mark``: a new entry when the path is new or its mark changed.
    std::int64_t source_index(const std::string& path,
                              const std::string& mark);
    // Adds ``rows`` with their snippets ((rows, pixels, pixels, 3) bytes)
    // and descriptions ((rows, kFeatures) floats, stored at half
    // precision as numpy rounds them); ``marks`` gives each path's display
    // fingerprint ("" for a path it does not name). The row count is
    // written last. Returns the rows' indices. std::invalid_argument for
    // pixels or descriptions of another size, TrainingSetError for a row
    // whose class is "" or whose numbers its column cannot hold.
    RowRange append(const std::vector<NewRow>& rows,
                    const std::vector<std::uint8_t>& images,
                    const std::vector<float>& features,
                    const std::map<std::string, std::string>& marks);
    // The second look's descriptions ((rows, kViews, kFeatures) floats) of
    // ``rows``.
    void add_looks(const std::vector<std::int64_t>& rows,
                   const std::vector<float>& looks);
    void set_removed(const std::vector<std::int64_t>& rows);
    // Each of ``rows`` given the split of the same place in ``values``
    // (pairs past the shorter list ignored; a row given two, the larger).
    void set_splits(const std::vector<std::int64_t>& rows,
                    const std::vector<int>& values);

private:
    struct Impl;
    // The open file's state; std::logic_error when it is closed.
    Impl& open() const;
    std::unique_ptr<Impl> impl_;
};

// What describe_file says a training set holds.
struct FileInfo {
    double metres = 0.0;
    std::int64_t pixels = 0;
    std::int64_t rows = 0;
    std::int64_t active = 0;
    // The rows not removed of each class but hard_negative, in the file's
    // class order.
    std::vector<std::pair<std::string, std::int64_t>> labels;
    std::int64_t background = 0;
    std::int64_t ignored = 0;
    std::int64_t mistakes = 0;
    std::array<std::int64_t, 3> split{};
    std::uintmax_t bytes = 0;
};

// What a training set holds, without opening it for writing: nullopt when
// it is missing, empty, not HDF5, not one, or a part of it cannot be read.
// (TrainingSetError when it is one with no hard_negative class: the
// Python app's ValueError.)
std::optional<FileInfo> describe_file(const std::string& path);

// -- splitting --------------------------------------------------------------

// class -> [train, validate, test] row counts.
using SplitCounts = std::map<std::string, std::array<std::int64_t, 3>>;
// linked object -> the split its rows are in.
using ObjectSplits = std::map<std::string, int>;

// A split for each new row, at random but keeping every class near
// ``shares`` (train, validate, test fractions, normalised): the rows in a
// random order, each to the split furthest below its share of the class
// (a tie drawn at random). A row of a linked object goes where the
// object's other views are (``object_splits``; "" is no object), so no
// object is in two. A new object's split is chosen when the first of its
// views comes up, and all its views are counted then, so the choices after
// see them. ``existing_counts``: the rows already there (removed ones left
// out). Draws from ``rng`` as numpy's Generator does (permutation, then a
// choice for each row or new object), so a seed gives the Python app's
// splits.
std::vector<int> assign_splits(const std::vector<std::string>& new_classes,
                               const std::vector<std::string>& new_objects,
                               const SplitCounts& existing_counts,
                               const ObjectSplits& object_splits,
                               const std::array<double, 3>& shares,
                               NumpyGenerator& rng);

// class -> [train, validate, test] of the rows not removed.
SplitCounts split_counts(const Table& table);

// linked object -> the split of its first row not removed.
ObjectSplits object_splits(const Table& table);

}  // namespace geolabeller::raster::trainingset
