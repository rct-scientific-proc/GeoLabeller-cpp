#pragma once

// Chips saved small, so training and suggesting read them, not the
// imagery. The C++ counterpart of the Python app's
// app/model_review/snippet_store.py, with a file format and a folder of
// its own (the Python app's .npz files are not read or written).
//
// Each chip the model sees - the label snippet's read at the chip size,
// scaled to kChipStorePx by Pillow's box filter, as the Python app scales
// it - is kept on disk, one file per image, chip size and display setting,
// keyed by the chip's rounded centre. A fetch reads what is there, reads
// the rest from the imagery with each file opened once, across a few
// threads, and saves it for next time.
//
// What makes two chips the same is the Python app's rule: the image (its
// path as os.path.normcase(os.path.abspath()) spells it), the chip size,
// the size the model sees, the image's Display Settings and the pixel
// rule, hashed into the file's name exactly as the Python app hashes them;
// and within a file, the centre rounded half to even.
//
// The file: "GLCHIPS1", then the chip size the model sees and the count
// (32-bit, little end first), then the centres (x, y as 32-bit signed
// pairs, sorted), then every chip's bytes in that order. A file that does
// not read as one is read past, as an empty one.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "core/chip_source.h"
#include "core/display_settings.h"
#include "raster/snippet_loader.h"
#include "raster/snippet_read.h"

namespace geolabeller::raster {

// snippet_store.PIXEL_RULE: raised in any release that changes the pixels
// a read of an unchanged file gives, so the chips saved before are misses.
inline constexpr int kChipStorePixelRule = 2;
// Images read at once (WORKERS), and chips read between looks at Stop
// (CHUNK).
inline constexpr int kChipStoreWorkers = 4;
inline constexpr size_t kChipStoreChunk = 200;

// <temp>/GeoLabeller/chips-cpp: beside the Python app's "snippets" folder,
// not in it.
std::filesystem::path default_chip_store_root();

// Pillow's Image.resize((px, px), Image.BOX) of a picture, byte for byte:
// each output pixel the mean of the input pixels its box covers, worked in
// Pillow's fixed point. Returned as it is when already px by px.
RgbImage resize_box(const RgbImage& picture, int px);

// The Display Settings an image is drawn with. Called on the thread that
// calls fetch(), once per image a fetch touches.
using DisplayLookup =
    std::function<DisplaySettings(const std::string& image_path)>;

class ChipStore : public ChipSource {
public:
    // ``reader`` reads many chips of one image (read_label_snippets, the
    // default; the tests count its calls).
    explicit ChipStore(std::filesystem::path root = default_chip_store_root(),
                       DisplayLookup display = {},
                       SnippetBatchReader reader = {});

    const std::filesystem::path& root() const { return root_; }
    void set_display_lookup(DisplayLookup display);

    // The file for this image at this chip size, as it is drawn now.
    std::filesystem::path file_for(const std::string& image_path,
                                   int chip_size) const;
    // The name file_for gives, for given settings.
    static std::string file_name(const std::string& image_path,
                                 int chip_size,
                                 const DisplaySettings& settings);

    // Pixels for the places, in order, nullopt where a chip cannot be read:
    // from the store where saved, else from the imagery, each image's file
    // opened once, and saved (unless ``save`` is false). Progress may come
    // from the reading threads, one call at a time. Throws LearnCancelled
    // when ``stop`` says so between chunks; what an image had read by then
    // is not saved.
    std::vector<std::optional<ChipBytes>> fetch(
        const std::vector<ChipPlace>& places, int chip_size,
        const LearnProgress& progress, const LearnStop& stop) override;
    std::vector<std::optional<ChipBytes>> fetch(
        const std::vector<ChipPlace>& places, int chip_size,
        const LearnProgress& progress, const LearnStop& stop, bool save);

    // The store's files, sorted (a writer's half-written files left out).
    std::vector<std::filesystem::path> files() const;
    std::uint64_t size_bytes() const;
    // Chips saved, over every file.
    std::int64_t count() const;
    // Delete every saved file; how many there were.
    int clear();
    // "1,234 snippets saved, 3.1 MB, in <root>." or "No snippets saved yet
    // (<root>)."
    std::string describe() const;

    // How many chips were read from the imagery, over the store's life:
    // for the tests, which check that a second fetch reads nothing.
    std::int64_t chips_read() const;

private:
    std::filesystem::path root_;
    DisplayLookup display_;
    SnippetBatchReader reader_;
    mutable std::mutex lock_;
    std::int64_t read_ = 0;
};

// What a store file holds, by centre; empty for a file that is not there
// or does not read.
struct StoredChips {
    std::vector<std::pair<std::int32_t, std::int32_t>> centres;
    std::vector<ChipBytes> chips;
};
StoredChips read_chip_file(const std::filesystem::path& file);

}  // namespace geolabeller::raster
