#include "core/masks.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

#include "core/mask_shift.h"

namespace geolabeller {

namespace {

constexpr std::int64_t kIntMax = std::numeric_limits<int>::max();
constexpr std::int64_t kInt64Max = std::numeric_limits<std::int64_t>::max();

size_t cell(int x, int y, int width) {
    return static_cast<size_t>(y) * static_cast<size_t>(width) +
           static_cast<size_t>(x);
}

void require_same_size(const Bitmap& mask, int width, int height,
                       const char* what) {
    if (mask.width != width || mask.height != height) {
        throw std::invalid_argument(std::string(what) +
                                    " is not the size of the window");
    }
}

void require_window(const DisplayPixels& pixels) {
    if (pixels.width < 0 || pixels.height < 0 || pixels.channels < 1 ||
        (pixels.data == nullptr && pixels.width > 0 && pixels.height > 0)) {
        throw std::invalid_argument(
            "display pixels need a size, one channel or more, and bytes");
    }
}

// Python's a // b: towards minus infinity.
std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    const std::int64_t quotient = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? quotient - 1 : quotient;
}

// Whether the runs are none of them negative and add up to ``total``
// exactly: the two ways an RLE can lie.
bool runs_cover(const std::vector<std::int64_t>& runs, std::int64_t total) {
    std::int64_t covered = 0;
    for (const std::int64_t run : runs) {
        if (run < 0) return false;
        if (run > kInt64Max - covered) return false;   // past any window
        covered += run;
    }
    return covered == total;
}

// An entry read and checked, without the box: what every reader of a
// stored mask starts from (the Python app's _validated_runs and the head
// of _entry_row_spans).
std::optional<PreparedEntry> read_entry(const Json& entry) {
    if (!entry.is_object()) return std::nullopt;
    const auto width = entry_window_number(entry, "width");
    const auto height = entry_window_number(entry, "height");
    const auto x0 = entry_window_number(entry, "x0");
    const auto y0 = entry_window_number(entry, "y0");
    if (!width || !height || !x0 || !y0) return std::nullopt;
    auto runs = entry_runs(entry);
    if (!runs || !runs_cover(*runs, *width * *height)) return std::nullopt;
    PreparedEntry out;
    out.x0 = *x0;
    out.y0 = *y0;
    out.width = *width;
    out.height = *height;
    out.runs = std::move(*runs);
    return out;
}

// The 1s of an entry as spans (row, first column, one past the last), in
// image coordinates and in the order the runs give them - raster order
// for any entry of a sensible size. ``visit`` returns false to stop.
template <class Visit>
void for_each_span(const PreparedEntry& entry, Visit&& visit) {
    const std::int64_t width = entry.width;
    std::int64_t position = 0;
    bool ones = false;
    for (const std::int64_t run : entry.runs) {
        if (ones && run != 0) {
            const std::int64_t start = position;
            const std::int64_t end = position + run;
            const std::int64_t first_row = floor_div(start, width);
            const std::int64_t last_row = floor_div(end - 1, width);
            for (std::int64_t row = first_row; row <= last_row; ++row) {
                const std::int64_t c0 =
                    row == first_row ? start - row * width : 0;
                const std::int64_t c1 =
                    row == last_row ? end - row * width : width;
                if (!visit(entry.y0 + row, entry.x0 + c0, entry.x0 + c1)) {
                    return;
                }
            }
        }
        position += run;
        ones = !ones;
    }
}

// The 1s of a window painted at (x0, y0) as spans in image coordinates,
// in raster order.
template <class Visit>
void for_each_window_span(const Bitmap& mask, std::int64_t x0,
                          std::int64_t y0, Visit&& visit) {
    for (int row = 0; row < mask.height; ++row) {
        const std::uint8_t* line = mask.bits.data() + cell(0, row, mask.width);
        int column = 0;
        while (column < mask.width) {
            if (line[column] == 0) {
                ++column;
                continue;
            }
            const int start = column;
            while (column < mask.width && line[column] != 0) ++column;
            visit(y0 + row, x0 + start, x0 + column);
        }
    }
}

// The entry cut to the window: what entry_in_window does after its
// checks.
Bitmap walk_into_window(const PreparedEntry& entry, std::int64_t x0,
                        std::int64_t y0, int width, int height) {
    Bitmap out(width, height);
    const std::int64_t wy1 = y0 + height;
    const std::int64_t wx1 = x0 + width;
    for_each_span(entry, [&](std::int64_t row, std::int64_t c0,
                             std::int64_t c1) {
        if (row >= wy1) return false;       // spans arrive in raster order
        if (row < y0) return true;
        const std::int64_t from = std::max(c0, x0);
        const std::int64_t to = std::min(c1, wx1);
        if (to > from) {
            std::uint8_t* line =
                out.bits.data() + static_cast<size_t>(row - y0) *
                                      static_cast<size_t>(width);
            std::fill(line + (from - x0), line + (to - x0), std::uint8_t{1});
        }
        return true;
    });
    return out;
}

// A scanline fill from pixel (x, y): every pixel ``open`` allows that can
// be reached through such pixels, up, down, left and right (and corner to
// corner with ``diagonal``), is handed to ``take``. ``open`` must turn
// false for a pixel once it is taken.
template <class Open, class Take>
void scan_fill(int x, int y, int width, int height, bool diagonal,
               Open&& open, Take&& take,
               std::vector<std::pair<int, int>>& stack) {
    stack.clear();
    stack.emplace_back(x, y);
    while (!stack.empty()) {
        const auto [px, py] = stack.back();
        stack.pop_back();
        if (!open(px, py)) continue;
        int left = px;
        while (left > 0 && open(left - 1, py)) --left;
        int right = px;
        while (right + 1 < width && open(right + 1, py)) ++right;
        for (int i = left; i <= right; ++i) take(i, py);
        const int from = diagonal ? std::max(0, left - 1) : left;
        const int to = diagonal ? std::min(width - 1, right + 1) : right;
        for (const int ny : {py - 1, py + 1}) {
            if (ny < 0 || ny >= height) continue;
            int i = from;
            while (i <= to) {
                if (open(i, ny)) {
                    stack.emplace_back(i, ny);
                    while (i <= to && open(i, ny)) ++i;
                } else {
                    ++i;
                }
            }
        }
    }
}

// numpy's pairwise summation (the inner loop of np.add.reduce on float64,
// numpy/_core/src/umath/loops_utils.h.src): blocks of fewer than 8 summed
// in turn from -0.0, blocks of up to 128 in eight running sums joined as a
// tree, larger ones halved at a multiple of 8. The order is the point:
// the same order gives the same bits.
double pairwise_sum(const double* a, size_t n) {
    if (n < 8) {
        double sum = -0.0;
        for (size_t i = 0; i < n; ++i) sum += a[i];
        return sum;
    }
    if (n <= 128) {
        double r[8];
        for (size_t k = 0; k < 8; ++k) r[k] = a[k];
        size_t i = 8;
        for (; i < n - (n % 8); i += 8) {
            for (size_t k = 0; k < 8; ++k) r[k] += a[i + k];
        }
        double sum = ((r[0] + r[1]) + (r[2] + r[3])) +
                     ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) sum += a[i];
        return sum;
    }
    size_t half = n / 2;
    half -= half % 8;
    return pairwise_sum(a, half) + pairwise_sum(a + half, n - half);
}

// What .sum() of a contiguous float64 row gives: the reduction starts
// from 0.0 and adds the pairwise sum of the lot.
double numpy_sum(const std::vector<double>& values) {
    return 0.0 + pairwise_sum(values.data(), values.size());
}

// What .sum(axis=1) gives for a row of a (bands, n) array laid out band
// fastest: numpy's inner loop then runs across the bands, so each band's
// values are added to 0.0 one after another, in order.
double sequential_sum(const std::vector<double>& values) {
    double sum = 0.0;
    for (const double value : values) sum += value;
    return sum;
}

bool is_valid(double value, const std::optional<double>& nodata) {
    // NaN equals no sentinel, so a NaN nodata needs no test of its own.
    return std::isfinite(value) && !(nodata && value == *nodata);
}

// One of the previous window's numbers in merged_entry's form without an
// image size, which Python reads as it is: a whole number or true / false.
std::optional<std::int64_t> legacy_number(const Json& entry, const char* key) {
    const auto found = entry.find(key);
    if (found == entry.end()) return std::nullopt;
    std::int64_t value = 0;
    if (found->is_boolean()) {
        value = found->get<bool>() ? 1 : 0;
    } else if (found->is_number_unsigned()) {
        const auto n = found->get<std::uint64_t>();
        if (n > static_cast<std::uint64_t>(kIntMax)) return std::nullopt;
        value = static_cast<std::int64_t>(n);
    } else if (found->is_number_integer()) {
        value = found->get<std::int64_t>();
    } else {
        return std::nullopt;
    }
    if (value < std::numeric_limits<int>::min() || value > kIntMax) {
        return std::nullopt;
    }
    return value;
}

}  // namespace

Bitmap::Bitmap(int columns, int rows)
    : width(columns),
      height(rows),
      bits(static_cast<size_t>(columns) * static_cast<size_t>(rows), 0) {}

// --- Encoding -----------------------------------------------------------------

std::vector<std::int64_t> encode_rle(const Bitmap& mask) {
    std::vector<std::int64_t> runs;
    const size_t n = mask.bits.size();
    if (n == 0) return runs;
    if (mask.bits[0] != 0) runs.push_back(0);
    size_t start = 0;
    for (size_t i = 1; i < n; ++i) {
        if ((mask.bits[i] != 0) != (mask.bits[i - 1] != 0)) {
            runs.push_back(static_cast<std::int64_t>(i - start));
            start = i;
        }
    }
    runs.push_back(static_cast<std::int64_t>(n - start));
    return runs;
}

std::string rle_text(const std::vector<std::int64_t>& runs) {
    std::string text;
    for (const std::int64_t run : runs) {
        if (!text.empty()) text += ',';
        text += std::to_string(run);
    }
    return text;
}

std::optional<Bitmap> decode_rle(const std::vector<std::int64_t>& runs,
                                 std::int64_t width, std::int64_t height) {
    if (width < 0 || height < 0 || width > kIntMax || height > kIntMax) {
        return std::nullopt;
    }
    if (!runs_cover(runs, width * height)) return std::nullopt;
    Bitmap out(static_cast<int>(width), static_cast<int>(height));
    size_t position = 0;
    bool ones = false;
    for (const std::int64_t run : runs) {
        const auto length = static_cast<size_t>(run);
        if (ones && length != 0) {
            std::fill_n(out.bits.begin() +
                            static_cast<std::ptrdiff_t>(position),
                        length, std::uint8_t{1});
        }
        position += length;
        ones = !ones;
    }
    return out;
}

Json mask_entry(const std::string& name, std::int64_t x0, std::int64_t y0,
                const Bitmap& mask) {
    Json out = Json::object();
    out["name"] = name;
    out["x0"] = x0;
    out["y0"] = y0;
    out["width"] = mask.width;
    out["height"] = mask.height;
    out["rle"] = rle_text(encode_rle(mask));
    return out;
}

Json full_image_entry(const std::string& name, std::int64_t x0,
                      std::int64_t y0, const Bitmap& mask, int image_width,
                      int image_height) {
    FullImageRuns runs(image_width, image_height);
    // A window's spans come in raster order, so none is refused.
    for_each_window_span(mask, x0, y0,
                         [&](std::int64_t row, std::int64_t c0,
                             std::int64_t c1) { runs.add(row, c0, c1); });
    return runs.entry(Json(name));
}

// --- Reading a stored mask ----------------------------------------------------

std::optional<PreparedEntry> prepare_entry(const Json& entry) {
    auto prepared = read_entry(entry);
    if (!prepared) return std::nullopt;
    bool any = false;
    PreparedEntry::Box box;
    for_each_span(*prepared, [&](std::int64_t row, std::int64_t c0,
                                 std::int64_t c1) {
        if (!any) {
            box.row0 = row;                 // spans arrive in raster order
            box.col0 = c0;
            any = true;
        }
        box.row1 = row + 1;
        box.col0 = std::min(box.col0, c0);
        box.col1 = std::max(box.col1, c1);
        return true;
    });
    if (any) prepared->box = box;
    return prepared;
}

std::optional<Bitmap> entry_array(const Json& entry) {
    if (!entry.is_object()) return std::nullopt;
    const auto runs = entry_runs(entry);
    const auto width = entry.find("width");
    const auto height = entry.find("height");
    if (!runs || width == entry.end() || height == entry.end() ||
        !width->is_number_integer() || !height->is_number_integer()) {
        return std::nullopt;
    }
    if ((width->is_number_unsigned() &&
         width->get<std::uint64_t>() > static_cast<std::uint64_t>(kIntMax)) ||
        (height->is_number_unsigned() &&
         height->get<std::uint64_t>() > static_cast<std::uint64_t>(kIntMax))) {
        return std::nullopt;
    }
    return decode_rle(*runs, width->get<std::int64_t>(),
                      height->get<std::int64_t>());
}

std::optional<Bitmap> entry_in_window(const Json& entry, std::int64_t x0,
                                      std::int64_t y0, int width,
                                      int height) {
    if (width < 0 || height < 0) return std::nullopt;
    const auto prepared = read_entry(entry);
    if (!prepared) return std::nullopt;
    return walk_into_window(*prepared, x0, y0, width, height);
}

std::optional<Bitmap> entry_in_window(const PreparedEntry& entry,
                                      std::int64_t x0, std::int64_t y0,
                                      int width, int height) {
    if (width < 0 || height < 0) return std::nullopt;
    if (!entry.box) return Bitmap(width, height);
    const PreparedEntry::Box& box = *entry.box;
    if (box.row1 <= y0 || box.row0 >= y0 + height || box.col1 <= x0 ||
        box.col0 >= x0 + width) {
        return Bitmap(width, height);
    }
    return walk_into_window(entry, x0, y0, width, height);
}

std::optional<Json> merged_entry(const std::string& name, std::int64_t x0,
                                 std::int64_t y0, const Bitmap& layer,
                                 const Json* previous, int image_width,
                                 int image_height) {
    struct Span {
        std::int64_t row, c0, c1;
        bool operator<(const Span& other) const {
            if (row != other.row) return row < other.row;
            if (c0 != other.c0) return c0 < other.c0;
            return c1 < other.c1;
        }
    };
    std::vector<Span> spans;
    if (previous != nullptr) {
        const auto stored = read_entry(*previous);
        if (!stored) return std::nullopt;
        const std::int64_t rx0 = x0;
        const std::int64_t ry0 = y0;
        const std::int64_t rx1 = x0 + layer.width;
        const std::int64_t ry1 = y0 + layer.height;
        for_each_span(*stored, [&](std::int64_t row, std::int64_t c0,
                                   std::int64_t c1) {
            if (ry0 <= row && row < ry1) {
                // Only the parts outside the edited rectangle are kept.
                if (c0 < rx0) spans.push_back({row, c0, std::min(c1, rx0)});
                if (c1 > rx1) spans.push_back({row, std::max(c0, rx1), c1});
            } else {
                spans.push_back({row, c0, c1});
            }
            return true;
        });
    }
    for_each_window_span(layer, x0, y0,
                         [&](std::int64_t row, std::int64_t c0,
                             std::int64_t c1) {
                             spans.push_back({row, c0, c1});
                         });
    std::sort(spans.begin(), spans.end());
    FullImageRuns runs(image_width, image_height);
    for (const Span& span : spans) {
        if (!runs.add(span.row, span.c0, span.c1)) return std::nullopt;
    }
    return runs.entry(Json(name));
}

std::optional<Json> merged_entry(const std::string& name, std::int64_t x0,
                                 std::int64_t y0, const Bitmap& layer,
                                 const Json* previous) {
    if (previous == nullptr) return mask_entry(name, x0, y0, layer);
    if (!previous->is_object()) return std::nullopt;
    const auto px0 = legacy_number(*previous, "x0");
    const auto py0 = legacy_number(*previous, "y0");
    const auto pw = legacy_number(*previous, "width");
    const auto ph = legacy_number(*previous, "height");
    if (!px0 || !py0 || !pw || !ph) return std::nullopt;
    const std::int64_t ux0 = std::min(x0, *px0);
    const std::int64_t uy0 = std::min(y0, *py0);
    const std::int64_t ux1 = std::max(x0 + layer.width, *px0 + *pw);
    const std::int64_t uy1 = std::max(y0 + layer.height, *py0 + *ph);
    if (ux1 - ux0 > kIntMax || uy1 - uy0 > kIntMax) return std::nullopt;
    auto joined = entry_in_window(*previous, ux0, uy0,
                                  static_cast<int>(ux1 - ux0),
                                  static_cast<int>(uy1 - uy0));
    if (!joined) return std::nullopt;
    const auto dx = static_cast<int>(x0 - ux0);
    const auto dy = static_cast<int>(y0 - uy0);
    for (int row = 0; row < layer.height; ++row) {
        for (int column = 0; column < layer.width; ++column) {
            joined->set(dx + column, dy + row, layer.at(column, row));
        }
    }
    return mask_entry(name, ux0, uy0, *joined);
}

// --- Regions --------------------------------------------------------------------

Bitmap flood(const Bitmap& seed, const Bitmap& ground, bool diagonal) {
    require_same_size(seed, ground.width, ground.height, "the seed");
    const int width = ground.width;
    const int height = ground.height;
    Bitmap region(width, height);
    std::vector<std::pair<int, int>> stack;
    const auto open = [&](int x, int y) {
        const size_t at = cell(x, y, width);
        return ground.bits[at] != 0 && region.bits[at] == 0;
    };
    const auto take = [&](int x, int y) {
        region.bits[cell(x, y, width)] = 1;
    };
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (seed.bits[cell(x, y, width)] != 0 && open(x, y)) {
                scan_fill(x, y, width, height, diagonal, open, take, stack);
            }
        }
    }
    return region;
}

std::optional<ByteImage> pixel_difference(const DisplayPixels& pixels, int x,
                                          int y) {
    require_window(pixels);
    const int width = pixels.width;
    const int height = pixels.height;
    if (x < 0) x += width;
    if (y < 0) y += height;
    if (x < 0 || x >= width || y < 0 || y >= height) return std::nullopt;
    const auto channels = static_cast<size_t>(pixels.channels);
    const std::uint8_t* value = pixels.data + cell(x, y, width) * channels;
    ByteImage out;
    out.width = width;
    out.height = height;
    out.values.resize(static_cast<size_t>(width) *
                      static_cast<size_t>(height));
    const std::uint8_t* pixel = pixels.data;
    for (std::uint8_t& level : out.values) {
        std::uint8_t most = 0;
        for (size_t c = 0; c < channels; ++c) {
            const std::uint8_t a = pixel[c];
            const std::uint8_t b = value[c];
            const auto apart =
                static_cast<std::uint8_t>(a > b ? a - b : b - a);
            most = std::max(most, apart);
        }
        level = most;
        pixel += channels;
    }
    return out;
}

Bitmap similar_region(const DisplayPixels& pixels, int x, int y,
                      int tolerance, const Bitmap* barrier,
                      const ByteImage* difference) {
    require_window(pixels);
    const int width = pixels.width;
    const int height = pixels.height;
    Bitmap region(width, height);
    if (!(0 <= x && x < width && 0 <= y && y < height)) return region;
    if (barrier != nullptr) {
        require_same_size(*barrier, width, height, "the barrier");
    }
    ByteImage found;
    if (difference == nullptr) {
        found = *pixel_difference(pixels, x, y);
        difference = &found;
    } else if (difference->width != width || difference->height != height) {
        throw std::invalid_argument(
            "the difference is not the size of the window");
    }
    const ByteImage& unlike = *difference;
    std::vector<std::pair<int, int>> stack;
    scan_fill(
        x, y, width, height, false,
        [&](int px, int py) {
            const size_t at = cell(px, py, width);
            return static_cast<int>(unlike.values[at]) <= tolerance &&
                   (barrier == nullptr || barrier->bits[at] == 0) &&
                   region.bits[at] == 0;
        },
        [&](int px, int py) { region.bits[cell(px, py, width)] = 1; },
        stack);
    return region;
}

Bitmap grow(const Bitmap& mask, const Bitmap* barrier) {
    if (barrier != nullptr) {
        require_same_size(*barrier, mask.width, mask.height, "the barrier");
    }
    const int width = mask.width;
    const int height = mask.height;
    Bitmap grown = mask;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (mask.at(x, y)) continue;
            const bool beside = (y > 0 && mask.at(x, y - 1)) ||
                                (y + 1 < height && mask.at(x, y + 1)) ||
                                (x > 0 && mask.at(x - 1, y)) ||
                                (x + 1 < width && mask.at(x + 1, y));
            if (beside && (barrier == nullptr || !barrier->at(x, y))) {
                grown.set(x, y, true);
            }
        }
    }
    return grown;
}

Bitmap shrink(const Bitmap& mask) {
    const int width = mask.width;
    const int height = mask.height;
    Bitmap kept = mask;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (!mask.at(x, y)) continue;
            // Beyond the window counts as mask.
            const bool inner = (y == 0 || mask.at(x, y - 1)) &&
                               (y + 1 == height || mask.at(x, y + 1)) &&
                               (x == 0 || mask.at(x - 1, y)) &&
                               (x + 1 == width || mask.at(x + 1, y));
            if (!inner) kept.set(x, y, false);
        }
    }
    return kept;
}

Pieces pieces(const Bitmap& mask) {
    const int width = mask.width;
    const int height = mask.height;
    Pieces out;
    out.width = width;
    out.height = height;
    out.labels.assign(mask.bits.size(), 0);
    std::vector<std::pair<int, int>> stack;
    std::int32_t number = 0;
    const auto open = [&](int x, int y) {
        const size_t at = cell(x, y, width);
        return mask.bits[at] != 0 && out.labels[at] == 0;
    };
    const auto take = [&](int x, int y) {
        out.labels[cell(x, y, width)] = number;
    };
    // Read row-major, a piece is numbered at its first pixel: the order
    // Python's numbering gives (each piece by its least run).
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (open(x, y)) {
                ++number;
                scan_fill(x, y, width, height, true, open, take, stack);
            }
        }
    }
    out.count = number;
    return out;
}

Tidied remove_specks(const Bitmap& mask, std::int64_t smaller_than) {
    const Pieces numbered = pieces(mask);
    std::vector<std::int64_t> sizes(static_cast<size_t>(numbered.count) + 1,
                                    0);
    for (const std::int32_t label : numbered.labels) {
        ++sizes[static_cast<size_t>(label)];
    }
    sizes[0] = 0;
    // np.argmax: the first of the largest.
    const auto largest = static_cast<size_t>(
        std::max_element(sizes.begin(), sizes.end()) - sizes.begin());
    std::vector<std::uint8_t> speck(sizes.size(), 0);
    std::int64_t removed = 0;
    for (size_t label = 1; label < sizes.size(); ++label) {
        if (sizes[label] < smaller_than && label != largest) {
            speck[label] = 1;
            ++removed;
        }
    }
    if (removed == 0) return {mask, 0};
    Bitmap cleaned = mask;
    for (size_t at = 0; at < cleaned.bits.size(); ++at) {
        if (speck[static_cast<size_t>(numbered.labels[at])] != 0) {
            cleaned.bits[at] = 0;
        }
    }
    return {std::move(cleaned), removed};
}

std::optional<Tidied> fill_enclosed(const Bitmap& mask,
                                    const Bitmap* barrier) {
    const int width = mask.width;
    const int height = mask.height;
    if (width == 0 || height == 0) return std::nullopt;
    if (barrier != nullptr) {
        require_same_size(*barrier, width, height, "the barrier");
    }
    const auto open_ground = [&](int x, int y) {
        const size_t at = cell(x, y, width);
        return mask.bits[at] == 0 &&
               (barrier == nullptr || barrier->bits[at] == 0);
    };
    // The open ground the border reaches, 4-connected.
    Bitmap outside(width, height);
    std::vector<std::pair<int, int>> stack;
    const auto open_outside = [&](int x, int y) {
        return open_ground(x, y) && !outside.at(x, y);
    };
    const auto take_outside = [&](int x, int y) { outside.set(x, y, true); };
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const bool border =
                y == 0 || y == height - 1 || x == 0 || x == width - 1;
            if (border && open_outside(x, y)) {
                scan_fill(x, y, width, height, false, open_outside,
                          take_outside, stack);
            }
        }
    }
    Bitmap holes(width, height);
    bool any = false;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (open_ground(x, y) && !outside.at(x, y)) {
                holes.set(x, y, true);
                any = true;
            }
        }
    }
    if (barrier != nullptr && any) {
        // Only the holes that border this mask's own pixels.
        Bitmap kept(width, height);
        const auto open_kept = [&](int x, int y) {
            return holes.at(x, y) && !kept.at(x, y);
        };
        const auto take_kept = [&](int x, int y) { kept.set(x, y, true); };
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const bool touching =
                    (y > 0 && mask.at(x, y - 1)) ||
                    (y + 1 < height && mask.at(x, y + 1)) ||
                    (x > 0 && mask.at(x - 1, y)) ||
                    (x + 1 < width && mask.at(x + 1, y));
                if (touching && open_kept(x, y)) {
                    scan_fill(x, y, width, height, false, open_kept,
                              take_kept, stack);
                }
            }
        }
        holes = std::move(kept);
    }
    std::int64_t added = 0;
    Bitmap filled = mask;
    for (size_t at = 0; at < holes.bits.size(); ++at) {
        if (holes.bits[at] != 0) {
            filled.bits[at] = 1;
            ++added;
        }
    }
    if (added == 0) return Tidied{mask, 0};
    return Tidied{std::move(filled), added};
}

std::optional<Bitmap> polygon_mask(const std::vector<PolygonPoint>& points,
                                   int width, int height) {
    if (width < 0 || height < 0) return std::nullopt;
    Bitmap inside(width, height);
    if (points.size() < 3 || width == 0 || height == 0) return inside;
    // Where "inside" flips along each row: a column per crossing, the
    // count kept only as odd or even.
    const auto stride = static_cast<size_t>(width) + 1;
    std::vector<std::uint8_t> flips(stride * static_cast<size_t>(height), 0);
    for (size_t i = 0; i < points.size(); ++i) {
        double x1 = points[i].x;
        double y1 = points[i].y;
        double x2 = points[(i + 1) % points.size()].x;
        double y2 = points[(i + 1) % points.size()].y;
        if (y1 == y2) continue;             // level with the rows
        if (y1 > y2) {
            std::swap(x1, x2);
            std::swap(y1, y2);
        }
        // Rows whose centre (r + 0.5) lies in [y1, y2): half-open, so a
        // corner exactly on a centre line counts once. Python's int()
        // of a ceiling that is not finite raises.
        const double top = std::ceil(y1 - 0.5);
        const double bottom = std::ceil(y2 - 0.5);
        if (!std::isfinite(top) || !std::isfinite(bottom)) return std::nullopt;
        const double first = std::max(0.0, top);
        const double last =
            std::min(static_cast<double>(height - 1), bottom - 1.0);
        if (last < first) continue;
        const auto row0 = static_cast<int>(first);
        const auto row1 = static_cast<int>(last);
        for (int row = row0; row <= row1; ++row) {
            const double crossing =
                x1 + (static_cast<double>(row) + 0.5 - y1) * (x2 - x1) /
                         (y2 - y1);
            // The first column whose centre is at or right of the
            // crossing. A crossing of no number is a column numpy cannot
            // index: Python raises.
            const double column = std::ceil(crossing - 0.5);
            if (std::isnan(column)) return std::nullopt;
            const double clipped =
                std::min(std::max(column, 0.0), static_cast<double>(width));
            flips[static_cast<size_t>(row) * stride +
                  static_cast<size_t>(clipped)] ^= 1;
        }
    }
    for (int row = 0; row < height; ++row) {
        std::uint8_t odd = 0;
        const std::uint8_t* line = flips.data() + static_cast<size_t>(row) *
                                                      stride;
        for (int column = 0; column < width; ++column) {
            odd ^= line[column];
            inside.bits[cell(column, row, width)] = odd;
        }
    }
    return inside;
}

// --- Statistics -------------------------------------------------------------------

WindowTotals window_totals(const RawWindow& pixels,
                           std::optional<double> nodata) {
    if (pixels.width < 0 || pixels.height < 0) {
        throw std::invalid_argument("a raw window of negative size");
    }
    const size_t area = static_cast<size_t>(pixels.width) *
                        static_cast<size_t>(pixels.height);
    const size_t bands = pixels.bands.size();
    WindowTotals out;
    out.shift.assign(bands, 0.0);
    out.count.assign(bands, 0);
    out.total.assign(bands, 0.0);
    out.squares.assign(bands, 0.0);
    std::vector<double> data;
    for (size_t band = 0; band < bands; ++band) {
        const std::vector<double>& values = pixels.bands[band];
        if (values.size() != area) {
            throw std::invalid_argument(
                "a raw band does not hold width * height values");
        }
        data.clear();
        for (const double value : values) {
            if (is_valid(value, nodata)) data.push_back(value);
        }
        out.count[band] = static_cast<std::int64_t>(data.size());
        if (data.empty()) continue;
        const double shift =
            numpy_sum(data) / static_cast<double>(data.size());
        out.shift[band] = shift;
        for (double& value : data) value -= shift;
        out.total[band] = numpy_sum(data);
        // Python takes this with np.dot (BLAS): see the header.
        for (double& value : data) value *= value;
        out.squares[band] = numpy_sum(data);
    }
    return out;
}

std::optional<MaskStatistics> mask_statistics(const RawWindow& pixels,
                                              const Bitmap& mask,
                                              std::optional<double> nodata,
                                              const WindowTotals* totals) {
    require_same_size(mask, pixels.width, pixels.height, "the mask");
    std::vector<size_t> object;
    for (size_t at = 0; at < mask.bits.size(); ++at) {
        if (mask.bits[at] != 0) object.push_back(at);
    }
    const auto n_object = static_cast<std::int64_t>(object.size());
    const auto n_window = static_cast<std::int64_t>(mask.bits.size());
    if (n_object == 0 || n_object == n_window) return std::nullopt;
    WindowTotals found;
    if (totals == nullptr) {
        found = window_totals(pixels, nodata);
        totals = &found;
    }
    const size_t bands = pixels.bands.size();
    if (totals->shift.size() != bands || totals->count.size() != bands ||
        totals->total.size() != bands || totals->squares.size() != bands) {
        throw std::invalid_argument(
            "the window totals are not for as many bands as the window");
    }
    if (bands == 0) return std::nullopt;    // Python: min() of nothing raises

    std::vector<std::int64_t> count(bands, 0);
    std::vector<double> total(bands, 0.0);
    std::vector<double> squares(bands, 0.0);
    // The object's values about the shift, nodata as 0.0 in its place: the
    // array Python sums, so the sums are taken over the same places.
    //
    // And in the same order. Python picks the object out with
    // pixels[:, mask], and numpy lays the (bands, n) result out band
    // fastest, so its sum over each band is a plain sequential one - but
    // with a single band the array is one contiguous row, which numpy
    // sums pairwise.
    const auto sum = [bands](const std::vector<double>& values) {
        return bands == 1 ? numpy_sum(values) : sequential_sum(values);
    };
    std::vector<double> inside(object.size());
    for (size_t band = 0; band < bands; ++band) {
        const std::vector<double>& values = pixels.bands[band];
        if (values.size() != mask.bits.size()) {
            throw std::invalid_argument(
                "a raw band does not hold width * height values");
        }
        const double shift = totals->shift[band];
        std::int64_t valid = 0;
        for (size_t i = 0; i < object.size(); ++i) {
            const double value = values[object[i]];
            if (is_valid(value, nodata)) {
                inside[i] = value - shift;
                ++valid;
            } else {
                inside[i] = 0.0;
            }
        }
        count[band] = valid;
        total[band] = sum(inside);
        for (double& value : inside) value *= value;
        squares[band] = sum(inside);
    }
    for (size_t band = 0; band < bands; ++band) {
        // A band with nothing valid on one side has no comparison.
        if (count[band] == 0 || totals->count[band] - count[band] == 0) {
            return std::nullopt;
        }
    }

    MaskStatistics out;
    out.pixels_object = n_object;
    out.pixels_background = n_window - n_object;
    const auto moments = [&](std::int64_t n, double first, double second,
                             double shift, std::vector<double>& means,
                             std::vector<double>& spreads) {
        const auto many = static_cast<double>(n);
        const double mean = first / many;
        const double spread =
            std::sqrt(std::max(second / many - mean * mean, 0.0));
        means.push_back(mean + shift);
        spreads.push_back(spread);
    };
    for (size_t band = 0; band < bands; ++band) {
        moments(count[band], total[band], squares[band], totals->shift[band],
                out.object_mean, out.object_std);
    }
    for (size_t band = 0; band < bands; ++band) {
        moments(totals->count[band] - count[band],
                totals->total[band] - total[band],
                totals->squares[band] - squares[band], totals->shift[band],
                out.background_mean, out.background_std);
    }
    return out;
}

}  // namespace geolabeller
