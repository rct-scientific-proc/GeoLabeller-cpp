#pragma once

// ResNet18 without its pooling and last layer: a picture of any size (a
// whole number of 32 px cells each way) in, 512 numbers for each 32 x 32
// cell of it out. Find Objects describes places with it (the Python app's
// app/detection/features.py), and Model Review's chip features are its
// cells of a 64 px chip averaged (backbone.h).
//
// The network runs in ONNX Runtime from models/resnet18_trunk.onnx beside
// the executable. models/make_resnet18_trunk.py made that file from the
// Python app's own trunk (features.load_trunk), whose weights are
// ImageNet's rounded to half precision; ONNX Runtime widens them when it
// loads the file and runs the network in 32 bits, so the two apps
// describe a place alike.
//
// Its name, kNetwork (core/network.h), goes with what it describes: the
// training set names it, and so does each image's mark, so a row
// described by another network is cut again.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/network.h"

namespace geolabeller::learn {

// Pixels a side of one cell of the trunk's output (features.CELL).
inline constexpr int kCellPx = 32;
// Numbers the trunk gives for one cell (features.FEATURES).
inline constexpr int kTrunkFeatures = 512;
// feature_map's tiles and the picture round each (feature_map's defaults).
inline constexpr int kMapTile = 2048;
inline constexpr int kMapMargin = 128;

// <exe folder>/models/resnet18_trunk.onnx.
std::filesystem::path default_model_path();

// ONNX Runtime's version, "1.32.0".
std::string runtime_version();

// Cells of a picture: rows x columns of kTrunkFeatures numbers, a row of
// cells after another (Python's (h, w, 512) array).
struct Cells {
    int rows = 0;
    int columns = 0;
    std::vector<float> values;      // rows * columns * kTrunkFeatures

    const float* at(int row, int column) const {
        return values.data() +
               (static_cast<size_t>(row) * columns + column) * kTrunkFeatures;
    }
};

class Trunk {
public:
    // Null, and why in ``error``, when the file cannot be loaded or is not
    // a network that takes pictures and gives kTrunkFeatures a cell.
    static std::shared_ptr<const Trunk> load(
        const std::filesystem::path& model, std::string* error = nullptr);
    ~Trunk();
    Trunk(const Trunk&) = delete;
    Trunk& operator=(const Trunk&) = delete;

    // The network on ``count`` pictures made ready (three planes each,
    // red, green, blue, normalised by the caller), ``height`` x ``width``
    // pixels, any size (as PyTorch runs it on a 100 px snippet). Gives
    // count x 512 x ceil(height / 32) x ceil(width / 32), as ONNX lays
    // them out. Safe from several threads at once. Throws
    // std::invalid_argument on an empty picture, std::runtime_error when
    // the network fails.
    std::vector<float> run(const float* pictures, size_t count, int height,
                           int width) const;

    // The cells of one picture of red, green, blue bytes (rows top to
    // bottom), ``width`` x ``height`` pixels, both whole numbers of cells:
    // normalised as feature_map normalises, (byte - mean x 255) / (std x
    // 255) in 32 bits, and run.
    Cells cells(const std::uint8_t* rgb, int width, int height) const;

private:
    struct Impl;
    explicit Trunk(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// The picture made ready as features.feature_map makes it: three planes,
// each (byte - mean x 255) / (std x 255), mean and spread ImageNet's taken
// as 32-bit numbers and multiplied in 32 bits, as numpy does. ``out``
// holds 3 * width * height.
void normalise_picture(const std::uint8_t* rgb, int width, int height,
                       float* out);

// features.feature_map: the cells of a picture of any size, ceil(height /
// 32) rows by ceil(width / 32) columns. The bottom and right are mirrored
// out to a whole cell (numpy's "symmetric"); the picture is worked in
// tiles of ``tile`` px with ``margin`` px of the picture round each, so a
// large picture fits in memory and a tile's edge is not taken for the
// picture's.
Cells feature_map(const Trunk& trunk, const std::uint8_t* rgb, int width,
                  int height, int tile = kMapTile, int margin = kMapMargin);

}  // namespace geolabeller::learn
