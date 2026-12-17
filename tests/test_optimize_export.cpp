// Export > Optimized GeoTIFFs against what the Python app wrote for the
// same images (tests/oracle/make_optimize_export_fixtures.py). The images
// are written here from the fixture's recipes; a copy is compared by what
// it holds once read back, pixels and overviews by SHA-256.
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/paths.h"
#include "json_compare.h"
#include "raster/optimize_export.h"
#include "raster_fixture.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using raster::OptimizeOptions;
using raster::OptimizeResult;

namespace {

const Json& cases() {
    static const Json loaded =
        read_json(std::string(GEOLABELLER_FIXTURES) +
                  "/optimize_export/cases.json");
    return loaded;
}

// "\" for "/", and each "\" doubled: a folder as Python's repr() has it.
std::string native(std::string text, bool doubled) {
    std::string out;
    for (const char c : text) {
        if (c == '/') {
            out += doubled ? "\\\\" : "\\";
        } else {
            out += c;
        }
    }
    return out;
}

struct World {
    std::string src;
    std::string out;
    Tokens tokens;
};

// The test images, written once, and the folder the copies go to.
const World& world() {
    static const World made = [] {
        World w;
        w.src = work_folder("optimize/src");
        w.out = work_folder("optimize/out");
        for (const Json& image : cases()["images"]) {
            write_image(image["recipe"], w.src);
        }
        std::ofstream junk(from_utf8(w.src + "/junk.tif"), std::ios::binary);
        junk << "not a TIFF at all";
        for (const auto& [token, folder] :
             {std::pair<std::string, std::string>{"{SRC}", w.src},
              std::pair<std::string, std::string>{"{OUT}", w.out}}) {
            w.tokens.emplace_back(token, folder);
            w.tokens.emplace_back(token, native(folder, true));
            w.tokens.emplace_back(token, native(folder, false));
        }
        return w;
    }();
    return made;
}

// A text of this run in the oracle's words: its folders by their tokens.
std::string tokenised(const std::string& text) {
    const World& w = world();
    // The longest spelling of a folder first.
    Tokens order;
    for (const int form : {1, 2, 0}) {
        for (size_t i = static_cast<size_t>(form); i < w.tokens.size();
             i += 3) {
            order.push_back(w.tokens[i]);
        }
    }
    return as_tokens(text, order);
}

OptimizeOptions options_of(const Json& json) {
    OptimizeOptions options;
    options.overviews = json["overviews"].get<std::vector<std::int64_t>>();
    const std::string resampling = json["resampling"].get<std::string>();
    for (const raster::ResamplingChoice& choice : raster::kResamplingChoices) {
        if (resampling == raster::resampling_name(choice.value)) {
            options.resampling = choice.value;
        }
    }
    options.compress = json["compress"].get<std::string>();
    options.blocksize = json["blocksize"].get<int>();
    options.overwrite = json["overwrite"].get<bool>();
    return options;
}

std::string result_name(OptimizeResult result) {
    switch (result) {
        case OptimizeResult::Done: return "done";
        case OptimizeResult::Skipped: return "skipped";
        case OptimizeResult::Cancelled: return "cancelled";
        case OptimizeResult::Failed: return "error";
    }
    return "?";
}

void copy_file(const std::string& from, const std::string& to) {
    std::filesystem::copy_file(
        from_utf8(from), from_utf8(to),
        std::filesystem::copy_options::overwrite_existing);
}

void flatten(const std::vector<raster::PreviewNode>& nodes, int depth,
             Json& rows) {
    for (const raster::PreviewNode& node : nodes) {
        Json row = Json::object();
        row["depth"] = depth;
        row["text"] = node.text;
        row["tooltip"] = node.tooltip;
        row["folder"] = node.folder;
        rows.push_back(row);
        flatten(node.children, depth + 1, rows);
    }
}

// The one place the two programs' GDAL do not agree: the Python app's
// (3.12.2) and this build's (3.12.4) give different cubic overviews beside
// NaN no-data. Measured on f32.tif, LZW, cubic, levels 2 and 4:
//
//   level 2 (95 x 75): 76 cells are no data in Python's copy and numbers
//     here, all within 2 cells of the no-data patch; every other cell is
//     the same to the bit.
//   level 4 (48 x 38): 115 such cells and 4 that are numbers in both and
//     differ (by up to 1.75), all within 3 cells of the patch.
//
// A cell that is a number in Python's copy is never no data here. So the
// comparison is: no cell is no data here alone, every differing cell is
// that near a cell both have as no data, and there are no more of them
// than were measured.
void check_cubic_overviews(const std::string& copy, const Json& kept) {
    struct Measured {
        int differing;
        int reach;
    };
    constexpr Measured kMeasured[] = {{76, 2}, {119, 3}};
    const std::string bytes = [&kept] {
        std::ifstream in(from_utf8(std::string(GEOLABELLER_FIXTURES) +
                                   "/optimize_export/" +
                                   kept["file"].get<std::string>()),
                         std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }();
    size_t offset = 0;
    int level = 0;
    for (const Json& size : kept["sizes"]) {
        const int width = size[0].get<int>();
        const int height = size[1].get<int>();
        const size_t cells = static_cast<size_t>(width) * height;
        REQUIRE(offset + cells * sizeof(float) <= bytes.size());
        std::vector<float> theirs(cells);
        std::memcpy(theirs.data(), bytes.data() + offset,
                    cells * sizeof(float));
        offset += cells * sizeof(float);
        int w = 0;
        int h = 0;
        const std::vector<double> mine = band_values(copy, 1, level, &w, &h);
        REQUIRE(w == width);
        REQUIRE(h == height);
        const Measured measured = kMeasured[level];
        int differing = 0;
        int nodata_here_alone = 0;
        int far_from_nodata = 0;
        for (int row = 0; row < height; ++row) {
            for (int column = 0; column < width; ++column) {
                const size_t i = static_cast<size_t>(row) * width + column;
                const float a = static_cast<float>(mine[i]);
                const float b = theirs[i];
                if ((std::isnan(a) && std::isnan(b)) ||
                    std::memcmp(&a, &b, sizeof a) == 0) {
                    continue;
                }
                ++differing;
                if (std::isnan(a)) ++nodata_here_alone;
                bool near = false;
                for (int dr = -measured.reach; dr <= measured.reach; ++dr) {
                    for (int dc = -measured.reach; dc <= measured.reach;
                         ++dc) {
                        const int r = row + dr;
                        const int c = column + dc;
                        if (r < 0 || c < 0 || r >= height || c >= width) {
                            continue;
                        }
                        const size_t k = static_cast<size_t>(r) * width + c;
                        near = near || (std::isnan(theirs[k]) &&
                                        std::isnan(mine[k]));
                    }
                }
                if (!near) ++far_from_nodata;
            }
        }
        INFO("overview level " << level);
        CHECK(nodata_here_alone == 0);
        CHECK(far_from_nodata == 0);
        CHECK(differing <= measured.differing);
        ++level;
    }
}

}  // namespace

TEST_CASE("The optimize test images are the ones the oracle wrote",
          "[optimize_export][images]") {
    const World& w = world();
    for (const Json& image : cases()["images"]) {
        const std::string name = image["recipe"]["name"].get<std::string>();
        INFO(name);
        CHECK(differences(describe(w.src + "/" + name), image["describe"]) ==
              "");
    }
}

TEST_CASE("A path component is made safe as Python makes it",
          "[optimize_export][paths]") {
    for (const Json& pair : cases()["paths"]["sanitize"]) {
        INFO(pair[0].dump());
        CHECK(raster::sanitize_path_part(pair[0].get<std::string>()) ==
              pair[1].get<std::string>());
    }
}

TEST_CASE("A copy's path mirrors the layer's groups",
          "[optimize_export][paths]") {
    for (const Json& plan : cases()["paths"]["plan"]) {
        INFO(plan.dump());
        CHECK(raster::plan_output_path(plan["output_dir"].get<std::string>(),
                                       plan["group"].get<std::string>(),
                                       plan["file"].get<std::string>()) ==
              plan["path"].get<std::string>());
    }
}

TEST_CASE("Copies that would share a name get numbered ones",
          "[optimize_export][paths]") {
    for (const Json& plan : cases()["paths"]["plans"]) {
        INFO(plan.dump());
        std::vector<std::pair<std::string, std::string>> entries;
        for (const Json& entry : plan["entries"]) {
            entries.emplace_back(entry[0].get<std::string>(),
                                 entry[1].get<std::string>());
        }
        CHECK(raster::plan_output_paths(plan["output_dir"].get<std::string>(),
                                        entries) ==
              plan["paths"].get<std::vector<std::string>>());
    }
}

TEST_CASE("The pyramid levels box is read as Python reads it",
          "[optimize_export][dialog]") {
    for (const Json& pair : cases()["overviews"]) {
        INFO(pair.dump());
        CHECK(raster::parse_overviews(pair[0].get<std::string>()) ==
              pair[1].get<std::vector<std::int64_t>>());
    }
}

TEST_CASE("The optimize dialog says what the Python one says",
          "[optimize_export][dialog]") {
    const Json& dialog = cases()["dialog"];
    namespace text = raster::optimize_text;
    CHECK(dialog["title"] == text::kDialogTitle);
    const Json& labels = dialog["labels"];
    CHECK(labels[0] == text::kIntro);
    CHECK(labels[1] == text::kOutputDirectory);
    CHECK(labels[2] == text::kPyramidLevels);
    CHECK(labels[3] == text::kResampling);
    CHECK(labels[4] == text::kCompression);
    CHECK(labels[5] == text::kBlockSize);
    CHECK(labels[6] == raster::optimize_structure_heading(7));
    CHECK(dialog["placeholder"] == text::kOutputPlaceholder);
    CHECK(dialog["buttons"] ==
          Json::array({text::kBrowse, text::kCreate, text::kCancel}));
    CHECK(dialog["group"] == Json::array({text::kOptions}));
    CHECK(dialog["check"] == Json::array({text::kOverwrite}));
    CHECK(dialog["overview_text"] == raster::default_overviews_text());
    CHECK(dialog["default_overviews"]
              .get<std::vector<std::int64_t>>() ==
          raster::default_overviews());

    Json resampling_labels = Json::array();
    Json resampling_values = Json::array();
    for (const raster::ResamplingChoice& choice : raster::kResamplingChoices) {
        resampling_labels.push_back(choice.label);
        resampling_values.push_back(raster::resampling_name(choice.value));
    }
    CHECK(dialog["resampling"] == resampling_labels);
    CHECK(dialog["resampling_values"] == resampling_values);
    CHECK(dialog["resampling_default"] == raster::kResamplingChoices[0].label);
    Json compression_labels = Json::array();
    Json compression_values = Json::array();
    for (const raster::CompressionChoice& choice :
         raster::kCompressionChoices) {
        compression_labels.push_back(choice.label);
        compression_values.push_back(choice.value);
    }
    CHECK(dialog["compression"] == compression_labels);
    CHECK(dialog["compression_values"] == compression_values);
    CHECK(dialog["compression_default"] ==
          raster::kCompressionChoices[0].label);
    Json blocks = Json::array();
    for (const int size : raster::kBlockSizeChoices) {
        blocks.push_back(std::to_string(size));
    }
    CHECK(dialog["blocks"] == blocks);
    CHECK(dialog["block_default"] ==
          std::to_string(raster::kDefaultBlockSize));
    const OptimizeOptions defaults;
    CHECK(defaults.blocksize == raster::kDefaultBlockSize);
    CHECK(defaults.overwrite == dialog["overwrite_default"].get<bool>());
    CHECK(defaults.overviews == raster::default_overviews());
    CHECK(defaults.compress == raster::kCompressionChoices[0].value);
    CHECK(defaults.resampling == raster::kResamplingChoices[0].value);

    // Create is enabled once a folder is named.
    CHECK(raster::optimize_output_dir("").empty() ==
          !dialog["ok_enabled_empty"].get<bool>());
    CHECK(raster::optimize_output_dir("  ").empty() ==
          !dialog["ok_enabled_blank"].get<bool>());
    CHECK(raster::optimize_output_dir(
              dialog["output_dir_of"][0].get<std::string>()) ==
          dialog["output_dir_of"][1].get<std::string>());

    CHECK(dialog["no_layers"]["title"] == text::kBoxTitle);
    CHECK(dialog["no_layers"]["text"] == text::kNoLayers);
    CHECK(std::string(text::kChooseFolderTitle) == "Select Output Directory");
    CHECK(std::string(text::kProgressTitle) ==
          "Creating Optimized GeoTIFFs");
    CHECK(std::string(text::kPreparing) == "Preparing...");
}

TEST_CASE("The dialog's preview shows the folders and names to be made",
          "[optimize_export][dialog]") {
    for (const Json& preview : cases()["previews"]) {
        INFO(preview["infos"].dump());
        std::vector<raster::OptimizeLayer> layers;
        for (const Json& info : preview["infos"]) {
            raster::OptimizeLayer layer;
            layer.file_path = info["file_path"].get<std::string>();
            if (info.contains("group_path") &&
                info["group_path"].is_string()) {
                layer.group_path = info["group_path"].get<std::string>();
            }
            layers.push_back(layer);
        }
        Json rows = Json::array();
        flatten(raster::optimize_preview(layers), 0, rows);
        CHECK(differences(rows, preview["rows"]) == "");
        CHECK(raster::optimize_structure_heading(layers.size()) ==
              preview["heading"].get<std::string>());
    }
}

TEST_CASE("An optimized copy holds what the Python app's copy holds",
          "[optimize_export][convert]") {
    WINDOWS_MESSAGES();
    const World& w = world();
    for (const Json& entry : cases()["conversions"]) {
        const std::string source = entry["source"].get<std::string>();
        const std::string folder =
            w.out + "/" + entry["folder"].get<std::string>();
        const std::string dest =
            folder + "/" + entry["dest"].get<std::string>();
        INFO(entry["folder"].get<std::string>()
             << " " << source << " " << entry["options"].dump() << " cancel at "
             << entry["cancel_at"].dump());
        std::filesystem::create_directories(from_utf8(folder));
        const std::string setup =
            entry["setup"].is_string() ? entry["setup"].get<std::string>() : "";
        if (setup == "old_copy") {
            copy_file(w.src + "/tiny.tif", dest);
        } else if (setup == "parent_is_file") {
            const std::string first = entry["dest"].get<std::string>();
            std::ofstream blocker(
                from_utf8(folder + "/" + first.substr(0, first.find('/'))));
            blocker << "in the way";
        } else if (setup == "dest_is_folder") {
            std::filesystem::create_directories(from_utf8(dest));
        }

        int checks = 0;
        const int cancel_at =
            entry["cancel_at"].is_null() ? 0 : entry["cancel_at"].get<int>();
        std::function<bool()> cancel;
        if (cancel_at != 0) {
            cancel = [&checks, cancel_at]() { return ++checks >= cancel_at; };
        }
        std::string error;
        const OptimizeResult result = raster::optimize_geotiff(
            w.src + "/" + source, dest, options_of(entry["options"]), cancel,
            &error);
        CHECK(result_name(result) == entry["result"].get<std::string>());
        if (entry.contains("error")) {
            CHECK(tokenised(error) == entry["error"].get<std::string>());
        }
        if (cancel_at != 0) CHECK(checks == entry["checks"].get<int>());
        CHECK(files_under(folder) ==
              entry["left"].get<std::vector<std::string>>());
        if (!entry["describe"].is_null()) {
            REQUIRE(std::filesystem::is_regular_file(from_utf8(dest)));
            Json mine = describe(dest);
            if (entry.contains("overview_values")) {
                // Its overviews are compared cell by cell instead.
                const Json& theirs = entry["describe"]["overviews"];
                REQUIRE(mine["overviews"].size() == theirs.size());
                for (size_t i = 0; i < theirs.size(); ++i) {
                    mine["overviews"][i]["pixels"] = theirs[i]["pixels"];
                    mine["overviews"][i]["mask"] = theirs[i]["mask"];
                }
                check_cubic_overviews(dest, entry["overview_values"]);
            }
            CHECK(differences(mine, entry["describe"]) == "");
            // Classic TIFF or BigTIFF, as Python's copy is.
            std::ifstream file(from_utf8(dest), std::ios::binary);
            char magic[4] = {0, 0, 0, 0};
            file.read(magic, 4);
            const Json mine_magic = {static_cast<unsigned char>(magic[0]),
                                     static_cast<unsigned char>(magic[1]),
                                     static_cast<unsigned char>(magic[2]),
                                     static_cast<unsigned char>(magic[3])};
            CHECK(mine_magic == entry["magic"]);
        }
    }
}

TEST_CASE("The images are optimized in turn, as the Python worker does",
          "[optimize_export][worker]") {
    WINDOWS_MESSAGES();
    const World& w = world();
    for (const Json& run : cases()["workers"]) {
        const std::string folder =
            w.out + "/" + run["folder"].get<std::string>();
        INFO(run["folder"].get<std::string>());
        std::filesystem::create_directories(from_utf8(folder));
        std::vector<raster::OptimizeTask> tasks;
        for (const Json& task : run["tasks"]) {
            tasks.push_back(
                {with_tokens(task[0].get<std::string>(), w.tokens),
                 with_tokens(task[1].get<std::string>(), w.tokens)});
        }
        for (const Json& position : run["existing"]) {
            copy_file(w.src + "/tiny.tif",
                      tasks[position.get<size_t>()].destination);
        }
        const int cancel_before = run["cancel_before"].is_null()
                                      ? -1
                                      : run["cancel_before"].get<int>();
        bool pressed = false;
        Json progress = Json::array();
        Json labels = Json::array();
        const raster::OptimizeSummary summary = raster::optimize_all(
            tasks, options_of(run["options"]),
            [&](int index, int total, const std::string& name) {
                progress.push_back(Json::array({index, total, name}));
                labels.push_back(
                    raster::optimize_progress_text(index, total, name));
                if (index == cancel_before) pressed = true;
            },
            [&pressed]() { return pressed; });
        CHECK(differences(progress, run["progress"]) == "");
        CHECK(differences(labels, run["labels"]) == "");
        CHECK(summary.done == run["done"].get<int>());
        CHECK(summary.skipped == run["skipped"].get<int>());
        CHECK(summary.cancelled == run["cancelled"].get<bool>());
        Json errors = Json::array();
        for (const raster::OptimizeError& error : summary.errors) {
            errors.push_back(Json::array(
                {tokenised(error.source), tokenised(error.reason)}));
        }
        CHECK(differences(errors, run["errors"]) == "");
        CHECK(files_under(folder) ==
              run["left"].get<std::vector<std::string>>());
        CHECK(tokenised(raster::optimize_summary_text(summary)) ==
              run["message"].get<std::string>());
        CHECK(raster::optimize_summary_is_warning(summary) ==
              (run["kind"] == "warning"));
        CHECK(raster::optimize_status_text(summary) ==
              run["note"].get<std::string>());
        CHECK(run["title"] == raster::optimize_text::kBoxTitle);
    }
}

TEST_CASE("The end of an optimize run is summed up in Python's words",
          "[optimize_export][worker]") {
    for (const Json& expected : cases()["summaries"]) {
        INFO(expected.dump());
        raster::OptimizeSummary summary;
        summary.done = expected["done"].get<int>();
        summary.skipped = expected["skipped"].get<int>();
        summary.cancelled = expected["cancelled"].get<bool>();
        for (int i = 0; i < expected["errors"].get<int>(); ++i) {
            summary.errors.push_back(
                {"C:/in/e" + std::to_string(i) + ".tif",
                 "reason " + std::to_string(i)});
        }
        CHECK(raster::optimize_summary_text(summary) ==
              expected["message"].get<std::string>());
        CHECK(raster::optimize_summary_is_warning(summary) ==
              (expected["kind"] == "warning"));
        CHECK(raster::optimize_status_text(summary) ==
              expected["note"].get<std::string>());
    }
}
