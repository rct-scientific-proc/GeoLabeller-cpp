#include "raster/chip_store.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <map>
#include <system_error>
#include <thread>
#include <utility>

#include <process.h>

#include "core/canonical_path.h"
#include "core/json.h"
#include "core/known_objects.h"
#include "core/paths.h"
#include "core/python_text.h"
#include "core/sha256.h"

namespace geolabeller::raster {

namespace {

constexpr char kMagic[8] = {'G', 'L', 'C', 'H', 'I', 'P', 'S', '1'};
constexpr const char* kExtension = ".chips";
constexpr const char* kTmpTail = ".tmp.chips";
constexpr size_t kChipSize = size_t{kChipStorePx} * kChipStorePx * 3;

// -- Pillow's box filter --------------------------------------------------------

// Pillow's fixed point for 8-bit pictures (Resample.c, PRECISION_BITS).
constexpr int kPrecisionBits = 32 - 8 - 2;

struct Coefficients {
    std::vector<int> start;              // first input pixel of each output
    std::vector<int> count;              // how many it covers
    std::vector<std::vector<std::int32_t>> weights;
};

// precompute_coeffs with the box filter (support 0.5), then
// normalize_coeffs_8bpc: in Pillow's own order of operations.
Coefficients box_coefficients(int in_size, int out_size) {
    Coefficients out;
    const double in0 = 0.0;
    const double in1 = static_cast<double>(static_cast<float>(in_size));
    const double scale = (in1 - in0) / out_size;
    const double filterscale = std::max(scale, 1.0);
    const double support = 0.5 * filterscale;
    for (int xx = 0; xx < out_size; ++xx) {
        const double center = in0 + (xx + 0.5) * scale;
        const double ss = 1.0 / filterscale;
        int xmin = static_cast<int>(center - support + 0.5);
        if (xmin < 0) xmin = 0;
        int xmax = static_cast<int>(center + support + 0.5);
        if (xmax > in_size) xmax = in_size;
        xmax -= xmin;
        std::vector<double> k(static_cast<size_t>(std::max(xmax, 0)));
        double ww = 0.0;
        for (int x = 0; x < xmax; ++x) {
            const double v = (x + xmin - center + 0.5) * ss;
            const double w = (v > -0.5 && v <= 0.5) ? 1.0 : 0.0;
            k[static_cast<size_t>(x)] = w;
            ww += w;
        }
        std::vector<std::int32_t> fixed(k.size());
        for (size_t x = 0; x < k.size(); ++x) {
            if (ww != 0.0) k[x] /= ww;
            const double scaled = k[x] * (1 << kPrecisionBits);
            fixed[x] = static_cast<std::int32_t>(k[x] < 0 ? -0.5 + scaled
                                                          : 0.5 + scaled);
        }
        out.start.push_back(xmin);
        out.count.push_back(xmax);
        out.weights.push_back(std::move(fixed));
    }
    return out;
}

std::uint8_t clip8(std::int64_t in) {
    if (in >= (std::int64_t{1} << kPrecisionBits << 8)) return 255;
    if (in <= 0) return 0;
    return static_cast<std::uint8_t>(in >> kPrecisionBits);
}

// -- the store's files ----------------------------------------------------------

void put_u32(std::string& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out += static_cast<char>((value >> (8 * i)) & 0xffU);
    }
}

std::uint32_t get_u32(const std::string& in, size_t at) {
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
        value |= std::uint32_t{static_cast<unsigned char>(in[at + i])}
                 << (8 * i);
    }
    return value;
}

using Centre = std::pair<std::int32_t, std::int32_t>;

std::map<Centre, ChipBytes> load(const std::filesystem::path& file) {
    std::map<Centre, ChipBytes> out;
    StoredChips stored = read_chip_file(file);
    for (size_t i = 0; i < stored.centres.size(); ++i) {
        out[stored.centres[i]] = std::move(stored.chips[i]);
    }
    return out;
}

// Written whole to a file of this writer's own, then put in place: two
// GeoLabellers sharing the store must not trip over each other's.
void save(const std::filesystem::path& file,
          const std::map<Centre, ChipBytes>& chips) {
    std::error_code ignored;
    std::filesystem::create_directories(file.parent_path(), ignored);
    std::string bytes(kMagic, sizeof kMagic);
    put_u32(bytes, static_cast<std::uint32_t>(kChipStorePx));
    put_u32(bytes, static_cast<std::uint32_t>(chips.size()));
    for (const auto& [centre, _chip] : chips) {
        put_u32(bytes, static_cast<std::uint32_t>(centre.first));
        put_u32(bytes, static_cast<std::uint32_t>(centre.second));
    }
    for (const auto& [_centre, chip] : chips) {
        bytes.append(reinterpret_cast<const char*>(chip.data()), chip.size());
    }
    const std::string stem_text = to_utf8(file.stem());
    const auto tmp = file.parent_path() /
                     from_utf8(stem_text + "." + std::to_string(_getpid()) +
                               "-" +
                               std::to_string(std::hash<std::thread::id>()(
                                   std::this_thread::get_id())) +
                               kTmpTail);
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            out.close();
            std::filesystem::remove(tmp, ignored);
            return;
        }
    }
    std::filesystem::rename(tmp, file, ignored);
    if (ignored) {
        // Another writer got there; its chips are as good.
        std::error_code also_ignored;
        std::filesystem::remove(tmp, also_ignored);
    }
}

// json.dumps(value, sort_keys=True): the members of every object by name.
Json with_sorted_keys(const Json& value) {
    if (value.is_object()) {
        std::map<std::string, const Json*> members;
        for (auto it = value.begin(); it != value.end(); ++it) {
            members[it.key()] = &it.value();
        }
        Json out = Json::object();
        for (const auto& [key, member] : members) {
            out[key] = with_sorted_keys(*member);
        }
        return out;
    }
    if (value.is_array()) {
        Json out = Json::array();
        for (const Json& item : value) out.push_back(with_sorted_keys(item));
        return out;
    }
    return value;
}

// Python's run across threads: each task on one of ``workers`` threads;
// once one fails, no new task starts, and the first failure is thrown.
void run_across(const std::vector<std::function<void()>>& tasks,
                int workers) {
    std::atomic<size_t> next{0};
    std::mutex failed_lock;
    std::exception_ptr failed;
    std::atomic<bool> stop{false};
    const auto work = [&] {
        while (!stop) {
            const size_t i = next++;
            if (i >= tasks.size()) return;
            try {
                tasks[i]();
            } catch (...) {
                std::lock_guard hold(failed_lock);
                if (!failed) failed = std::current_exception();
                stop = true;
                return;
            }
        }
    };
    // Threads of their own, not the caller's: each keeps its own handles on
    // the files it read (thread_source), let go when it ends.
    const size_t count = std::max<size_t>(
        1, std::min(static_cast<size_t>(workers), tasks.size()));
    std::vector<std::thread> threads;
    for (size_t i = 0; i < count; ++i) threads.emplace_back(work);
    for (std::thread& thread : threads) thread.join();
    if (failed) std::rethrow_exception(failed);
}

}  // namespace

std::filesystem::path default_chip_store_root() {
    std::error_code ignored;
    return std::filesystem::temp_directory_path(ignored) / "GeoLabeller" /
           "chips-cpp";
}

namespace {

// ResampleHorizontal: ``rows`` rows of ``source`` from ``first_row``, each
// to coefficients.start.size() pixels.
RgbImage horizontal_pass(const RgbImage& source, const Coefficients& coeffs,
                         int first_row, int rows) {
    RgbImage out;
    out.width = static_cast<int>(coeffs.start.size());
    out.height = rows;
    out.rgb.assign(static_cast<size_t>(out.width) * rows * 3, 0);
    for (int y = 0; y < rows; ++y) {
        for (int xx = 0; xx < out.width; ++xx) {
            const int xmin = coeffs.start[static_cast<size_t>(xx)];
            const int xmax = coeffs.count[static_cast<size_t>(xx)];
            const auto& k = coeffs.weights[static_cast<size_t>(xx)];
            for (int c = 0; c < 3; ++c) {
                std::int64_t ss = std::int64_t{1} << (kPrecisionBits - 1);
                for (int x = 0; x < xmax; ++x) {
                    ss += std::int64_t{source.at(x + xmin, y + first_row)[c]} *
                          k[static_cast<size_t>(x)];
                }
                out.rgb[(static_cast<size_t>(y) * out.width + xx) * 3 +
                        static_cast<size_t>(c)] = clip8(ss);
            }
        }
    }
    return out;
}

// ResampleVertical: ``columns`` columns of ``source`` from
// ``first_column``, each to coefficients.start.size() pixels.
RgbImage vertical_pass(const RgbImage& source, const Coefficients& coeffs,
                       int first_column, int columns) {
    RgbImage out;
    out.width = columns;
    out.height = static_cast<int>(coeffs.start.size());
    out.rgb.assign(static_cast<size_t>(columns) * out.height * 3, 0);
    for (int yy = 0; yy < out.height; ++yy) {
        const int ymin = coeffs.start[static_cast<size_t>(yy)];
        const int ymax = coeffs.count[static_cast<size_t>(yy)];
        const auto& k = coeffs.weights[static_cast<size_t>(yy)];
        for (int xx = 0; xx < columns; ++xx) {
            for (int c = 0; c < 3; ++c) {
                std::int64_t ss = std::int64_t{1} << (kPrecisionBits - 1);
                for (int y = 0; y < ymax; ++y) {
                    ss += std::int64_t{
                              source.at(xx + first_column, y + ymin)[c]} *
                          k[static_cast<size_t>(y)];
                }
                out.rgb[(static_cast<size_t>(yy) * columns + xx) * 3 +
                        static_cast<size_t>(c)] = clip8(ss);
            }
        }
    }
    return out;
}

}  // namespace

RgbImage resize_box(const RgbImage& picture, int px) {
    if (picture.width == px && picture.height == px) return picture;
    const int in_w = picture.width;
    const int in_h = picture.height;
    Coefficients horizontal = box_coefficients(in_w, px);
    Coefficients vertical = box_coefficients(in_h, px);
    const bool need_horizontal = px != in_w;
    const bool need_vertical = px != in_h;
    // Pillow (Resample.c, ImagingResampleInner) runs the vertical pass
    // first when the height shrinks by more than twice what the width
    // does; each pass rounds to bytes, so the order shows in the pixels.
    const bool horizontal_first =
        !((in_h - px) > 0 && (in_h - px) > (in_w - px) * 2);

    if (horizontal_first) {
        // The rows the vertical pass will use, and its bounds shifted.
        const int ybox_first = vertical.start.front();
        const int ybox_last = vertical.start.back() + vertical.count.back();
        if (!need_horizontal) return vertical_pass(picture, vertical, 0, in_w);
        RgbImage middle =
            horizontal_pass(picture, horizontal, ybox_first, ybox_last - ybox_first);
        if (!need_vertical) return middle;
        for (int& start : vertical.start) start -= ybox_first;
        return vertical_pass(middle, vertical, 0, middle.width);
    }
    // Vertical first: the columns the horizontal pass will use.
    const int xbox_first = horizontal.start.front();
    const int xbox_last = horizontal.start.back() + horizontal.count.back();
    RgbImage middle =
        vertical_pass(picture, vertical, xbox_first, xbox_last - xbox_first);
    if (!need_horizontal) return middle;
    for (int& start : horizontal.start) start -= xbox_first;
    return horizontal_pass(middle, horizontal, 0, middle.height);
}

StoredChips read_chip_file(const std::filesystem::path& file) {
    StoredChips out;
    std::ifstream in(file, std::ios::binary);
    if (!in) return out;
    const std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
    // A broken file is read past.
    if (bytes.size() < 16 || std::memcmp(bytes.data(), kMagic, 8) != 0) {
        return out;
    }
    if (get_u32(bytes, 8) != static_cast<std::uint32_t>(kChipStorePx)) {
        return out;
    }
    const size_t count = get_u32(bytes, 12);
    if (bytes.size() != 16 + count * 8 + count * kChipSize) return out;
    out.centres.reserve(count);
    out.chips.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        out.centres.emplace_back(
            static_cast<std::int32_t>(get_u32(bytes, 16 + i * 8)),
            static_cast<std::int32_t>(get_u32(bytes, 20 + i * 8)));
    }
    const size_t pixels = 16 + count * 8;
    for (size_t i = 0; i < count; ++i) {
        const auto* first = reinterpret_cast<const std::uint8_t*>(
            bytes.data() + pixels + i * kChipSize);
        out.chips.emplace_back(first, first + kChipSize);
    }
    return out;
}

ChipStore::ChipStore(std::filesystem::path root, DisplayLookup display,
                     SnippetBatchReader reader)
    : root_(std::move(root)),
      display_(std::move(display)),
      reader_(reader ? std::move(reader)
                     : SnippetBatchReader(read_label_snippets)) {}

void ChipStore::set_display_lookup(DisplayLookup display) {
    display_ = std::move(display);
}

std::string ChipStore::file_name(const std::string& image_path,
                                 int chip_size,
                                 const DisplaySettings& settings) {
    // json.dumps([normcase(abspath(path)), chip_size, INPUT_PX,
    // display.to_dict(), PIXEL_RULE], sort_keys=True), hashed.
    Json key = Json::array();
    key.push_back(path_key(image_path));
    key.push_back(chip_size);
    key.push_back(kChipStorePx);
    key.push_back(with_sorted_keys(settings.to_json()));
    key.push_back(kChipStorePixelRule);
    const std::string digest =
        sha256_hex(dump_python(key, std::nullopt, true)).substr(0, 24);
    return stem(image_path) + "-" + digest + kExtension;
}

std::filesystem::path ChipStore::file_for(const std::string& image_path,
                                          int chip_size) const {
    const DisplaySettings settings =
        display_ ? display_(image_path) : DisplaySettings{};
    return root_ / from_utf8(file_name(image_path, chip_size, settings));
}

std::vector<std::optional<ChipBytes>> ChipStore::fetch(
    const std::vector<ChipPlace>& places, int chip_size,
    const LearnProgress& progress, const LearnStop& stop) {
    return fetch(places, chip_size, progress, stop, true);
}

std::vector<std::optional<ChipBytes>> ChipStore::fetch(
    const std::vector<ChipPlace>& places, int chip_size,
    const LearnProgress& progress, const LearnStop& stop, bool save_new) {
    // Places by image, in the order an image first comes.
    std::vector<std::string> order;
    std::map<std::string, std::vector<size_t>> by_path;
    for (size_t i = 0; i < places.size(); ++i) {
        auto [it, fresh] = by_path.try_emplace(places[i].image_path);
        if (fresh) order.push_back(places[i].image_path);
        it->second.push_back(i);
    }
    std::vector<std::optional<ChipBytes>> out(places.size());
    const auto total = static_cast<std::int64_t>(places.size());
    std::int64_t counted = 0;
    std::mutex said_lock;
    const auto say = [&](const std::string& text, std::int64_t done) {
        if (!progress) return;
        std::lock_guard hold(said_lock);
        progress(text, done, total);
    };
    // Each image's settings and file, found here on the calling thread.
    struct Job {
        std::string path;
        DisplaySettings settings;
        std::filesystem::path file;
    };
    std::vector<Job> jobs;
    for (const std::string& path : order) {
        Job job{path, display_ ? display_(path) : DisplaySettings{}, {}};
        job.file = root_ / from_utf8(file_name(path, chip_size, job.settings));
        jobs.push_back(std::move(job));
    }

    const auto one_image = [&](const Job& job) {
        const std::vector<size_t>& items = by_path.at(job.path);
        std::map<Centre, ChipBytes> saved;
        {
            std::lock_guard hold(lock_);
            saved = load(job.file);
        }
        struct Missing {
            size_t index;
            Centre key;
        };
        std::vector<Missing> missing;
        for (const size_t i : items) {
            const Centre key{
                static_cast<std::int32_t>(python_round_int(places[i].pixel_x)),
                static_cast<std::int32_t>(python_round_int(places[i].pixel_y))};
            const auto found = saved.find(key);
            if (found != saved.end()) {
                out[i] = found->second;
            } else {
                missing.push_back({i, key});
            }
        }
        std::map<Centre, ChipBytes> fresh;
        if (!missing.empty()) {
            std::vector<std::optional<RgbImage>> arrays;
            for (size_t start = 0; start < missing.size();
                 start += kChipStoreChunk) {
                if (stop && stop()) throw LearnCancelled();
                const size_t end =
                    std::min(missing.size(), start + kChipStoreChunk);
                std::vector<std::pair<double, double>> centres;
                for (size_t m = start; m < end; ++m) {
                    const ChipPlace& place = places[missing[m].index];
                    centres.emplace_back(place.pixel_x, place.pixel_y);
                }
                auto read = reader_(job.path, centres, chip_size, job.settings);
                read.resize(centres.size());
                for (auto& picture : read) arrays.push_back(std::move(picture));
                std::lock_guard hold(lock_);
                read_ += static_cast<std::int64_t>(centres.size());
            }
            for (size_t m = 0; m < missing.size(); ++m) {
                if (!arrays[m]) continue;
                RgbImage scaled = resize_box(*arrays[m], kChipStorePx);
                ChipBytes chip = std::move(scaled.rgb);
                fresh[missing[m].key] = chip;
                out[missing[m].index] = std::move(chip);
            }
            if (save_new && !fresh.empty()) {
                std::lock_guard hold(lock_);
                std::map<Centre, ChipBytes> latest = load(job.file);
                for (auto& [key, chip] : fresh) latest[key] = chip;
                save(job.file, latest);
            }
        }
        std::int64_t done = 0;
        {
            std::lock_guard hold(lock_);
            counted += static_cast<std::int64_t>(items.size());
            done = counted;
        }
        say("Reading chips (" + std::to_string(missing.size()) + " of " +
                std::to_string(items.size()) + " new from " +
                base_name(job.path) + ")",
            done);
    };

    say("Reading chips", 0);
    std::vector<std::function<void()>> tasks;
    for (const Job& job : jobs) tasks.push_back([&one_image, &job] { one_image(job); });
    run_across(tasks, kChipStoreWorkers);
    return out;
}

std::vector<std::filesystem::path> ChipStore::files() const {
    std::vector<std::filesystem::path> out;
    std::error_code error;
    if (!std::filesystem::is_directory(root_, error)) return out;
    for (const auto& entry :
         std::filesystem::directory_iterator(root_, error)) {
        const std::string name = to_utf8(entry.path().filename());
        if (name.size() < 6 || !name.ends_with(kExtension) ||
            name.ends_with(kTmpTail)) {
            continue;
        }
        out.push_back(entry.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::uint64_t ChipStore::size_bytes() const {
    std::uint64_t total = 0;
    for (const auto& file : files()) {
        std::error_code error;
        const auto size = std::filesystem::file_size(file, error);
        if (!error) total += size;
    }
    return total;
}

std::int64_t ChipStore::count() const {
    std::int64_t total = 0;
    for (const auto& file : files()) {
        total += static_cast<std::int64_t>(read_chip_file(file).centres.size());
    }
    return total;
}

int ChipStore::clear() {
    const auto all = files();
    for (const auto& file : all) {
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
    }
    return static_cast<int>(all.size());
}

std::string ChipStore::describe() const {
    const std::int64_t n = count();
    const std::string where = to_utf8(root_.lexically_normal().make_preferred());
    if (n == 0) return "No snippets saved yet (" + where + ").";
    const double mb = static_cast<double>(size_bytes()) / 1e6;
    const std::string size =
        mb < 10 ? python_fixed(mb, 1) + " MB" : python_fixed(mb, 0) + " MB";
    return python_grouped(n) + " snippet" + (n == 1 ? "" : "s") + " saved, " +
           size + ", in " + where + ".";
}

std::int64_t ChipStore::chips_read() const {
    std::lock_guard hold(lock_);
    return read_;
}

}  // namespace geolabeller::raster
