// The detector's file (raster/detector_file.h) against the Python app's
// app/detection/model.py (tests/oracle/make_detection_fixtures.py): files
// the Python app wrote, with and without a second look, read field by field
// - each array to its SHA-256, and the probabilities its heads give a few
// rows (learn/detector_weights) within 1e-5 of the Python app's; the same
// file with one thing changed at a time (the oracle's edits, made here the
// same way through HDF5), read or refused in the Python app's words;
// PyTorch's files of formats 1 and 2, named and refused with how to bring
// one over; files that are not detectors; and files written here, read
// back, laid out as the Python app lays its own out.
//
// For tests/oracle/check_detector_file_from_cpp.py: with
// GEOLABELLER_DETECTOR_FILE_KEEP set to a folder, the files written here
// are left there (cpp_resaved.h5, cpp_made.h5, cpp_plain.h5), with
// cpp_expected.json saying what each holds and what its heads give.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <hdf5.h>

#include "core/detection_scores.h"
#include "core/detection_settings.h"
#include "core/detector_model.h"
#include "core/json.h"
#include "core/paths.h"
#include "core/python_json.h"
#include "core/python_random.h"
#include "core/sha256.h"
#include "core/version.h"
#include "fixture_values.h"
#include "h5_describe.h"
#include "learn/detector_weights.h"
#include "raster/detector_file.h"
#include "scratch.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using geolabeller::detection::DetectorModel;
using geolabeller::detection::HeadWeights;
using geolabeller::detection::NamerWeights;
namespace df = geolabeller::raster::detectorfile;

namespace {

std::string files() {
    return std::string(GEOLABELLER_FIXTURES) + "/detection/files";
}

const Json& expected() {
    static const Json loaded = python_json_load(file_bytes(files() + "/expected.json"));
    return loaded;
}

const Json& edits() {
    static const Json loaded = python_json_load(file_bytes(files() + "/edits.json"));
    return loaded;
}

std::string dumps(const Json& value) {
    return dump_python(value, std::nullopt, true);
}

std::vector<std::string> strings_of(const Json& list) {
    std::vector<std::string> out;
    for (const Json& item : list) out.push_back(item.get<std::string>());
    return out;
}

std::vector<float> floats_of(const Json& list) {
    std::vector<float> out;
    for (const Json& item : list) out.push_back(static_cast<float>(item.get<double>()));
    return out;
}

std::filesystem::path work_dir(const std::string& name) {
    const std::filesystem::path dir = scratch_root() / "detector_file" / name;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

std::string sha_of(const std::vector<float>& values) {
    return sha256_hex(std::string_view(reinterpret_cast<const char*>(values.data()),
                                       values.size() * sizeof(float)));
}

// The oracle's head_json: each array's shape and SHA-256.
Json head_json(const HeadWeights& w) {
    const auto entry = [](Json shape, const std::vector<float>& values) {
        return Json{{"shape", std::move(shape)}, {"sha256", sha_of(values)}};
    };
    const int hidden = detection::kHeadHidden;
    return Json{{"layer1_weight", entry(Json::array({hidden, w.inputs}), w.layer1_weight)},
                {"layer1_bias", entry(Json::array({hidden}), w.layer1_bias)},
                {"layer2_weight", entry(Json::array({w.outputs, hidden}), w.layer2_weight)},
                {"layer2_bias", entry(Json::array({w.outputs}), w.layer2_bias)},
                {"mean", entry(Json::array({w.inputs}), w.mean)},
                {"std", entry(Json::array({w.inputs}), w.std)}};
}

// The largest difference between the probabilities seen in this run and
// the Python app's.
double& largest_difference() {
    static double largest = 0.0;
    return largest;
}

void check_probabilities(const std::vector<float>& got, const Json& want) {
    REQUIRE(got.size() == want.size());
    double largest = 0.0;
    for (size_t i = 0; i < got.size(); ++i) {
        largest = std::max(largest, std::abs(static_cast<double>(got[i]) -
                                             want[i].get<double>()));
    }
    INFO("largest difference " << largest);
    CHECK(largest <= 1e-5);
    largest_difference() = std::max(largest_difference(), largest);
}

// The oracle's describe_model, for the fields that are not the heads'.
void check_figures(const DetectorModel& model, const Json& want) {
    CHECK(model.classes == strings_of(want["classes"]));
    CHECK(same_number(model.metres, want["metres"].get<double>()));
    CHECK(model.pixels == want["pixels"].get<std::int64_t>());
    CHECK(dumps(model.report) == want["report"].get<std::string>());
    CHECK(dumps(model.settings) == want["settings"].get<std::string>());
    CHECK(model.signature == want["signature"].get<std::string>());
    CHECK(dumps(model.check) == want["check"].get<std::string>());
    CHECK(dumps(model.counts) == want["counts"].get<std::string>());
    CHECK(model.trained_at == want["trained_at"].get<std::string>());
    CHECK(dumps(model.scores ? *model.scores : Json(nullptr)) ==
          want["scores"].get<std::string>());
    CHECK(model.training_set == want["training_set"].get<std::string>());
}

// Everything the oracle said of the model the Python app read.
void check_model(const DetectorModel& model, const Json& want) {
    check_figures(model, want);
    CHECK(dumps(head_json(model.detector)) == dumps(want["detector"]));
    const std::vector<float> X = floats_of(want["X"]);
    const size_t rows = want["rows"].get<size_t>();
    REQUIRE(X.size() == rows * static_cast<size_t>(model.detector.inputs));
    check_probabilities(learn::probabilities(model.detector, X.data(), rows),
                        want["probabilities"]);
    REQUIRE(model.namer.has_value() == want.contains("namer"));
    if (model.namer) {
        const Json& namer = want["namer"];
        CHECK(model.namer->classes == strings_of(namer["classes"]));
        CHECK(model.namer->views == namer["views"].get<std::int64_t>());
        CHECK(model.namer->net_px == namer["net_px"].get<std::int64_t>());
        CHECK(dumps(head_json(model.namer->head)) == dumps(namer["head"]));
        check_probabilities(learn::probabilities(model.namer->head, X.data(), rows),
                            namer["probabilities"]);
    }
}

// -- the oracle's edits, made through HDF5 --------------------------------------------

struct H5 {
    hid_t id;
    herr_t (*close)(hid_t);
    H5(hid_t i, herr_t (*c)(hid_t)) : id(i), close(c) { REQUIRE(id >= 0); }
    ~H5() { close(id); }
    H5(const H5&) = delete;
    H5& operator=(const H5&) = delete;
};

void set_attribute(hid_t file, const Json& op, bool fixed_bytes) {
    const std::string where = op[1].get<std::string>();
    const std::string name = op[2].get<std::string>();
    const Json& value = op[3];
    H5 object(H5Oopen(file, where.c_str(), H5P_DEFAULT), H5Oclose);
    if (H5Aexists(object.id, name.c_str()) > 0) {
        REQUIRE(H5Adelete(object.id, name.c_str()) >= 0);
    }
    H5 space(H5Screate(H5S_SCALAR), H5Sclose);
    if (value.is_string()) {
        const std::string text = value.get<std::string>();
        H5 type(H5Tcopy(H5T_C_S1), H5Tclose);
        if (fixed_bytes) {
            // np.bytes_: fixed length, as long as the text, null-padded.
            H5Tset_size(type.id, std::max<size_t>(text.size(), 1));
            H5Tset_strpad(type.id, H5T_STR_NULLPAD);
            H5Tset_cset(type.id, H5T_CSET_ASCII);
            H5 attr(H5Acreate2(object.id, name.c_str(), type.id, space.id, H5P_DEFAULT,
                               H5P_DEFAULT),
                    H5Aclose);
            std::string padded = text;
            padded.resize(std::max<size_t>(text.size(), 1), '\0');
            REQUIRE(H5Awrite(attr.id, type.id, padded.data()) >= 0);
        } else {
            H5Tset_size(type.id, H5T_VARIABLE);
            H5Tset_cset(type.id, H5T_CSET_UTF8);
            H5 attr(H5Acreate2(object.id, name.c_str(), type.id, space.id, H5P_DEFAULT,
                               H5P_DEFAULT),
                    H5Aclose);
            const char* pointer = text.c_str();
            REQUIRE(H5Awrite(attr.id, type.id, &pointer) >= 0);
        }
    } else if (value.is_number_integer()) {
        const std::int64_t number = value.get<std::int64_t>();
        H5 attr(H5Acreate2(object.id, name.c_str(), H5T_STD_I64LE, space.id, H5P_DEFAULT,
                           H5P_DEFAULT),
                H5Aclose);
        REQUIRE(H5Awrite(attr.id, H5T_NATIVE_INT64, &number) >= 0);
    } else {
        const double number = value.get<double>();
        H5 attr(H5Acreate2(object.id, name.c_str(), H5T_IEEE_F64LE, space.id, H5P_DEFAULT,
                           H5P_DEFAULT),
                H5Aclose);
        REQUIRE(H5Awrite(attr.id, H5T_NATIVE_DOUBLE, &number) >= 0);
    }
}

void write_dataset(hid_t file, const std::string& path, const std::vector<hsize_t>& dims,
                   hid_t file_type, hid_t memory_type, const void* data) {
    H5 space(H5Screate_simple(static_cast<int>(dims.size()), dims.data(), nullptr), H5Sclose);
    H5 dataset(H5Dcreate2(file, path.c_str(), file_type, space.id, H5P_DEFAULT, H5P_DEFAULT,
                          H5P_DEFAULT),
               H5Dclose);
    REQUIRE(H5Dwrite(dataset.id, memory_type, H5S_ALL, H5S_ALL, H5P_DEFAULT, data) >= 0);
}

void apply(hid_t file, const Json& op) {
    const std::string kind = op[0].get<std::string>();
    const std::string where = op[1].get<std::string>();
    if (kind == "set" || kind == "set_bytes") {
        set_attribute(file, op, kind == "set_bytes");
    } else if (kind == "del_attr") {
        REQUIRE(H5Adelete_by_name(file, where.c_str(), op[2].get<std::string>().c_str(),
                                  H5P_DEFAULT) >= 0);
    } else if (kind == "del") {
        REQUIRE(H5Ldelete(file, where.c_str(), H5P_DEFAULT) >= 0);
    } else if (kind == "zeros") {
        REQUIRE(H5Ldelete(file, where.c_str(), H5P_DEFAULT) >= 0);
        std::vector<hsize_t> dims;
        hsize_t count = 1;
        for (const Json& d : op[2]) {
            dims.push_back(d.get<hsize_t>());
            count *= dims.back();
        }
        const std::vector<float> zeros(count, 0.0f);
        write_dataset(file, where, dims, H5T_IEEE_F32LE, H5T_NATIVE_FLOAT, zeros.data());
    } else if (kind == "float64") {
        std::vector<hsize_t> dims;
        std::vector<double> values;
        {
            H5 dataset(H5Dopen2(file, where.c_str(), H5P_DEFAULT), H5Dclose);
            H5 space(H5Dget_space(dataset.id), H5Sclose);
            dims.resize(static_cast<size_t>(H5Sget_simple_extent_ndims(space.id)));
            H5Sget_simple_extent_dims(space.id, dims.data(), nullptr);
            values.resize(static_cast<size_t>(H5Sget_simple_extent_npoints(space.id)));
            REQUIRE(H5Dread(dataset.id, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT,
                            values.data()) >= 0);
        }
        for (double& v : values) v += op[2].get<double>();
        REQUIRE(H5Ldelete(file, where.c_str(), H5P_DEFAULT) >= 0);
        write_dataset(file, where, dims, H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, values.data());
    } else {
        FAIL("an edit this test does not know: " << kind);
    }
}

// python_full.h5 with ``ops`` made, at ``target``.
void edited_copy(const std::filesystem::path& target, const Json& ops) {
    std::filesystem::copy_file(from_utf8(files() + "/python_full.h5"), target,
                               std::filesystem::copy_options::overwrite_existing);
    H5 file(H5Fopen(to_utf8(target).c_str(), H5F_ACC_RDWR, H5P_DEFAULT), H5Fclose);
    for (const Json& op : ops) apply(file.id, op);
}

// -- what load made of a file -----------------------------------------------------------

struct Outcome {
    std::string kind;       // "model", "old", "refused", "missing", "error"
    std::string text;
    std::optional<DetectorModel> model;
};

Outcome outcome_of(const std::string& path) {
    try {
        return {"model", "", df::load(path)};
    } catch (const df::OldDetectorFile& failed) {
        return {"old", failed.what(), std::nullopt};
    } catch (const df::DetectorFileRefused& failed) {
        return {"refused", failed.what(), std::nullopt};
    } catch (const df::DetectorFileMissing& failed) {
        return {"missing", failed.what(), std::nullopt};
    } catch (const df::DetectorFileError& failed) {
        return {"error", failed.what(), std::nullopt};
    }
}

// What the Python app made of a file, and what Slim makes of it where the
// two part on purpose.
void check_outcome(const std::string& name, const Outcome& got) {
    INFO(name << ": " << got.kind << " " << printable(got.text));
    const Json& want = expected()[name];
    if (name == "old_format1.detector.pt" || name == "old_format2.detector.pt") {
        // The Python app reads these; Slim says how to bring one over.
        CHECK(want.contains("model"));
        CHECK(got.kind == "old");
        CHECK(got.text == df::kOldFormatText);
    } else if (want.contains("model")) {
        REQUIRE(got.kind == "model");
        check_model(*got.model, want["model"]);
    } else {
        CHECK(want["error"].get<std::string>() == "ValueError");
        CHECK(got.kind == "refused");
        CHECK(got.kind != "old");
        CHECK(got.text == want["text"].get<std::string>());
    }
}

// Two models the same in every field.
void check_same(const DetectorModel& a, const DetectorModel& b) {
    CHECK(a.classes == b.classes);
    CHECK(same_number(a.metres, b.metres));
    CHECK(a.pixels == b.pixels);
    CHECK(a.detector == b.detector);
    CHECK(dumps(a.report) == dumps(b.report));
    CHECK(a.namer == b.namer);
    CHECK(dumps(a.settings) == dumps(b.settings));
    CHECK(a.signature == b.signature);
    CHECK(dumps(a.check) == dumps(b.check));
    CHECK(dumps(a.counts) == dumps(b.counts));
    CHECK(a.trained_at == b.trained_at);
    CHECK(a.scores.has_value() == b.scores.has_value());
    if (a.scores && b.scores) CHECK(dumps(*a.scores) == dumps(*b.scores));
    CHECK(a.training_set == b.training_set);
}

// A head of ``inputs`` and ``outputs`` with numbers drawn from ``seed``.
HeadWeights made_head(int inputs, int outputs, std::uint64_t seed) {
    NumpyGenerator g(seed);
    const auto draw = [&](size_t count, double scale, double shift) {
        std::vector<float> out(count);
        for (float& v : out) v = static_cast<float>((g.next_double() - 0.5) * scale + shift);
        return out;
    };
    HeadWeights w;
    w.inputs = inputs;
    w.outputs = outputs;
    const size_t hidden = detection::kHeadHidden;
    w.layer1_weight = draw(hidden * inputs, 0.6, 0.0);
    w.layer1_bias = draw(hidden, 0.2, 0.0);
    w.layer2_weight = draw(static_cast<size_t>(outputs) * hidden, 0.6, 0.0);
    w.layer2_bias = draw(static_cast<size_t>(outputs), 0.2, 0.0);
    w.mean = draw(static_cast<size_t>(inputs), 2.0, 0.0);
    w.std = draw(static_cast<size_t>(inputs), 1.0, 1.0);
    return w;
}

// A detector made here from nothing: the classes past ASCII, a second
// look, the scores worked here.
DetectorModel made_model() {
    DetectorModel model;
    model.metres = 17.25;
    model.pixels = 48;
    model.classes = {"car", "na\xC3\xAFve wharf \xE2\x98\x83", "\xE6\xB1\xBD\xE8\xBD\xA6",
                     "\xF0\x9F\x9A\xA2"};
    model.detector = made_head(12, 5, 101);
    model.report = Json{{"epochs", 30}, {"best_epoch", 21}, {"validation_loss", 0.125},
                        {"labels", 50}, {"hard_negatives", 500},
                        {"mined", Json::array({3, 1})},
                        {"split", {{"train", {{"labels", 35}, {"hard_negatives", 350}}}}}};
    NamerWeights namer;
    namer.classes = {"car", "\xE6\xB1\xBD\xE8\xBD\xA6", "\xF0\x9F\x9A\xA2"};
    namer.head = made_head(12, 3, 202);
    namer.views = 2;
    namer.net_px = 224;
    model.namer = namer;
    detection::Settings settings;
    settings.metres = 17.25;
    settings.pixels = 48;
    settings.left_out = {"\xC3\xA9t\xC3\xA9"};
    settings.views = 2;
    model.settings = settings.to_dict();
    model.signature = "f00d";
    model.counts = Json{{"labels", 50}, {"hard_negatives", 500}, {"images", 9}};
    model.trained_at = "2026-12-09T15:00:00Z";
    // Scores from probabilities the head gives rows drawn here.
    NumpyGenerator g(303);
    std::vector<float> X(40 * 12);
    for (float& v : X) v = static_cast<float>(g.next_double() * 4.0 - 2.0);
    const std::vector<float> probs = learn::probabilities(model.detector, X.data(), 40);
    std::vector<std::int64_t> y(40);
    for (size_t i = 0; i < y.size(); ++i) y[i] = static_cast<std::int64_t>(i % 5);
    const std::vector<float> named = learn::probabilities(namer.head, X.data(), 40);
    std::vector<std::int64_t> ny(40);
    for (size_t i = 0; i < ny.size(); ++i) ny[i] = static_cast<std::int64_t>(i % 3);
    model.scores = Json{
        {"detector", detection::detector_scores(probs, 5, y, model.classes, 0.5)},
        {"namer", detection::namer_scores(named, 3, ny, namer.classes)}};
    model.training_set = "C:\\p\\survey.training-17.25m-48px.h5";
    return model;
}

// What tests/oracle/check_detector_file_from_cpp.py is to find in a file
// written here: describe_model's account, from the model as written.
Json description(const DetectorModel& model, std::uint64_t seed) {
    NumpyGenerator g(seed);
    const size_t rows = 5;
    std::vector<float> X(rows * static_cast<size_t>(model.detector.inputs));
    for (float& v : X) v = static_cast<float>(g.next_double() * 6.0 - 3.0);
    Json out{{"classes", model.classes},
             {"metres", model.metres},
             {"pixels", model.pixels},
             {"report", dumps(model.report)},
             {"settings", dumps(model.settings)},
             {"signature", model.signature},
             {"check", dumps(model.check)},
             {"counts", dumps(model.counts)},
             {"trained_at", model.trained_at},
             {"scores", dumps(model.scores ? *model.scores : Json(nullptr))},
             {"training_set", model.training_set},
             {"detector", head_json(model.detector)},
             {"X", X},
             {"rows", rows},
             {"probabilities", learn::probabilities(model.detector, X.data(), rows)}};
    if (model.namer) {
        out["namer"] = Json{{"classes", model.namer->classes},
                            {"views", model.namer->views},
                            {"net_px", model.namer->net_px},
                            {"head", head_json(model.namer->head)},
                            {"probabilities",
                             learn::probabilities(model.namer->head, X.data(), rows)}};
    }
    return out;
}

// The folder the cross-app check reads, if it asked for one.
std::optional<std::filesystem::path> keep_folder() {
    const char* keep = std::getenv("GEOLABELLER_DETECTOR_FILE_KEEP");
    if (keep == nullptr || *keep == '\0') return std::nullopt;
    const std::filesystem::path dir = from_utf8(keep);
    std::filesystem::create_directories(dir);
    return dir;
}

// h5_describe's account with the creator left out (the two apps' differ).
Json layout_of(const std::string& path) {
    Json out = h5_describe(path);
    REQUIRE(out.is_object());
    REQUIRE(out["attrs"].contains("creator"));
    out["attrs"].erase("creator");
    return out;
}

}  // namespace

TEST_CASE("a detector file of the Python app's is read field by field",
          "[detector_file]") {
    for (const char* name : {"python_full.h5", "python_plain.h5"}) {
        check_outcome(name, outcome_of(files() + "/" + name));
    }
    const DetectorModel full = df::load(files() + "/python_full.h5");
    CHECK(full.creator.starts_with("GeoLabeller "));
    CHECK_FALSE(full.creator.starts_with(kProductName));
    CHECK(full.network == df::kNetwork);
    REQUIRE(full.namer.has_value());
    CHECK(full.namer->classes.back() == "\xF0\x9F\x9A\xA2 ship");
    CHECK(full.spec() == SnippetSpec(24.5, 64));
    const DetectorModel plain = df::load(files() + "/python_plain.h5");
    CHECK_FALSE(plain.namer.has_value());
    CHECK_FALSE(plain.scores.has_value());
}

TEST_CASE("a changed detector file is read or refused as the Python app does",
          "[detector_file]") {
    const std::filesystem::path dir = work_dir("edits");
    REQUIRE(edits().size() == 43);
    for (const auto& [name, ops] : edits().items()) {
        const std::filesystem::path target = dir / (name + ".h5");
        edited_copy(target, ops);
        check_outcome(name, outcome_of(to_utf8(target)));
    }
}

TEST_CASE("files that are not format 3 detectors are refused, older ones named",
          "[detector_file]") {
    for (const char* name : {"empty.h5", "text.h5", "training_set.h5",
                             "old_format1.detector.pt", "old_format2.detector.pt",
                             "list.pt", "format7.pt"}) {
        check_outcome(name, outcome_of(files() + "/" + name));
    }
    // No file: the path as the system spells it, as Python's str(Path).
    const std::string missing = files() + "/missing.h5";
    const Outcome got = outcome_of(missing);
    CHECK(got.kind == "missing");
    std::filesystem::path native = from_utf8(missing);
    native.make_preferred();
    CHECK(got.text == "no file " + to_utf8(native));
    const std::string want = expected()["missing.h5"]["text"].get<std::string>();
    CHECK(want.starts_with("no file "));
    CHECK(want.ends_with("\\files\\missing.h5"));
    // A folder is no file either.
    const std::filesystem::path dir = work_dir("folder");
    const Outcome folder = outcome_of(to_utf8(dir));
    CHECK(folder.kind == "missing");
}

TEST_CASE("a detector written here reads back whole, laid out as the Python app's",
          "[detector_file]") {
    const std::filesystem::path dir = work_dir("written \xC3\xA9t\xC3\xA9");
    const DetectorModel python = df::load(files() + "/python_full.h5");
    const std::string resaved = to_utf8(dir / "resaved \xE6\xB1\xBD.detector.h5");
    df::save(python, resaved);
    const DetectorModel back = df::load(resaved);
    check_same(back, python);
    CHECK(back.creator == std::string(kProductName) + " " + version());
    CHECK(back.network == df::kNetwork);
    check_model(back, expected()["python_full.h5"]["model"]);
    // Attribute by attribute, dataset by dataset (types, shapes, layout,
    // values), the same as the file the Python app wrote - but its creator.
    CHECK(dumps(layout_of(resaved)) == dumps(layout_of(files() + "/python_full.h5")));
    std::filesystem::path temporary = from_utf8(resaved);
    temporary += ".tmp";
    CHECK_FALSE(std::filesystem::exists(temporary));

    // Without a second look or scores, and the figures empty.
    const DetectorModel plain = df::load(files() + "/python_plain.h5");
    const std::string plain_path = to_utf8(dir / "plain.detector.h5");
    df::save(plain, plain_path, plain.creator);
    check_same(df::load(plain_path), plain);
    CHECK(dumps(h5_describe(plain_path)) == dumps(h5_describe(files() + "/python_plain.h5")));

    // One made here from nothing.
    const DetectorModel made = made_model();
    const std::string made_path = to_utf8(dir / "made.detector.h5");
    df::save(made, made_path);
    const DetectorModel made_back = df::load(made_path);
    check_same(made_back, made);
    check_model(made_back, description(made, 404));

    // Written again over itself: replaced whole.
    DetectorModel changed = made;
    changed.signature = "again";
    changed.namer.reset();
    df::save(changed, made_path);
    CHECK(df::load(made_path).signature == "again");
    CHECK_FALSE(df::load(made_path).namer.has_value());

    // For the Python app's check of these files.
    if (const std::optional<std::filesystem::path> keep = keep_folder()) {
        DetectorModel plain_made = made_model();
        plain_made.namer.reset();
        plain_made.scores.reset();
        plain_made.report = Json::object();
        plain_made.settings = Json::object();
        plain_made.counts = Json::object();
        plain_made.check = Json{{"recall", 0.5}, {"precision", 0.25}};
        plain_made.classes = {"only"};
        plain_made.detector = made_head(7, 2, 505);
        plain_made.training_set = "";
        Json sidecar = Json::object();
        df::save(python, to_utf8(*keep / "cpp_resaved.h5"));
        sidecar["cpp_resaved.h5"] = description(python, 601);
        df::save(made, to_utf8(*keep / "cpp_made.h5"));
        sidecar["cpp_made.h5"] = description(made, 602);
        df::save(plain_made, to_utf8(*keep / "cpp_plain.h5"));
        sidecar["cpp_plain.h5"] = description(plain_made, 603);
        Json out{{"creator", std::string(kProductName) + " " + version()},
                 {"network", df::kNetwork},
                 {"files", sidecar}};
        std::ofstream file(*keep / "cpp_expected.json", std::ios::binary);
        file << dump_python(out, 1, true);
    }
}

TEST_CASE("numbers past a whole number's range, and a second look out of range, are "
          "refused", "[detector_file]") {
    const std::filesystem::path dir = work_dir("ranges");
    const std::string base = to_utf8(dir / "base.detector.h5");
    df::save(made_model(), base);
    REQUIRE(outcome_of(base).kind == "model");
    // Each edit, and the reason it is refused with.
    const std::vector<std::pair<Json, std::string>> cases = {
        {Json::array({"set", "/", "pixels", 1e20}), "OverflowError: the number is too large"},
        {Json::array({"set", "/", "pixels", -1e300}), "OverflowError: the number is too large"},
        {Json::array({"set", "/namer", "views", 1e19}), "OverflowError: the number is too large"},
        {Json::array({"set", "/namer", "net_px", -5}), "/namer: 2 views at -5 px"},
        {Json::array({"set", "/namer", "net_px", 100000}), "/namer: 2 views at 100000 px"},
    };
    int k = 0;
    for (const auto& [op, why] : cases) {
        INFO(op.dump());
        const std::filesystem::path target = dir / ("edit" + std::to_string(k++) + ".h5");
        std::filesystem::copy_file(from_utf8(base), target,
                                   std::filesystem::copy_options::overwrite_existing);
        {
            H5 file(H5Fopen(to_utf8(target).c_str(), H5F_ACC_RDWR, H5P_DEFAULT), H5Fclose);
            apply(file.id, op);
        }
        const Outcome got = outcome_of(to_utf8(target));
        CHECK(got.kind == "refused");
        CHECK(got.text.find(why) != std::string::npos);
    }
}

TEST_CASE("the heads pass between the file and the learning unchanged",
          "[detector_file]") {
    const HeadWeights weights = made_head(9, 4, 707);
    const learn::DetectorHead head = learn::head_of(weights);
    CHECK(learn::weights_of(head, weights.mean, weights.std) == weights);
    HeadWeights wrong = weights;
    wrong.layer2_bias.pop_back();
    CHECK_FALSE(wrong.shape_error().empty());
    CHECK_THROWS_AS(learn::head_of(wrong), std::invalid_argument);
}

TEST_CASE("save refuses a model whose heads do not fit its classes",
          "[detector_file]") {
    const std::filesystem::path dir = work_dir("refused");
    const std::string path = to_utf8(dir / "x.detector.h5");
    DetectorModel model = made_model();
    model.classes.pop_back();
    CHECK_THROWS_AS(df::save(model, path), std::invalid_argument);
    model = made_model();
    model.namer->classes.pop_back();
    CHECK_THROWS_AS(df::save(model, path), std::invalid_argument);
    model = made_model();
    model.detector.std.pop_back();
    CHECK_THROWS_AS(df::save(model, path), std::invalid_argument);
    model = made_model();
    model.pixels = 0;
    CHECK_THROWS_AS(df::save(model, path), std::invalid_argument);
    CHECK_FALSE(std::filesystem::exists(from_utf8(path)));
}

TEST_CASE("the probabilities' largest difference from the Python app's",
          "[detector_file]") {
    // Run after the tests above in a run of the tag: says what they saw.
    if (std::getenv("GEOLABELLER_DETECTOR_FILE_KEEP") != nullptr) {
        WARN("largest difference in probabilities: " << largest_difference());
    }
    CHECK(largest_difference() <= 1e-5);
}
