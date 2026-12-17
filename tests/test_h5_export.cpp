// Export > HDF5 Dataset against what the Python app did with the same
// images, labels and settings (tests/oracle/make_h5_export_fixtures.py):
// the arithmetic, the pixels of a window, whole exports - new files,
// appends one onto the last and onto files only another tool writes -
// compared by what the file holds once read back (h5_describe.cpp, which
// reads through the HDF5 library and not through the export's code), and
// the main window's part.
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <hdf5.h>

#include "core/canonical_path.h"
#include "core/paths.h"
#include "core/platform.h"
#include "core/project.h"
#include "core/project_io.h"
#include "core/python_random.h"
#include "core/settings.h"
#include "core/sha256.h"
#include "fixture_values.h"
#include "h5_describe.h"
#include "json_compare.h"
#include "raster/h5_export.h"
#include "raster/h5_plan.h"
#include "raster/h5_writer.h"
#include "raster/source.h"
#include "raster/stretch.h"
#include "raster_fixture.h"
#include "view/h5_gather.h"
#include "view/scene.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using namespace geolabeller::raster;

namespace {

const Json& cases() {
    static const Json loaded = read_json(std::string(GEOLABELLER_FIXTURES) +
                                         "/h5_export/cases.json");
    return loaded;
}

std::string native(const std::string& text, bool doubled) {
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
    std::string seeds;
    Tokens put_in;      // a token to its folder
    Tokens taken_out;   // a folder, however it is written, to its token
};

const World& world() {
    static const World made = [] {
        World w;
        w.src = work_folder("h5/src");
        w.out = work_folder("h5/out");
        w.seeds = std::string(GEOLABELLER_FIXTURES) + "/h5_export/seeds";
        for (const Json& image : cases()["images"]) {
            write_image(image["recipe"], w.src);
        }
        std::ofstream junk(from_utf8(w.src + "/junk.tif"), std::ios::binary);
        junk << "not a TIFF at all";
        w.put_in = {{"{SRC}", w.src}, {"{OUT}", w.out}, {"{SEEDS}", w.seeds}};
        for (const bool doubled : {true, false}) {
            for (const auto& [token, folder] : w.put_in) {
                w.taken_out.emplace_back(token, native(folder, doubled));
            }
        }
        for (const auto& pair : w.put_in) w.taken_out.push_back(pair);
        return w;
    }();
    return made;
}

// HDF5 ends its "unable to open file" sentence with the flags it gave the
// system's open(), which each system numbers its own way: off Windows
// (where the expected sentences were made) they are not compared.
std::string without_open_flags(std::string text) {
#ifndef _WIN32
    const std::string key = "o_flags = ";
    for (size_t at = text.find(key); at != std::string::npos;
         at = text.find(key, at + key.size())) {
        size_t end = at + key.size();
        while (end < text.size() &&
               std::isxdigit(static_cast<unsigned char>(text[end]))) {
            ++end;
        }
        text.replace(at + key.size(), end - at - key.size(), "?");
    }
#endif
    return text;
}

Json without_open_flags(const Json& value) {
    return Json::parse(without_open_flags(value.dump()));
}

std::string tokenised(const std::string& text) {
    return as_tokens(text, world().taken_out);
}

std::string untokenised(const std::string& text) {
    return with_tokens(text, world().put_in);
}

// -- the fixture's inputs ---------------------------------------------------------

Label label_of(const Json& entry) {
    Label label;
    label.id = entry["id"].get<LabelId>();
    label.class_name = entry["class_name"].get<std::string>();
    label.pixel_x = number_of(entry["pixel_x"]);
    label.pixel_y = number_of(entry["pixel_y"]);
    label.object_id = entry.value("object_id", std::string());
    label.confidence = entry.value("confidence", 0);
    if (entry.contains("px_rad")) {
        label.orientation_px_rad = optional_number(entry["px_rad"]);
    }
    if (entry.contains("deg")) {
        label.orientation_deg = optional_number(entry["deg"]);
    }
    label.orientation_derived = entry.value("derived", false);
    label.masks = entry.value("masks", Json::array());
    return label;
}

std::vector<ExportImage> requests_of(const Json& spec) {
    std::vector<ExportImage> out;
    for (const Json& item : spec) {
        ExportImage image;
        for (const Json& entry : item.value("labels", Json::array())) {
            image.labels.push_back(label_of(entry));
        }
        for (const Json& entry : item.value("protect", Json::array())) {
            const LabelId id = entry["id"].get<LabelId>();
            bool found = false;
            for (const Label& exported : image.labels) {
                if (exported.id == id) {
                    image.protect.push_back(exported);
                    found = true;
                    break;
                }
            }
            if (!found) image.protect.push_back(label_of(entry));
        }
        const std::string path = item["path"].get<std::string>();
        if (!path.empty() && path[0] != '{') {
            image.path = world().src + "/" + path;
        } else {
            image.path = untokenised(path);
        }
        image.examples_only = item.value("examples_only", false);
        image.location = item.value("location", std::string());
        image.src_width = item.value("src_width", 0);
        image.src_height = item.value("src_height", 0);
        out.push_back(std::move(image));
    }
    return out;
}

H5Options options_of(const Json& options) {
    H5Options out;
    out.height = options["height"].get<int>();
    out.width = options["width"].get<int>();
    out.overlap = options["overlap"].get<double>();
    out.channels = options["channels"].get<int>();
    out.pixel_dtype = options["pixel_dtype"].get<std::string>();
    out.split_value = options["split_value"].get<int>();
    out.chunk = options["chunk"].get<int>();
    out.positive_offset = options["positive_offset"].get<int>();
    out.compression = options["compression"].is_null()
                          ? std::string()
                          : options["compression"].get<std::string>();
    out.examples_scope = options["examples_scope"].get<std::string>();
    out.negatives_scope = options["negatives_scope"].get<std::string>();
    out.object_ids = options["object_ids"].get<std::vector<std::string>>();
    out.split_negatives = options["split_negatives"].get<bool>();
    for (size_t i = 0; i < 3; ++i) {
        out.negative_ratio[i] = options["negative_ratio"][i].get<double>();
    }
    if (options.contains("classes")) {
        out.classes = options["classes"].get<std::vector<std::string>>();
    }
    return out;
}

// -- what the C++ gives, in the oracle's words -----------------------------------

Json options_json(const H5Options& options, bool with_classes) {
    Json out = Json::object();
    out["height"] = options.height;
    out["width"] = options.width;
    out["overlap"] = options.overlap;
    out["channels"] = options.channels;
    out["pixel_dtype"] = options.pixel_dtype;
    out["split_value"] = options.split_value;
    out["chunk"] = options.chunk;
    out["positive_offset"] = options.positive_offset;
    out["compression"] = options.compression.empty()
                             ? Json(nullptr)
                             : Json(options.compression);
    out["examples_scope"] = options.examples_scope;
    out["negatives_scope"] = options.negatives_scope;
    out["object_ids"] = options.object_ids;
    out["split_negatives"] = options.split_negatives;
    out["negative_ratio"] = Json::array({options.negative_ratio[0],
                                         options.negative_ratio[1],
                                         options.negative_ratio[2]});
    if (with_classes) out["classes"] = options.classes;
    return out;
}

Json settings_json(const std::optional<H5Settings>& settings) {
    if (!settings) return nullptr;
    Json out = Json::object();
    if (!settings->dataset) {
        // No dataset: the refusal is all Python's dict holds.
        out["refusal"] = settings->refusal;
        return out;
    }
    out["height"] = settings->height;
    out["width"] = settings->width;
    out["channels"] = settings->channels;
    out["chunk"] = settings->chunk;
    out["compression"] = settings->compression.empty()
                             ? Json(nullptr)
                             : Json(settings->compression);
    out["pixel_dtype"] = settings->pixel_dtype;
    if (settings->overlap) out["overlap"] = *settings->overlap;
    if (settings->split_negatives) {
        out["split_negatives"] = *settings->split_negatives;
    }
    if (settings->negative_ratio) {
        out["negative_ratio"] = *settings->negative_ratio;
    }
    if (settings->positive_offset) {
        out["positive_offset"] = *settings->positive_offset;
    }
    if (!settings->refusal.empty()) out["refusal"] = settings->refusal;
    return out;
}

Json summary_json(const H5ExportResult& result) {
    if (result.failed()) return nullptr;
    const auto pairs = [](const auto& problems) {
        Json out = Json::array();
        for (const auto& [path, why] : problems) {
            out.push_back(Json::array({tokenised(path), tokenised(why)}));
        }
        return out;
    };
    Json out = Json::object();
    out["total"] = result.total;
    out["path"] = tokenised(result.path);
    out["cancelled"] = result.cancelled;
    out["errors"] = pairs(result.errors);
    out["skipped_masks"] = pairs(result.skipped_masks);
    out["added_classes"] = result.added_classes;
    out["dropped_classes"] = result.dropped_classes;
    out["split_negatives"] = result.split_negatives;
    out["negative_counts"] = Json::array({result.negative_counts[0],
                                          result.negative_counts[1],
                                          result.negative_counts[2]});
    out["excluded"] = result.excluded;
    return out;
}

Json message_json(const view::H5Finished& finished) {
    Json box = Json::array();
    if (!finished.notice.empty()) {
        box.push_back({{"kind", finished.notice.warning ? "warning"
                                                        : "information"},
                       {"title", view::kH5Title},
                       {"text", tokenised(finished.notice.text)}});
    }
    Json status = Json::array();
    if (!finished.status.empty()) status.push_back(tokenised(finished.status));
    return {{"box", box}, {"status", status}};
}

Json estimate_json(const std::optional<Estimate>& estimate) {
    if (!estimate) return nullptr;
    Json spread = Json::array();
    for (const auto& [name, count] : estimate->per_class) {
        spread.push_back(Json::array({name, count}));
    }
    Json out = Json::object();
    out["examples"] = estimate->examples;
    out["negatives"] = estimate->negatives;
    out["total"] = estimate->total;
    out["per_class"] = spread;
    out["bytes"] = estimate->bytes;
    return out;
}

Json request_json(const ExportImage& image) {
    Json labels = Json::array();
    for (const Label& label : image.labels) labels.push_back(label.id);
    Json protect = Json::array();
    for (const Label& label : image.protect) protect.push_back(label.id);
    Json out = Json::object();
    out["path"] = tokenised(image.path);
    out["labels"] = labels;
    out["examples_only"] = image.examples_only;
    out["location"] = image.location;
    out["protect"] = protect;
    out["src_width"] = image.src_width;
    out["src_height"] = image.src_height;
    return out;
}

Json requests_json(const std::vector<ExportImage>& images) {
    Json out = Json::array();
    for (const ExportImage& image : images) out.push_back(request_json(image));
    return out;
}

Json counts_json(const view::H5Counts& counts) {
    Json out = Json::object();
    out["unloaded_labelled"] = counts.unloaded_labelled;
    out["all"] = counts.all;
    out["visible"] = counts.visible;
    out["labelled_all"] = counts.labelled_all;
    out["labelled_visible"] = counts.labelled_visible;
    out["flagged_all"] = counts.flagged_all;
    out["flagged_visible"] = counts.flagged_visible;
    return out;
}

Json selection_json(const std::optional<view::H5Selection>& selection) {
    if (!selection) return nullptr;
    Json classes = Json::object();
    for (const auto& [name, count] : selection->classes) classes[name] = count;
    Json out = Json::object();
    out["ids"] = selection->ids;
    out["instances"] = selection->instances;
    out["instances_visible"] = selection->instances_visible;
    out["instances_unloaded"] = selection->instances_unloaded;
    out["classes"] = classes;
    return out;
}

// The memory as the Python app's dict holds it: an object export moved
// the three scope settings it carried over to the end.
Json remembered_json(const std::optional<view::H5Remembered>& memory,
                     bool from_object) {
    if (!memory) return Json::object();
    H5Options options = memory->options;
    Json out = options_json(options, false);
    out.erase("examples_scope");
    out.erase("negatives_scope");
    out.erase("split_negatives");
    Json ordered = Json::object();
    for (const auto& [key, item] : out.items()) {
        if (!from_object && key == "object_ids" && memory->examples_scope) {
            ordered["examples_scope"] = *memory->examples_scope;
            ordered["negatives_scope"] = *memory->negatives_scope;
        }
        if (!from_object && key == "negative_ratio" &&
            memory->split_negatives) {
            ordered["split_negatives"] = *memory->split_negatives;
        }
        ordered[key] = item;
    }
    ordered["out_path"] = tokenised(memory->out_path);
    if (from_object) {
        if (memory->examples_scope) {
            ordered["examples_scope"] = *memory->examples_scope;
        }
        if (memory->negatives_scope) {
            ordered["negatives_scope"] = *memory->negatives_scope;
        }
        if (memory->split_negatives) {
            ordered["split_negatives"] = *memory->split_negatives;
        }
    }
    return ordered;
}

std::string bytes_digest(const std::vector<std::uint8_t>& bytes) {
    return sha256_hex(std::string_view(
        reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

std::string floats_digest(const std::vector<float>& values) {
    return sha256_hex(std::string_view(
        reinterpret_cast<const char*>(values.data()),
        values.size() * sizeof(float)));
}

std::string halves_digest(const std::vector<float>& values) {
    std::string bytes;
    for (const float v : values) {
        const std::uint16_t bits = half_bits(v);
        bytes += static_cast<char>(bits & 0xff);
        bytes += static_cast<char>(bits >> 8);
    }
    return sha256_hex(bytes);
}

void copy_file(const std::string& from, const std::string& to) {
    std::filesystem::copy_file(
        from_utf8(from), from_utf8(to),
        std::filesystem::copy_options::overwrite_existing);
}

// The sha256 of a file's bytes; "" when there is no file.
std::string file_digest(const std::string& path) {
    std::ifstream in(from_utf8(path), std::ios::binary);
    if (!in) return "";
    const std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
    return sha256_hex(bytes);
}

// The memory as the oracle's parse_last_options gives it, over the
// dialog's own defaults: every option, in one order.
Json memory_json(const view::H5Remembered& memory) {
    Json out = options_json(memory.options, false);
    out.erase("examples_scope");
    out.erase("negatives_scope");
    out.erase("split_negatives");
    out["out_path"] = memory.out_path;
    if (memory.examples_scope) out["examples_scope"] = *memory.examples_scope;
    if (memory.negatives_scope) {
        out["negatives_scope"] = *memory.negatives_scope;
    }
    if (memory.split_negatives) {
        out["split_negatives"] = *memory.split_negatives;
    }
    return out;
}

}  // namespace

TEST_CASE("The HDF5 export's test images are the ones the oracle wrote",
          "[h5]") {
    const World& w = world();
    for (const Json& image : cases()["images"]) {
        const std::string name = image["recipe"]["name"].get<std::string>();
        INFO(name);
        CHECK(differences(describe(w.src + "/" + name), image["describe"]) ==
              "");
    }
}

TEST_CASE("The HDF5 export's grid, crops and splits are Python's", "[h5]") {
    const Json& plan = cases()["plan"];
    for (const Json& c : plan["positions"]) {
        INFO(c.dump());
        CHECK(Json(snippet_positions(c["total"].get<std::int64_t>(),
                                     c["window"].get<std::int64_t>(),
                                     c["step"].get<std::int64_t>())) ==
              c["positions"]);
    }
    for (const Json& c : plan["steps"]) {
        INFO(c.dump());
        CHECK(grid_step(c["side"].get<int>(), c["overlap"].get<double>()) ==
              c["step"].get<std::int64_t>());
    }
    for (const Json& c : plan["positive_windows"]) {
        INFO(c.dump());
        std::vector<LabelPoint> points;
        for (const Json& p : c["points"]) {
            points.push_back({number_of(p[0]), number_of(p[1]),
                              p[2].get<int>(), p[3].get<std::string>()});
        }
        Json crops = Json::array();
        for (const Crop& crop : positive_windows(
                 points, c["image_width"].get<int>(),
                 c["image_height"].get<int>(), c["width"].get<int>(),
                 c["height"].get<int>(), c["offset"].get<int>())) {
            crops.push_back(Json::array({crop.x0, crop.y0, crop.class_index,
                                         crop.object_id, crop.owner}));
        }
        CHECK(differences(crops, c["crops"]) == "");
    }
    for (const Json& c : plan["bad_points"]) {
        INFO(c.dump());
        std::string error;
        try {
            positive_windows({{number_of(c["x"]), 3.0, 0, ""}}, 64, 48, 16,
                             16, 4);
        } catch (const std::invalid_argument& e) {
            error = e.what();
        }
        CHECK(Json(error.empty() ? Json(nullptr) : Json(error)) == c["error"]);
    }
    for (const Json& c : plan["excluded"]) {
        INFO(c.dump());
        std::vector<std::array<std::int64_t, 2>> positions;
        for (const Json& p : c["positions"]) {
            positions.push_back({p[0].get<std::int64_t>(),
                                 p[1].get<std::int64_t>()});
        }
        const auto xs = c["xs"].get<std::vector<std::int64_t>>();
        const auto ys = c["ys"].get<std::vector<std::int64_t>>();
        const auto mask = excluded_grid(positions, xs, ys,
                                        c["width"].get<int>(),
                                        c["height"].get<int>());
        Json rows = Json::array();
        for (size_t iy = 0; iy < ys.size(); ++iy) {
            Json row = Json::array();
            for (size_t ix = 0; ix < xs.size(); ++ix) {
                row.push_back(static_cast<int>(mask[iy * xs.size() + ix]));
            }
            rows.push_back(row);
        }
        CHECK(rows == c["excluded"]);
    }
    for (const Json& c : plan["pools"]) {
        INFO(c.dump());
        NumpyGenerator rng(c["seed"].get<std::uint64_t>());
        const std::array<double, 3> ratio = {c["ratio"][0].get<double>(),
                                             c["ratio"][1].get<double>(),
                                             c["ratio"][2].get<double>()};
        const auto pool =
            negative_split_pool(c["count"].get<std::int64_t>(), ratio, rng);
        Json values = Json::array();
        for (const auto v : pool) values.push_back(static_cast<int>(v));
        CHECK(values == c["pool"]);
        CHECK(std::to_string(rng.next_u64()) == c["next"].get<std::string>());
    }
    for (const Json& c : plan["halves"]) {
        INFO(c.dump());
        CHECK(half_bits(static_cast<float>(number_of(c["value"]))) ==
              c["bits"].get<int>());
    }
    CHECK(half_bits(std::numeric_limits<float>::quiet_NaN()) ==
          plan["half_nan"].get<int>());
}

TEST_CASE("The HDF5 export's estimate is Python's", "[h5]") {
    const Json& plan = cases()["plan"];
    for (const Json& c : plan["estimates"]) {
        INFO(c["set"].get<std::string>() + " " + c["pixel_dtype"].dump());
        const auto images = requests_of(c["requests"]);
        std::vector<std::string> names;
        if (!c["class_names"].is_null()) {
            names = c["class_names"].get<std::vector<std::string>>();
        }
        const auto estimate = estimate_export(
            images, c["width"].get<int>(), c["height"].get<int>(),
            c["overlap"].get<double>(), c["channels"].get<int>(),
            c["offset"].get<int>(), c["pixel_dtype"].get<std::string>(),
            c["class_names"].is_null() ? nullptr : &names);
        CHECK(differences(estimate_json(estimate), c["estimate"]) == "");
        if (estimate) CHECK(format_estimate(*estimate) == c["text"].get<std::string>());
    }
    for (const Json& c : plan["estimate_texts"]) {
        INFO(c.dump());
        Estimate estimate;
        estimate.total = c["estimate"]["total"].get<std::int64_t>();
        estimate.examples = c["estimate"]["examples"].get<std::int64_t>();
        estimate.negatives = c["estimate"]["negatives"].get<std::int64_t>();
        estimate.bytes = c["estimate"]["bytes"].get<std::int64_t>();
        for (const Json& pair : c["estimate"]["per_class"]) {
            estimate.per_class.emplace_back(pair[0].get<std::string>(),
                                            pair[1].get<std::int64_t>());
        }
        CHECK(format_estimate(estimate) == c["text"].get<std::string>());
    }
}

TEST_CASE("The HDF5 export cuts a window's pixels as Python does", "[h5]") {
    const World& w = world();
    for (const Json& c : cases()["windows"]) {
        INFO(c.dump().substr(0, 200));
        std::string error;
        auto source =
            Source::open(w.src + "/" + c["image"].get<std::string>(), &error);
        REQUIRE(source);
        const Json& at = c["window"];
        const Window window = {at[0].get<int>(), at[1].get<int>(),
                               at[2].get<int>(), at[3].get<int>()};
        const auto scaling = cached_band_scaling(*source, Stretch{});
        for (const int channels : {1, 3}) {
            std::int64_t nodata = -1;
            const auto bytes = h5_window_bytes(*source, window, channels,
                                               scaling.get(), nodata);
            const Json& expected = c["bytes" + std::to_string(channels)];
            if (expected.is_null()) {
                CHECK(!bytes);
            } else {
                REQUIRE(bytes);
                CHECK(Json::array({window.height, window.width, channels}) ==
                      expected["shape"]);
                CHECK(bytes_digest(*bytes) == expected["digest"].get<std::string>());
            }
            CHECK(nodata == c["nodata" + std::to_string(channels)].get<int>());
        }
        std::int64_t nodata = -1;
        const auto floats = h5_window_floats(*source, window, nodata);
        if (c["floats"].is_null()) {
            CHECK(!floats);
        } else {
            REQUIRE(floats);
            CHECK(floats_digest(*floats) == c["floats"]["digest"].get<std::string>());
            CHECK(halves_digest(*floats) == c["floats"]["half"].get<std::string>());
            CHECK(same_number(static_cast<double>((*floats)[0]),
                              number_of(c["floats"]["first"])));
        }
        CHECK(nodata == c["float_nodata"].get<int>());
    }
}

TEST_CASE("An HDF5 export writes the file the Python one writes", "[h5]") {
    const World& w = world();
    for (const Json& c : cases()["exports"]) {
        const std::string name = c["name"].get<std::string>();
        INFO(name);
        const std::string out_path = untokenised(c["out"].get<std::string>());
        const std::string start = c.value("start", std::string());
        if (start.rfind("seed:", 0) == 0) {
            copy_file(w.seeds + "/" + start.substr(5), out_path);
        } else if (start == "empty") {
            std::ofstream(from_utf8(out_path), std::ios::binary);
        }
        const std::string before = file_digest(out_path);
        const auto images = requests_of(c["requests"]);
        const H5Options options = options_of(c["options"]);
        const std::optional<std::int64_t> cancel_at =
            c.contains("cancel_at") && !c["cancel_at"].is_null()
                ? std::optional<std::int64_t>(c["cancel_at"].get<std::int64_t>())
                : std::nullopt;
        std::int64_t reads = 0;
        Json progress = Json::array();
        const auto result = run_h5_export(
            out_path, images, options,
            [&](int index, int total, std::int64_t samples) {
                progress.push_back(Json::array({index, total, samples}));
            },
            [&] {
                ++reads;
                return cancel_at && reads > *cancel_at;
            },
            c.value("seed", std::uint64_t{0}));

        CHECK(differences(summary_json(result), c["summary"]) == "");
        CHECK(without_open_flags(tokenised(result.error)) ==
              without_open_flags(c["error"].get<std::string>()));
        // A file refused is left exactly as it was found, to the byte: an
        // append refused for a class used to adopt the file's foreign
        // columns first (3.0.0).
        if (result.failed() && !before.empty()) {
            CHECK(file_digest(out_path) == before);
        }
        CHECK(progress == c["progress"]);
        CHECK(reads == c["reads"].get<std::int64_t>());
        CHECK(differences(
                  without_open_flags(message_json(view::h5_finished_message(
                      result, c.value("rejected", std::int64_t{0})))),
                  without_open_flags(c["message"])) == "");
        std::error_code ignored;
        const bool exists =
            std::filesystem::exists(from_utf8(out_path), ignored) &&
            std::filesystem::file_size(from_utf8(out_path), ignored) > 0;
        CHECK(differences(exists ? h5_describe(out_path) : Json(nullptr),
                          c["file"]) == "");
        CHECK(differences(settings_json(read_settings(out_path)),
                          c["settings"]) == "");
        // For tests/oracle/check_h5_from_cpp.py: a copy of every file this
        // wrote, as it stood after the case, for h5py and the Python app.
        if (const auto keep = environment_path("GEOLABELLER_H5_KEEP");
            keep && std::filesystem::exists(from_utf8(out_path), ignored)) {
            std::filesystem::copy_file(
                from_utf8(out_path), *keep / from_utf8(name + ".h5"),
                std::filesystem::copy_options::overwrite_existing);
        }
    }
}

TEST_CASE("An append keeps a foreign column's times, storage and attributes",
          "[h5]") {
    // A column another tool added with a limit on its length is made
    // growable for the append; it used to be made anew from its values
    // alone (3.0.0). The fixture's seeds carry no times - they would not be
    // the same twice - so a column that records them is made here.
    const World& w = world();
    const std::string out_path = w.out + "/foreign_times.h5";
    std::error_code ignored;
    std::filesystem::remove(from_utf8(out_path), ignored);
    H5Options options;
    options.height = 16;
    options.width = 16;
    options.channels = 1;
    options.classes = {"ship", kHardNegative};
    ExportImage image;
    image.path = w.src + "/gray8.tif";
    image.examples_only = true;
    Label label;
    label.id = 1;
    label.class_name = "ship";
    label.pixel_x = 20.0;
    label.pixel_y = 20.0;
    image.labels = {label};
    const H5ExportResult first =
        run_h5_export(out_path, {image}, options, {}, {}, std::uint64_t{0});
    REQUIRE(first.error == "");
    REQUIRE(first.total > 0);
    const auto rows = static_cast<hsize_t>(first.total);
    {
        const hid_t file = H5Fopen(out_path.c_str(), H5F_ACC_RDWR, H5P_DEFAULT);
        REQUIRE(file >= 0);
        const hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
        const hsize_t chunk[1] = {2};
        H5Pset_chunk(dcpl, 1, chunk);
        H5Pset_deflate(dcpl, 7);
        H5Pset_obj_track_times(dcpl, 1);
        H5Pset_attr_creation_order(dcpl,
                                   H5P_CRT_ORDER_TRACKED | H5P_CRT_ORDER_INDEXED);
        const hsize_t dims[1] = {rows};
        const hid_t space = H5Screate_simple(1, dims, dims);
        const hid_t column = H5Dcreate2(file, "foo", H5T_STD_I32LE, space,
                                        H5P_DEFAULT, dcpl, H5P_DEFAULT);
        REQUIRE(column >= 0);
        std::vector<std::int32_t> values(rows);
        for (size_t i = 0; i < values.size(); ++i) {
            values[i] = static_cast<std::int32_t>(100 + i);
        }
        H5Dwrite(column, H5T_NATIVE_INT32, H5S_ALL, H5S_ALL, H5P_DEFAULT,
                 values.data());
        for (const char* name : {"zeta", "alpha"}) {
            const hid_t scalar = H5Screate(H5S_SCALAR);
            const hid_t attribute = H5Acreate2(column, name, H5T_STD_I32LE,
                                               scalar, H5P_DEFAULT, H5P_DEFAULT);
            const std::int32_t value = name[0];
            H5Awrite(attribute, H5T_NATIVE_INT32, &value);
            H5Aclose(attribute);
            H5Sclose(scalar);
        }
        H5Dclose(column);
        H5Sclose(space);
        H5Pclose(dcpl);
        H5Fclose(file);
    }
    const Json before = h5_describe(out_path)["datasets"]["foo"];
    REQUIRE(before["times"].get<bool>());
    REQUIRE(before["maxshape"] == Json::array({rows}));

    image.labels[0].id = 2;
    image.labels[0].pixel_x = 30.0;
    const H5ExportResult second =
        run_h5_export(out_path, {image}, options, {}, {}, std::uint64_t{0});
    REQUIRE(second.error == "");
    REQUIRE(second.total > first.total);
    const Json after = h5_describe(out_path)["datasets"]["foo"];
    CHECK(after["times"].get<bool>());
    CHECK(after["maxshape"] == Json::array({-1}));
    CHECK(after["shape"] == Json::array({second.total}));
    CHECK(after["chunks"] == before["chunks"]);
    CHECK(after["filters"] == before["filters"]);
    CHECK(after["attr_order"] == before["attr_order"]);
    CHECK(after["attr_names"] == Json::array({"zeta", "alpha"}));
    CHECK(after["attrs"] == before["attrs"]);
    for (size_t i = 0; i < rows; ++i) {
        CHECK(after["values"][i] == before["values"][i]);
    }
}

TEST_CASE("The HDF5 export's memory is kept in the settings as Python keeps it",
          "[h5]") {
    const Json& kept = cases()["last_options"];
    CHECK(kept["key"].get<std::string>() == view::kH5LastOptionsKey);
    const H5Options defaults;
    size_t index = 0;
    for (const Json& c : kept["cases"]) {
        const std::string text = c["text"].get<std::string>();
        INFO(text);
        const Json& parsed = c["options"];
        const auto memory = view::h5_remembered_from_text(text);
        // Nothing the dialog takes: no memory, the dialog's own defaults.
        REQUIRE(memory.has_value() == !parsed.empty());
        ++index;
        if (!memory) continue;
        // The dialog's defaults with what Python read over them.
        view::H5Remembered plain;
        plain.options = defaults;
        Json expected = memory_json(plain);
        for (const auto& [key, item] : parsed.items()) expected[key] = item;
        Json got = memory_json(*memory);
        // One order for both: Python's dict is the stored text's.
        Json in_order = Json::object();
        for (const auto& [key, item] : expected.items()) {
            in_order[key] = got.contains(key) ? got[key] : Json("(missing)");
        }
        for (const auto& [key, item] : got.items()) {
            if (!in_order.contains(key)) in_order[key] = item;
        }
        CHECK(differences(in_order, expected) == "");
        // Written back, it reads the same; the two an export leaves are
        // spelt as Python spells them.
        const std::string again = view::h5_remembered_text(*memory);
        const auto reread = view::h5_remembered_from_text(again);
        REQUIRE(reread.has_value());
        CHECK(differences(memory_json(*reread), got) == "");
        if (index <= 2) CHECK(again == text);
    }

    // Kept in a settings file, a restart (the file read again) finds it;
    // it used to live in the window alone.
    const std::filesystem::path file =
        from_utf8(work_folder("h5/settings")) / "settings.json";
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    const auto first = view::h5_remembered_from_text(
        kept["cases"][0]["text"].get<std::string>());
    REQUIRE(first.has_value());
    {
        Settings before(file);
        CHECK(!view::h5_remembered_in(before).has_value());
        view::h5_remember(before, *first);
    }
    const Settings after(file);
    const auto found = view::h5_remembered_in(after);
    REQUIRE(found.has_value());
    CHECK(differences(memory_json(*found), memory_json(*first)) == "");
}

TEST_CASE("Files another tool wrote read as h5py reads them", "[h5]") {
    for (const Json& c : cases()["settings"]) {
        const std::string path = untokenised(c["path"].get<std::string>());
        INFO(c["path"].get<std::string>());
        CHECK(differences(settings_json(read_settings(path)),
                          c["settings"]) == "");
        if (!c["described"].is_null()) {
            CHECK(differences(h5_describe(path), c["described"]) == "");
        }
        CHECK(fixed_size_refusal(path) == c["refusal"].get<std::string>());
        // The note under a path the dialog reads no settings from.
        CHECK(existing_file_note(path) == c["note"].get<std::string>());
    }
}

TEST_CASE("The main window gathers an HDF5 export as Python's does", "[h5]") {
    const Json& g = cases()["gather"];
    const auto load = [&] {
        return project_from_json(Json::parse(untokenised(g["project"].dump())));
    };
    const Project project = load();
    std::vector<view::LayerInfo> layers;
    for (const Json& layer : g["layers"]) {
        layers.push_back({untokenised(layer["path"].get<std::string>()),
                          layer["visible"].get<bool>()});
    }

    CHECK(differences(counts_json(view::h5_counts(project, layers)),
                      g["counts"]) == "");
    CHECK(differences(counts_json(view::h5_counts(project, {})),
                      g["counts_none"]) == "");
    for (const view::LayerInfo& layer : layers) {
        INFO(layer.path);
        Json ids = Json::array();
        for (const Label& label : view::h5_labels_for(project, layer.path)) {
            ids.push_back(label.id);
        }
        CHECK(ids == g["labels_for"][tokenised(layer.path)]);
    }
    std::vector<std::string> paths;
    for (const view::LayerInfo& layer : layers) paths.push_back(layer.path);
    paths.push_back(world().src + "/unloaded_rejected.tif");
    CHECK(view::h5_rejected_on(project, paths) ==
          g["rejected_on"].get<std::int64_t>());

    for (const Json& c : g["selections"]) {
        INFO(c["ids"].dump());
        CHECK(differences(
                  selection_json(view::h5_selection(
                      project, layers,
                      c["ids"].get<std::vector<std::string>>())),
                  c["selection"]) == "");
    }
    for (const Json& c : g["scopes"]) {
        INFO(c["examples"].get<std::string>() + " / " +
             c["negatives"].get<std::string>() + " " + c["ids"].dump());
        CHECK(differences(
                  requests_json(view::h5_images_for(
                      project, layers, c["examples"].get<std::string>(),
                      c["negatives"].get<std::string>(),
                      c["ids"].get<std::vector<std::string>>())),
                  c["images"]) == "");
    }
    for (const Json& c : g["estimates"]) {
        INFO(c["options"].dump());
        CHECK(differences(estimate_json(view::h5_estimate(
                              project, layers, options_of(c["options"]))),
                          c["estimate"]) == "");
    }

    // _export_h5, flow by flow; the first five share one window's memory.
    std::optional<view::H5Remembered> memory;
    bool from_object = false;
    for (const Json& flow : g["flows"]) {
        const std::string name = flow["name"].get<std::string>();
        INFO(name);
        if (name == "no_images" || name == "no_layers" ||
            name == "reserved_class") {
            memory.reset();
            from_object = false;
        }
        Project here = load();
        std::vector<view::LayerInfo> loaded = layers;
        if (name == "no_images") {
            for (const char* image : {"gray8.tif", "f32.tif"}) {
                ImageEntry* entry =
                    here.image(canonical_path(world().src + "/" + image));
                REQUIRE(entry != nullptr);
                entry->hard_negative_source = false;
            }
        } else if (name == "no_layers") {
            loaded.clear();
        } else if (name == "reserved_class") {
            here.classes.push_back(kHardNegative);
        }
        const std::vector<std::string> object_ids =
            flow["object_ids"].is_null()
                ? std::vector<std::string>()
                : flow["object_ids"].get<std::vector<std::string>>();
        CHECK(differences(remembered_json(memory, from_object),
                          flow["before"]) == "");

        Json shown = Json::array();
        Json dialog = nullptr;
        Json started = nullptr;
        const view::H5Notice refusal = view::h5_refusal(here, loaded);
        if (!refusal.empty()) {
            shown.push_back(
                {{"kind", refusal.warning ? "warning" : "information"},
                 {"title", view::kH5Title},
                 {"text", refusal.text}});
        } else {
            const Json& answer = flow["answer"];
            std::optional<H5Options> chosen;
            if (!answer.is_null()) chosen = options_of(answer[1]);
            dialog = Json::object();
            dialog["counts"] = counts_json(view::h5_counts(here, loaded));
            dialog["defaults"] = remembered_json(memory, from_object);
            dialog["selection"] =
                selection_json(view::h5_selection(here, loaded, object_ids));
            dialog["estimate"] =
                chosen ? estimate_json(view::h5_estimate(here, loaded, *chosen))
                       : Json(nullptr);
            if (chosen) {
                const view::H5Start start = view::h5_prepare(
                    here, loaded, *chosen,
                    untokenised(answer[0].get<std::string>()), object_ids,
                    memory);
                if (!start.refusal.empty()) {
                    shown.push_back({{"kind", "information"},
                                     {"title", view::kH5Title},
                                     {"text", start.refusal}});
                } else {
                    started = Json::object();
                    started["out_path"] = answer[0];
                    started["images"] = requests_json(start.images);
                    started["options"] = options_json(start.options, true);
                    started["rejected"] = start.rejected;
                    memory = start.remembered;
                    from_object = !object_ids.empty();
                }
            }
        }
        CHECK(differences(shown, flow["shown"]) == "");
        CHECK(differences(dialog, flow["dialog"]) == "");
        CHECK(differences(started, flow["started"]) == "");
        CHECK(differences(remembered_json(memory, from_object),
                          flow["after"]) == "");
    }

    for (const Json& c : g["progress"]) {
        CHECK(view::h5_progress_text(c["index"].get<int>(),
                                     c["total"].get<int>(),
                                     c["samples"].get<std::int64_t>()) ==
              c["text"].get<std::string>());
    }
    for (const Json& c : g["messages"]) {
        INFO(c.dump());
        H5ExportResult result;
        if (c["result"].is_null()) {
            result.error = c["error"].get<std::string>();
        } else {
            const Json& r = c["result"];
            result.total = r["total"].get<std::int64_t>();
            result.path = r["path"].get<std::string>();
            result.cancelled = r["cancelled"].get<bool>();
            for (const Json& e : r["errors"]) {
                result.errors.emplace_back(e[0].get<std::string>(),
                                           e[1].get<std::string>());
            }
            for (const Json& e : r.value("skipped_masks", Json::array())) {
                result.skipped_masks.emplace_back(e[0].get<std::string>(),
                                                  e[1].get<std::string>());
            }
            result.added_classes =
                r["added_classes"].get<std::vector<std::string>>();
            result.dropped_classes =
                r["dropped_classes"].get<std::vector<std::string>>();
            result.split_negatives = r["split_negatives"].get<bool>();
            for (size_t i = 0; i < 3; ++i) {
                result.negative_counts[i] =
                    r["negative_counts"][i].get<std::int64_t>();
            }
            result.excluded = r["excluded"].get<std::int64_t>();
        }
        CHECK(differences(message_json(view::h5_finished_message(
                              result, c["rejected"].get<std::int64_t>())),
                          c["message"]) == "");
    }
}

TEST_CASE("The HDF5 export sees the layers as added, missing ones left out",
          "[h5]") {
    // The Python canvas's get_layer_infos walks _layer_order, which only
    // grows as layers are added (drawing order changes z, not it), and a
    // missing file never became a layer there.
    view::Scene scene;
    FileHeader header;
    header.width = 10;
    header.height = 10;
    const view::LayerId a = scene.add("D:/t/a.tif", "a", "g", header, true).id;
    const view::LayerId b = scene.add("D:/t/b.tif", "b", "g", header, false).id;
    const view::LayerId c = scene.add("D:/t/c.tif", "c", "g", header, true).id;
    scene.get(b)->missing = false;
    scene.get(c)->missing = true;
    scene.set_draw_order({b, a, c});
    const auto layers = view::h5_layer_infos(scene);
    REQUIRE(layers.size() == 2);
    CHECK(layers[0].path == "D:/t/a.tif");
    CHECK(layers[0].visible);
    CHECK(layers[1].path == "D:/t/b.tif");
    CHECK(!layers[1].visible);
}

TEST_CASE("The HDF5 export's dialog choices are Python's", "[h5]") {
    CHECK(split_choices().size() == 3);
    CHECK(std::string(split_choices()[1].first) == "Validate (1)");
    CHECK(channel_choices()[0].second == 3);
    CHECK(compression_choices()[0].second.empty());
    CHECK(std::string(pixel_format_choices()[2].first) ==
          "float16 grayscale (native / 0-1, half precision)");
    CHECK(is_float_format("float16"));
    CHECK(!is_float_format("uint8"));
}
