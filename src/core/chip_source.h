#pragma once

// What the learning reads its chips through, and how its long work talks
// back: progress as (text, done, total), a stop asked for between pieces
// of work, and the two ways a piece of work ends early.
//
// The chips themselves come from raster::ChipStore (the imagery, cached on
// disk) in the app, and from stand-ins in the tests; the learner (learn/)
// only sees this interface.

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace geolabeller {

// A chip's place: the image's path (the project's key for it) and the
// centre in the image's pixels.
struct ChipPlace {
    std::string image_path;
    double pixel_x = 0.0;
    double pixel_y = 0.0;
};

// A chip at the size the model sees it: kChipStorePx rows of as many
// pixels, red, green, blue each - learn::kChipBytes bytes.
using ChipBytes = std::vector<std::uint8_t>;
inline constexpr int kChipStorePx = 64;

// (text, done, total): what is being done, and how far along; total 0 =
// not known.
using LearnProgress = std::function<void(const std::string& text,
                                         std::int64_t done,
                                         std::int64_t total)>;
// Asked between pieces of work: true = stop now.
using LearnStop = std::function<bool()>;

// The work was stopped at the user's word (Python's Cancelled).
class LearnCancelled : public std::runtime_error {
public:
    LearnCancelled() : std::runtime_error("Stopped.") {}
};

// There is too little to learn from; what() says what is missing, word
// for word as the Python app says it (its ValueError).
class LearnRefused : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// int(round(value)): the nearest whole number, a half going to the even
// one, as Python rounds. How a place becomes a key: two centres that round
// alike are the same chip.
std::int64_t python_round_int(double value);

class ChipSource {
public:
    virtual ~ChipSource() = default;
    // Pixels for the places, in order; nullopt where a chip cannot be
    // read (its image missing, every pixel no data). ``chip_size`` is the
    // square of the image read around each centre before it is scaled to
    // kChipStorePx. Throws LearnCancelled when ``stop`` says so.
    virtual std::vector<std::optional<ChipBytes>> fetch(
        const std::vector<ChipPlace>& places, int chip_size,
        const LearnProgress& progress, const LearnStop& stop) = 0;
};

}  // namespace geolabeller
