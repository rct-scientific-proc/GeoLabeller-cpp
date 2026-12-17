#pragma once

// The HDF5 file an export writes, as the Python app's H5DatasetWriter
// writes it through h5py: the same datasets, the same on-disk types, the
// same chunks, filters, fill values and attributes, so the ML team's
// trainer (MIC) and the Python app read a file written here as their own,
// and either program appends to the other's.
//
// The datasets, all aligned by row (sample i is images[i], of class
// classes[labels[i]]):
//
//   images         (N, H, W, C)  uint8, float32 or float16 (h5py's half
//                                type); chunks of ``chunk`` samples, and
//                                the compression asked for
//   labels         (N,)  uint16  an index into classes
//   gt             (N,)  bool    true for an example, false for a hard
//                                negative (h5py's bool: an 8-bit enum)
//   split          (N,)  uint8   0 train, 1 validate, 2 test
//   classes        (K,)  text    the class names, hard_negative last
//
// and, each made only once a row has something to say in it (so a run
// with nothing to say writes none, and files written before they existed
// still take appends), rows before then reading as unset:
//
//   locations, object_ids                       text
//   confidence                                  uint8, 0 unset
//   orientation_px_rad, orientation_deg         float32, NaN unset
//   orientation_derived                         bool
//   nodata_filled                               uint32
//   mask_pixels (M, H, W) uint8, mask_sample (M,) int64, mask_names (M,)
//                                               the painted masks, each
//                                               belonging to one row
//
// Every dataset but classes is resizable and grown as rows come, so an
// export of any size streams to disk, and a later export appends. Any
// other tool's one-per-row numeric column (the trainer's ``removed``) is
// kept in step on append: grown with zeros - one written with a limited
// length made again unlimited, everything else of it kept.
//
// HDF5 here is built without its thread-safety: every call into it from
// this file is made under one lock, so two threads may each hold a writer
// (or read a file's settings) at once.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/masks.h"

namespace geolabeller::raster {

// Samples per chunk of images: one, so a training run's shuffled reads
// fetch (and decompress) one sample each.
inline constexpr int kDefaultChunk = 1;
// Rows buffered before a write - and bytes, as a row's cost depends on the
// snippet size (512 rows of 1024 px RGB is 1.5 GiB). Whichever comes
// first.
inline constexpr size_t kFlushBatch = 512;
inline constexpr size_t kFlushBytes = 64 * 1024 * 1024;
// Chunk of the one-per-row columns.
inline constexpr int kMetaChunk = 4096;
// Label rows read at a time when an existing file's classes are re-indexed.
inline constexpr std::int64_t kScanBlock = std::int64_t{1} << 20;

// An export's file could not be opened, created or appended to; what() is
// what the Python app says.
class H5ExportError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// What an existing file was written with, for the dialog to offer the same
// again (Python's read_settings).
struct H5Settings {
    int height = 0;
    int width = 0;
    int channels = 0;
    int chunk = kDefaultChunk;
    // "gzip", "lzf", "szip", or "" for none.
    std::string compression;
    // numpy's name of the images' type: "uint8", "float32", "float16"...
    std::string pixel_dtype;
    std::optional<double> overlap;
    std::optional<bool> split_negatives;
    std::optional<std::vector<double>> negative_ratio;
    std::optional<std::int64_t> positive_offset;
    // Why the file cannot take an append (kFixedSizeRefusal), "" when it
    // can.
    std::string refusal;
    // False when there is no dataset at all and ``refusal`` is all there
    // is to say (Python's {"refusal": ...} alone): a folder, or an HDF5
    // file holding other data and no images.
    bool dataset = true;
};

// nullopt for no path, a missing or empty file, a file that is not HDF5,
// one whose images are not a four-dimensional dataset, or one whose
// recorded settings cannot be read as numbers. A path no export can write
// to - a folder, or an HDF5 file of other data and no images - gives the
// refusal alone (``dataset`` false), in the writer's words.
std::optional<H5Settings> read_settings(const std::string& path);

// What the dialog says under an output path read_settings gave nothing
// for: kEmptyFileNote for a file of no bytes, kAppendNote for any other
// file, "" for no file.
std::string existing_file_note(const std::string& path);

// Why the open file ``path`` cannot take an append - kFixedSizeRefusal -
// or "": a dataset the writer grows that was written at a fixed size
// (the trainer's optimize_h5.py rewrites files so).
std::string fixed_size_refusal(const std::string& path);

// A sample's heading: the drawn vector's angle in stored pixels, the
// true-north heading, and whether it was carried from a linked label.
struct H5Orientation {
    std::optional<double> px_rad;
    std::optional<double> deg;
    bool derived = false;
};

class H5DatasetWriter {
public:
    // What a new file is made with (chunk, compression, pixel type), and
    // what is recorded on it for the next export to offer (the rest, each
    // left as it was when not given).
    struct Storage {
        int chunk = kDefaultChunk;
        std::string compression;            // "", "gzip" or "lzf"
        std::optional<double> overlap;
        std::optional<bool> split_negatives;
        std::optional<std::vector<double>> negative_ratio;
        std::optional<std::int64_t> positive_offset;
        std::string pixel_dtype = "uint8";
    };

    // Opens ``path`` to append to, or makes it (a file of no bytes is
    // made anew). ``classes`` is the whole ordered list, hard_negative
    // last. Appending, the file's snippet size, channels and pixel type
    // must be these; a class list that has gained or moved classes since
    // is taken on, the file's labels re-indexed by name (added_classes /
    // dropped_classes say what changed), and the mask table, when it is
    // made, takes the images' chunks and compression rather than
    // ``storage``'s. Throws H5ExportError, with the Python app's words,
    // when the file cannot be used - a folder, a dataset of another size
    // or pixel type, a fixed-size or misaligned one, one holding other
    // data and no images, one with rows of a class the list no longer has
    // - and a file refused is left exactly as it was found: every check is
    // made before anything is written.
    H5DatasetWriter(const std::string& path, int height, int width,
                    int channels, std::vector<std::string> classes,
                    const Storage& storage);
    // The same, with Storage as it is by default.
    H5DatasetWriter(const std::string& path, int height, int width,
                    int channels, std::vector<std::string> classes);
    // Closes the file without writing what is still buffered: close()
    // writes it.
    ~H5DatasetWriter();
    H5DatasetWriter(const H5DatasetWriter&) = delete;
    H5DatasetWriter& operator=(const H5DatasetWriter&) = delete;

    // The bytes one sample's pixels take: height * width * channels of
    // the pixel type, little-endian (a float16 as its 16 bits).
    size_t sample_bytes() const;

    // Buffers one sample, writing a batch when one has gathered; the row
    // it will have in the file, for its masks. ``confidence`` outside 1-5
    // is written as 0 (unrated); ``orientation`` null for none.
    std::int64_t add(const std::vector<std::uint8_t>& pixels, int label_index,
                     bool gt, int split, const std::string& location = {},
                     const std::string& object_id = {}, int confidence = 0,
                     const H5Orientation* orientation = nullptr,
                     std::int64_t nodata_filled = 0);

    // Buffers one named binary mask (height x width) of row
    // ``sample_row``.
    void add_mask(std::int64_t sample_row, const std::string& name,
                  const Bitmap& mask);

    // Where the file stands, for rollback(): the rows and mask rows added
    // so far, buffered or written, and which of the columns made on
    // demand exist or are owed to rows added already (a column the next
    // write makes for rows buffered before the mark holds their values).
    struct Mark {
        std::int64_t rows = 0;
        std::int64_t masks = 0;
        std::vector<bool> texts;        // by string column
        std::vector<bool> groups;       // by numeric group
        bool mask_table = false;
    };
    Mark mark() const;
    // Takes back every row and mask added since ``mark``: what is still
    // buffered dropped, what was written cut off again, and a column or
    // the mask table made since for the rows taken back deleted - the
    // file as if they had never been offered. The export calls it for an
    // image that fails part way (3.0.0: its rows stayed in the file).
    void rollback(const Mark& mark);

    // Writes what is buffered and closes the file: the number of rows the
    // file holds. The file is closed even when the write fails.
    std::int64_t close();

    const std::vector<std::string>& added_classes() const;
    const std::vector<std::string>& dropped_classes() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A float as numpy's astype(float16) makes it: the nearest half, ties to
// the even one, too large for a half to infinity.
std::uint16_t half_bits(float value);

}  // namespace geolabeller::raster
