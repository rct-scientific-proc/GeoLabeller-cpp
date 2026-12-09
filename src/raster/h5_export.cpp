#include "raster/h5_export.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>

#include "core/display_settings.h"
#include "core/masks.h"
#include "core/mask_shift.h"
#include "core/paths.h"
#include "core/python_random.h"
#include "raster/nodata.h"
#include "raster/rasterio_like.h"
#include "raster/stretch.h"

namespace geolabeller::raster {

namespace {

constexpr const char* kReadFailed =
    "Read failed. See previous exception for details.";

// The luminance the Python app makes grey from colour with: in single
// precision, the three products summed left to right.
float luminance(float red, float green, float blue) {
    return 0.299f * red + 0.587f * green + 0.114f * blue;
}

// numpy's astype("uint8") of a float: cut to a whole number, and that
// number's low byte (what x86 leaves for the few values outside 0..255).
std::uint8_t cast_byte(float value) {
    if (value >= 0.0f && value < 256.0f) {
        return static_cast<std::uint8_t>(value);
    }
    if (!std::isfinite(value)) return 0;
    return static_cast<std::uint8_t>(
        static_cast<std::int64_t>(static_cast<double>(value)));
}

bool every(const std::vector<std::uint8_t>& mask) {
    return !mask.empty() &&
           std::find(mask.begin(), mask.end(), std::uint8_t{0}) == mask.end();
}

std::int64_t count_of(const std::vector<std::uint8_t>& mask) {
    return static_cast<std::int64_t>(
        std::count(mask.begin(), mask.end(), std::uint8_t{1}));
}

// numpy's largest value of an integer type, by GDAL's name of it; nullopt
// for a type that is not a whole number.
std::optional<double> integer_max(const std::string& gdal_type) {
    static const std::map<std::string, double> largest = {
        {"Byte", 255.0},
        {"Int8", 127.0},
        {"UInt16", 65535.0},
        {"Int16", 32767.0},
        {"UInt32", 4294967295.0},
        {"Int32", 2147483647.0},
        {"UInt64", 18446744073709551615.0},
        {"Int64", 9223372036854775807.0}};
    const auto found = largest.find(gdal_type);
    if (found == largest.end()) return std::nullopt;
    return found->second;
}

// numpy's sum of a float32 array: pairwise, in single precision - eight
// running sums over blocks of up to 128, halves of a longer run added.
float pairwise_sum(const float* values, size_t count) {
    if (count < 8) {
        float sum = -0.0f;
        for (size_t i = 0; i < count; ++i) sum += values[i];
        return sum;
    }
    if (count <= 128) {
        float r[8];
        for (int j = 0; j < 8; ++j) r[j] = values[j];
        size_t i = 8;
        for (; i < count - (count % 8); i += 8) {
            for (int j = 0; j < 8; ++j) r[j] += values[i + j];
        }
        float sum = ((r[0] + r[1]) + (r[2] + r[3])) +
                    ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < count; ++i) sum += values[i];
        return sum;
    }
    size_t half = count / 2;
    half -= half % 8;
    return pairwise_sum(values, half) +
           pairwise_sum(values + half, count - half);
}

// A stored mask, read once for the whole image, and the name it is
// written under.
struct ImageMask {
    PreparedEntry prepared;
    std::string name;
};

// Why the Python app's prepare_entry refuses ``entry``, in its words for
// the ways a mask's numbers can lie: a key missing, a negative run, runs
// that do not cover the window. Anything stranger is said plainly.
std::string mask_problem(const Json& entry) {
    const std::string plain = "a painted mask could not be read";
    if (!entry.is_object()) return plain;
    for (const char* key : {"width", "height"}) {
        if (!entry.contains(key)) return std::string("'") + key + "'";
    }
    const auto width = entry_window_number(entry, "width");
    const auto height = entry_window_number(entry, "height");
    if (!width || !height) return plain;
    if (!entry.contains("rle")) return "'rle'";
    const auto runs = entry_runs(entry);
    if (!runs) return plain;
    std::int64_t covered = 0;
    for (const std::int64_t run : *runs) {
        if (run < 0) return "mask RLE contains a negative run";
        covered += run;
    }
    if (covered != *width * *height) {
        return "mask RLE covers " + std::to_string(covered) +
               " pixels, window has " + std::to_string(*width * *height);
    }
    for (const char* key : {"x0", "y0"}) {
        if (!entry.contains(key)) return std::string("'") + key + "'";
    }
    return plain;
}

// A mask's name as the Python app writes it: str() of what is stored.
std::string mask_name(const Json& entry) {
    if (!entry.is_object() || !entry.contains("name")) {
        throw H5ImageError("'name'");
    }
    const Json& name = entry["name"];
    if (name.is_string()) return name.get<std::string>();
    return name.dump();
}

// A mask read for the export, or why it cannot be (Python's
// _prepare_entry_named): its window and runs, and the name it is written
// under - asked for here, before any crop, not when the first crop it
// touches is written. Throws H5ImageError with Python's words.
ImageMask read_mask(const Json& entry) {
    auto prepared = prepare_entry(entry);
    if (!prepared) throw H5ImageError(mask_problem(entry));
    return {std::move(*prepared), mask_name(entry)};
}

// Every painted mask of the labels exported and of the image's other
// labels, in that order, read once: each crop takes every one with a
// pixel inside it. One of an exported label that cannot be read fails the
// image (throws) before anything of it is written; one of a label only
// protected is left out, and why goes to ``skipped`` as "label <id>:
// <why>" (3.0.0: it failed the whole image for a label not even being
// exported).
std::vector<ImageMask> image_masks(const ExportImage& image,
                                   std::vector<std::string>* skipped) {
    std::set<LabelId> exported;
    std::vector<ImageMask> masks;
    for (const Label& label : image.labels) {
        exported.insert(label.id);
        if (!label.masks.is_array()) continue;
        for (const Json& entry : label.masks) masks.push_back(read_mask(entry));
    }
    for (const Label& label : image.protect) {
        if (exported.count(label.id) || !label.masks.is_array()) continue;
        for (const Json& entry : label.masks) {
            try {
                masks.push_back(read_mask(entry));
            } catch (const H5ImageError& e) {
                if (skipped != nullptr) {
                    skipped->push_back("label " + std::to_string(label.id) +
                                       ": " + e.what());
                }
            }
        }
    }
    return masks;
}

// The bytes a sample's pixels are handed to the writer in.
std::vector<std::uint8_t> as_bytes(const std::vector<float>& grey,
                                   bool half) {
    std::vector<std::uint8_t> bytes;
    if (half) {
        bytes.resize(grey.size() * 2);
        for (size_t i = 0; i < grey.size(); ++i) {
            const std::uint16_t bits = half_bits(grey[i]);
            bytes[i * 2] = static_cast<std::uint8_t>(bits & 0xff);
            bytes[i * 2 + 1] = static_cast<std::uint8_t>(bits >> 8);
        }
    } else {
        bytes.resize(grey.size() * sizeof(float));
        std::memcpy(bytes.data(), grey.data(), bytes.size());
    }
    return bytes;
}

std::uint64_t fresh_seed() {
    std::random_device device;
    return (static_cast<std::uint64_t>(device()) << 32) ^ device();
}

}  // namespace

std::optional<std::vector<std::uint8_t>> h5_window_bytes(
    Source& source, const Window& window, int channels, const Scaling* scaling,
    std::int64_t& nodata) {
    nodata = 0;
    const int bands = source.bands();
    const int drawn = bands >= 3 ? 3 : 1;
    const size_t count = static_cast<size_t>(window.width) * window.height;
    // The bands drawn, as single-precision values clipped to 0..255 (bytes
    // as stored): every band is read, as no data is asked of them all.
    std::vector<std::vector<float>> values(static_cast<size_t>(drawn));
    NoDataByBand told(source, window, window.width, window.height);
    if (scaling == nullptr && source.is_bytes()) {
        std::vector<std::uint8_t> plane;
        for (int band = 1; band <= bands; ++band) {
            if (!source.read(band, window, window.width, window.height,
                             plane)) {
                throw H5ImageError(kReadFailed);
            }
            told.add(band, plane);
            if (band > drawn) continue;
            auto& out = values[static_cast<size_t>(band - 1)];
            out.assign(plane.begin(), plane.end());
        }
    } else {
        std::vector<double> plane;
        for (int band = 1; band <= bands; ++band) {
            if (!source.read(band, window, window.width, window.height,
                             plane)) {
                throw H5ImageError(kReadFailed);
            }
            told.add(band, plane, band <= drawn);
            if (band > drawn) continue;
            const bool stretch =
                scaling != nullptr &&
                band <= static_cast<int>(scaling->lows.size());
            // Single precision from the first step to the last, the scale
            // included, as numpy works it.
            const float low = stretch ? scaling->lows[band - 1] : 0.0f;
            const float scale =
                stretch ? 255.0f / std::max(scaling->highs[band - 1] - low,
                                            1e-6f)
                        : 1.0f;
            auto& out = values[static_cast<size_t>(band - 1)];
            out.resize(count);
            for (size_t i = 0; i < count; ++i) {
                float value = static_cast<float>(plane[i]);
                if (stretch) {
                    value -= low;
                    value *= scale;
                    // np.clip, which lets a NaN through to nan_to_num.
                    if (value < 0.0f) value = 0.0f;
                    if (value > 255.0f) value = 255.0f;
                }
                // nan_to_num: NaN black, infinity white.
                if (std::isnan(value)) {
                    value = 0.0f;
                } else if (std::isinf(value)) {
                    value = value > 0.0f ? 255.0f : 0.0f;
                }
                out[i] = value;
            }
        }
    }
    const std::vector<std::uint8_t> empty = told.result();
    nodata = count_of(empty);
    if (every(empty)) return std::nullopt;

    std::vector<std::uint8_t> pixels(count * static_cast<size_t>(
                                                 channels == 1 ? 1 : 3));
    if (channels == 1) {
        for (size_t i = 0; i < count; ++i) {
            pixels[i] = drawn >= 3
                            ? cast_byte(luminance(values[0][i], values[1][i],
                                                  values[2][i]))
                            : cast_byte(values[0][i]);
        }
    } else {
        for (size_t i = 0; i < count; ++i) {
            for (int c = 0; c < 3; ++c) {
                pixels[i * 3 + static_cast<size_t>(c)] =
                    cast_byte(values[drawn >= 3 ? c : 0][i]);
            }
        }
    }
    return pixels;
}

std::optional<std::vector<float>> h5_window_floats(Source& source,
                                                   const Window& window,
                                                   std::int64_t& nodata) {
    nodata = 0;
    const int bands = source.bands();
    const size_t count = static_cast<size_t>(window.width) * window.height;
    const std::optional<double> largest = integer_max(source.dtype());
    // Integer imagery of three bands or more is grey by luminance; float
    // imagery takes band 1 (physical units are not to be mixed).
    const bool by_luminance = bands >= 3 && largest.has_value();
    const int used = by_luminance ? 3 : 1;
    std::vector<std::vector<float>> values(static_cast<size_t>(used));
    NoDataByBand told(source, window, window.width, window.height);
    std::vector<double> plane;
    for (int band = 1; band <= bands; ++band) {
        if (!source.read(band, window, window.width, window.height, plane)) {
            throw H5ImageError(kReadFailed);
        }
        told.add(band, plane, band <= used);
        if (band > used) continue;
        auto& out = values[static_cast<size_t>(band - 1)];
        out.resize(count);
        for (size_t i = 0; i < count; ++i) {
            out[i] = static_cast<float>(plane[i]);
        }
    }
    std::vector<float> grey(count);
    for (size_t i = 0; i < count; ++i) {
        grey[i] = by_luminance
                      ? luminance(values[0][i], values[1][i], values[2][i])
                      : values[0][i];
    }
    if (largest) {
        const float divisor = static_cast<float>(*largest);
        for (float& value : grey) value /= divisor;
    }
    const std::vector<std::uint8_t> missing = told.result();
    const std::int64_t filled = count_of(missing);
    if (filled == static_cast<std::int64_t>(count)) return std::nullopt;
    if (filled) {
        // The mean of the real pixels, as numpy takes it of a float32
        // array: the pairwise sum, divided in double, back to single.
        std::vector<float> real;
        real.reserve(count - static_cast<size_t>(filled));
        for (size_t i = 0; i < count; ++i) {
            if (!missing[i]) real.push_back(grey[i]);
        }
        const float sum = pairwise_sum(real.data(), real.size());
        const float mean = static_cast<float>(
            static_cast<double>(sum) / static_cast<double>(real.size()));
        for (size_t i = 0; i < count; ++i) {
            if (missing[i]) grey[i] = mean;
        }
    }
    nodata = filled;
    return grey;
}

ImageExport export_image(H5DatasetWriter& writer, const ExportImage& image,
                         const H5Options& options, int hard_negative_index,
                         const std::function<bool()>& cancelled,
                         const std::array<double, 3>* negative_ratio,
                         NumpyGenerator& rng,
                         std::vector<std::string>* skipped_masks) {
    ImageExport result;
    const int width = options.width;
    const int height = options.height;
    const std::int64_t step_x = grid_step(width, options.overlap);
    const std::int64_t step_y = grid_step(height, options.overlap);
    const auto stop = [&] { return cancelled && cancelled(); };

    // The labels of a class the file carries, with their class's index (a
    // name listed twice takes its last place, as a dict of them does).
    std::map<std::string, int> class_to_index;
    for (size_t i = 0; i < options.classes.size(); ++i) {
        class_to_index[options.classes[i]] = static_cast<int>(i);
    }
    std::vector<LabelPoint> points;
    std::vector<const Label*> owners;
    for (const Label& label : image.labels) {
        const auto found = class_to_index.find(label.class_name);
        if (found == class_to_index.end()) continue;
        points.push_back(
            {label.pixel_x, label.pixel_y, found->second, label.object_id});
        owners.push_back(&label);
    }

    // Read before the raster is opened: a mask of a label exported that
    // cannot be read - its numbers, or its name - fails the image before
    // anything of it is written.
    const std::vector<ImageMask> masks = image_masks(image, skipped_masks);

    std::string error;
    const std::unique_ptr<Source> source = Source::open(image.path, &error);
    if (!source) throw H5ImageError(rasterio_message(error));
    const bool as_float = is_float_format(options.pixel_dtype);
    const bool half = options.pixel_dtype == "float16";
    // One stretch for every snippet of the image, the file's default
    // display one (none for byte imagery); the float formats never
    // stretch, so they skip the sampling read.
    const std::shared_ptr<const Scaling> scaling =
        as_float ? nullptr : cached_band_scaling(*source, Stretch{});

    const auto window_pixels = [&](std::int64_t x0, std::int64_t y0,
                                   std::int64_t& filled)
        -> std::optional<std::vector<std::uint8_t>> {
        const Window window = {static_cast<int>(x0), static_cast<int>(y0),
                               width, height};
        if (as_float) {
            auto grey = h5_window_floats(*source, window, filled);
            if (!grey) return std::nullopt;
            return as_bytes(*grey, half);
        }
        return h5_window_bytes(*source, window, options.channels,
                               scaling.get(), filled);
    };

    const int offset = std::max(0, options.positive_offset);
    std::vector<Crop> crops;
    try {
        crops = positive_windows(points, source->width(), source->height(),
                                 width, height, offset);
    } catch (const std::invalid_argument& e) {
        throw H5ImageError(e.what());
    }

    for (const Crop& crop : crops) {
        if (stop()) return result;
        std::int64_t filled = 0;
        const auto pixels = window_pixels(crop.x0, crop.y0, filled);
        if (!pixels) continue;              // nothing but no data
        // The label the crop is framed on gives the rating and heading
        // written with it.
        const Label& owner = *owners[crop.owner];
        const H5Orientation heading = {owner.orientation_px_rad,
                                       owner.orientation_deg,
                                       owner.orientation_derived};
        const std::int64_t row = writer.add(
            *pixels, crop.class_index, true, options.split_value,
            image.location, crop.object_id, owner.confidence, &heading,
            filled);
        for (const ImageMask& mask : masks) {
            const auto layer =
                entry_in_window(mask.prepared, crop.x0, crop.y0, width, height);
            if (!layer) continue;
            if (std::find(layer->bits.begin(), layer->bits.end(),
                          std::uint8_t{1}) == layer->bits.end()) {
                continue;
            }
            writer.add_mask(row, mask.name, *layer);
        }
        ++result.added;
    }

    if (image.examples_only) return result;     // no sliding window

    const auto xs = snippet_positions(source->width(), width, step_x);
    const auto ys = snippet_positions(source->height(), height, step_y);
    // Guarded ground: the crops written, and the crops every label of the
    // image would have had, whatever its class.
    std::vector<std::array<std::int64_t, 2>> guarded;
    for (const Crop& crop : crops) guarded.push_back({crop.x0, crop.y0});
    if (!image.protect.empty()) {
        std::vector<LabelPoint> protect;
        for (const Label& label : image.protect) {
            protect.push_back({label.pixel_x, label.pixel_y, 0, ""});
        }
        try {
            for (const Crop& crop :
                 positive_windows(protect, source->width(), source->height(),
                                  width, height, offset)) {
                guarded.push_back({crop.x0, crop.y0});
            }
        } catch (const std::invalid_argument& e) {
            throw H5ImageError(e.what());
        }
    }
    const std::vector<std::uint8_t> excluded =
        excluded_grid(guarded, xs, ys, width, height);
    const std::int64_t held_back = count_of(excluded);

    std::vector<std::uint8_t> pool;
    if (negative_ratio != nullptr) {
        // Quotas over every window that will be a hard negative; windows
        // then found to hold no data leave the shuffled pool's tail unused.
        pool = negative_split_pool(
            static_cast<std::int64_t>(excluded.size()) - held_back,
            *negative_ratio, rng);
    }
    size_t taken = 0;
    for (size_t iy = 0; iy < ys.size(); ++iy) {
        for (size_t ix = 0; ix < xs.size(); ++ix) {
            if (stop()) {
                result.excluded = held_back;
                return result;
            }
            if (excluded[iy * xs.size() + ix]) continue;
            std::int64_t filled = 0;
            const auto pixels = window_pixels(xs[ix], ys[iy], filled);
            if (!pixels) continue;
            int split = options.split_value;
            if (taken < pool.size()) split = pool[taken++];
            writer.add(*pixels, hard_negative_index, false, split,
                       image.location, {}, 0, nullptr, filled);
            // Python indexes its three counts by the split: from the end
            // for a negative one, and not at all past them.
            const int slot = split < 0 ? split + 3 : split;
            if (slot < 0 || slot > 2) {
                throw H5ImageError("list index out of range");
            }
            result.negative_counts[static_cast<size_t>(slot)] += 1;
            ++result.added;
        }
    }
    result.excluded = held_back;
    return result;
}

H5ExportResult run_h5_export(const std::string& out_path,
                             const std::vector<ExportImage>& images,
                             const H5Options& options,
                             const H5Progress& progress,
                             const H5Cancelled& cancelled,
                             std::optional<std::uint64_t> seed) {
    H5ExportResult result;
    const auto stop = [&] { return cancelled && cancelled(); };
    const auto hard_negative = std::find(
        options.classes.begin(), options.classes.end(), kHardNegative);
    if (hard_negative == options.classes.end()) {
        result.error = "'hard_negative' is not in list";
        return result;
    }
    const int hard_negative_index =
        static_cast<int>(hard_negative - options.classes.begin());
    if (options.split_value < 0 || options.split_value > 2) {
        // -1 used to count the negatives as test (Python's list end) and
        // write 255 in the split column (3.0.0).
        result.error =
            "split_value must be 0 (train), 1 (validate) or 2 (test), not " +
            std::to_string(options.split_value) + ".";
        return result;
    }
    const std::array<double, 3>* negative_ratio =
        options.split_negatives ? &options.negative_ratio : nullptr;
    // One generator for the whole run: each image's negatives shuffled on
    // their own, the run self-contained.
    NumpyGenerator rng(seed ? *seed : fresh_seed());

    std::unique_ptr<H5DatasetWriter> writer;
    try {
        H5DatasetWriter::Storage storage;
        storage.chunk = options.chunk;
        storage.compression = options.compression;
        storage.overlap = options.overlap;
        storage.split_negatives = options.split_negatives;
        // Recorded only when it was used: the dialog's ratio with the split
        // off was written as the file's (3.0.0).
        if (negative_ratio != nullptr) {
            storage.negative_ratio = std::vector<double>(
                negative_ratio->begin(), negative_ratio->end());
        }
        storage.positive_offset = options.positive_offset;
        storage.pixel_dtype = options.pixel_dtype;
        writer = std::make_unique<H5DatasetWriter>(
            out_path, options.height, options.width, options.channels,
            options.classes, storage);

        const int total_images = static_cast<int>(images.size());
        std::int64_t samples = 0;
        for (int i = 0; i < total_images; ++i) {
            if (stop()) break;
            if (progress) progress(i, total_images, samples);
            const ExportImage& request = images[static_cast<size_t>(i)];
            std::error_code missing;
            if (request.path.empty() ||
                !std::filesystem::exists(from_utf8(request.path), missing)) {
                result.errors.emplace_back(request.path, "file not found");
                continue;
            }
            const H5DatasetWriter::Mark mark = writer->mark();
            std::vector<std::string> notes;
            ImageExport done;
            try {
                done = export_image(*writer, request, options,
                                    hard_negative_index, cancelled,
                                    negative_ratio, rng, &notes);
            } catch (const std::exception& e) {
                // Nothing of a failed image stays in the file (3.0.0): the
                // samples counted are the samples written.
                writer->rollback(mark);
                result.errors.emplace_back(request.path, e.what());
                continue;
            }
            samples += done.added;
            result.excluded += done.excluded;
            for (size_t split = 0; split < 3; ++split) {
                result.negative_counts[split] += done.negative_counts[split];
            }
            for (std::string& note : notes) {
                result.skipped_masks.emplace_back(request.path,
                                                  std::move(note));
            }
        }
        result.added_classes = writer->added_classes();
        result.dropped_classes = writer->dropped_classes();
        result.total = writer->close();
        writer.reset();
        result.path = out_path;
        result.cancelled = stop();
        result.split_negatives = negative_ratio != nullptr;
        return result;
    } catch (const std::exception& e) {
        // A writer that failed to close has closed its file already.
        writer.reset();
        H5ExportResult failed;
        failed.error = e.what();
        if (failed.error.empty()) failed.error = "the export failed";
        return failed;
    }
}

}  // namespace geolabeller::raster
