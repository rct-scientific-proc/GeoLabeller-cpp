// Find Objects' training set (raster/training_set.h) against the Python
// app's app/detection/trainingset.py (tests/oracle/
// make_training_set_fixtures.py): a file the Python app wrote, read (its
// update cut short dropped) and appended to; a new file written here as the
// Python app writes the same; what each holds then, read back through the
// HDF5 library on its own (h5_describe.cpp); the refusals in the Python
// app's words; describe_file and default_path; the splits, drawn as numpy
// draws them from a seed and checked by their properties; and the Python
// app's own tests of the module, ported.
//
// For tests/oracle/check_training_set_from_cpp.py: with
// GEOLABELLER_TRAINING_SET_KEEP set to a folder, the files written here are
// left there as well (cpp_written.h5, cpp_appended.h5).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <numeric>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <hdf5.h>

#include "core/json.h"
#include "core/paths.h"
#include "core/platform.h"
#include "core/python_random.h"
#include "core/sha256.h"
#include "fixture_values.h"
#include "h5_describe.h"
#include "raster/training_set.h"
#include "raster_fixture.h"
#include "scratch.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;
namespace ts = geolabeller::raster::trainingset;

namespace {

std::string fixtures() {
    return std::string(GEOLABELLER_FIXTURES) + "/training_set";
}

const Json& cases() {
    static const Json loaded = json_file(fixtures() + "/cases.json");
    return loaded;
}

// A folder of the test's own, empty, under the run's scratch folder.
std::filesystem::path work_dir(const std::string& name) {
    const std::filesystem::path dir = scratch_root() / "training_set" / name;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

// A copy of a committed fixture, to open for writing.
std::string copy_of(const std::string& fixture,
                    const std::filesystem::path& to) {
    std::filesystem::create_directories(to.parent_path());
    std::filesystem::copy_file(from_utf8(fixtures() + "/" + fixture), to,
                               std::filesystem::copy_options::overwrite_existing);
    return to_utf8(to);
}

// For check_training_set_from_cpp.py: a copy of ``path`` as ``name`` in
// the folder GEOLABELLER_TRAINING_SET_KEEP names, when it names one.
void keep(const std::string& path, const std::string& name) {
    const auto folder = environment_path("GEOLABELLER_TRAINING_SET_KEEP");
    if (!folder) return;
    std::filesystem::create_directories(*folder);
    std::filesystem::copy_file(
        from_utf8(path), *folder / from_utf8(name),
        std::filesystem::copy_options::overwrite_existing);
}

// -- the script's inputs -------------------------------------------------------------

std::vector<std::uint8_t> make_images(size_t k, std::int64_t seed, int pixels) {
    std::vector<std::uint8_t> out;
    out.reserve(k * static_cast<size_t>(pixels * pixels * 3));
    for (std::int64_t i = 0; i < static_cast<std::int64_t>(k); ++i) {
        for (std::int64_t y = 0; y < pixels; ++y) {
            for (std::int64_t x = 0; x < pixels; ++x) {
                for (std::int64_t c = 0; c < 3; ++c) {
                    out.push_back(static_cast<std::uint8_t>(
                        (seed * 31 + i * 7 + y * 3 + x * 5 + c * 11) % 256));
                }
            }
        }
    }
    return out;
}

std::vector<float> make_features(size_t k, std::int64_t seed) {
    std::vector<float> out;
    out.reserve(k * ts::kFeatures);
    for (std::int64_t i = 0; i < static_cast<std::int64_t>(k); ++i) {
        for (std::int64_t j = 0; j < ts::kFeatures; ++j) {
            const std::int64_t v =
                (seed * 104729 + i * 7919 + j * 31 + (i * j) % 1009) % 2003 -
                1001;
            out.push_back(static_cast<float>(static_cast<double>(v) / 7.0));
        }
    }
    return out;
}

std::vector<float> make_looks(size_t k, std::int64_t seed) {
    std::vector<float> out;
    out.reserve(k * ts::kViews * ts::kFeatures);
    for (std::int64_t i = 0; i < static_cast<std::int64_t>(k); ++i) {
        for (std::int64_t v = 0; v < ts::kViews; ++v) {
            for (std::int64_t j = 0; j < ts::kFeatures; ++j) {
                const std::int64_t w = (seed * 104729 + i * 7919 + v * 613 +
                                        j * 31 + (i * j + v) % 1009) %
                                           2003 -
                                       1001;
                out.push_back(
                    static_cast<float>(static_cast<double>(w) / 3.0));
            }
        }
    }
    return out;
}

ts::NewRow row_of(const Json& r) {
    ts::NewRow row;
    row.path = r[0].get<std::string>();
    row.x = r[1].get<double>();
    row.y = r[2].get<double>();
    row.class_name = r[3].get<std::string>();
    row.kind = r[4].get<int>();
    row.split = r[5].get<int>();
    row.label_id = r[6].get<std::int64_t>();
    row.object_id = r[7].get<std::string>();
    return row;
}

std::vector<std::int64_t> rows_of(const Json& list) {
    std::vector<std::int64_t> out;
    for (const Json& value : list) out.push_back(value.get<std::int64_t>());
    return out;
}

// Each operation the script lists, on ``set``: what each returned.
Json run_ops(ts::TrainingSet& set, const Json& ops) {
    Json results = Json::array();
    for (const Json& op : ops) {
        const std::string kind = op["op"].get<std::string>();
        if (kind == "append") {
            std::vector<ts::NewRow> rows;
            for (const Json& r : op["rows"]) rows.push_back(row_of(r));
            std::map<std::string, std::string> marks;
            for (const auto& item : op["marks"].items()) {
                marks[item.key()] = item.value().get<std::string>();
            }
            const ts::RowRange got = set.append(
                rows,
                make_images(rows.size(), op["pixels_seed"].get<std::int64_t>(),
                            set.pixels()),
                make_features(rows.size(),
                              op["features_seed"].get<std::int64_t>()),
                marks);
            results.push_back(Json::array({got.start, got.stop}));
        } else if (kind == "add_looks") {
            const std::vector<std::int64_t> rows = rows_of(op["rows"]);
            set.add_looks(rows,
                          make_looks(rows.size(), op["seed"].get<std::int64_t>()));
            results.push_back(nullptr);
        } else if (kind == "set_removed") {
            set.set_removed(rows_of(op["rows"]));
            results.push_back(nullptr);
        } else if (kind == "set_splits") {
            std::vector<int> values;
            for (const Json& v : op["values"]) values.push_back(v.get<int>());
            set.set_splits(rows_of(op["rows"]), values);
            results.push_back(nullptr);
        } else if (kind == "ensure_classes") {
            std::vector<std::string> names;
            for (const Json& n : op["names"]) names.push_back(n.get<std::string>());
            Json classes = Json::array();
            for (const std::string& name : set.ensure_classes(names)) {
                classes.push_back(name);
            }
            results.push_back(classes);
        } else if (kind == "source_index") {
            results.push_back(set.source_index(op["path"].get<std::string>(),
                                               op["mark"].get<std::string>()));
        } else {
            FAIL("unknown operation " << kind);
        }
    }
    return results;
}

// -- what is read back, as the script writes it --------------------------------------

std::string sha_of(const void* data, size_t bytes) {
    return sha256_hex(
        std::string_view(static_cast<const char*>(data), bytes));
}

std::string sha_floats(const std::vector<float>& values) {
    return sha_of(values.data(), values.size() * sizeof(float));
}

template <class T>
Json numbers(const std::vector<T>& values) {
    Json out = Json::array();
    for (const T value : values) {
        if constexpr (std::is_floating_point_v<T>) {
            out.push_back(static_cast<double>(value));
        } else {
            out.push_back(static_cast<std::int64_t>(value));
        }
    }
    return out;
}

Json bools(const std::vector<bool>& values) {
    Json out = Json::array();
    for (const bool value : values) out.push_back(value);
    return out;
}

Json texts(const std::vector<std::string>& values) {
    Json out = Json::array();
    for (const std::string& value : values) out.push_back(value);
    return out;
}

Json table_json(const ts::Table& table) {
    Json out = Json::object();
    out["len"] = table.size();
    out["classes"] = texts(table.classes);
    out["labels"] = numbers(table.labels);
    out["gt"] = bools(table.gt);
    out["split"] = numbers(table.split);
    out["removed"] = bools(table.removed);
    out["label_ids"] = numbers(table.label_ids);
    out["kinds"] = numbers(table.kinds);
    out["sources"] = numbers(table.sources);
    out["xs"] = numbers(table.xs);
    out["ys"] = numbers(table.ys);
    out["object_ids"] = texts(table.object_ids);
    out["source_paths"] = texts(table.source_paths);
    out["source_marks"] = texts(table.source_marks);
    out["looked"] = numbers(table.looked);
    out["class_names"] = texts(table.class_names());
    out["active"] = bools(table.active());
    return out;
}

Json info_json(const std::optional<ts::FileInfo>& info, bool with_bytes) {
    if (!info) return nullptr;
    Json out = Json::object();
    out["metres"] = info->metres;
    out["pixels"] = info->pixels;
    out["rows"] = info->rows;
    out["active"] = info->active;
    Json labels = Json::object();
    for (const auto& [name, count] : info->labels) labels[name] = count;
    out["labels"] = labels;
    out["background"] = info->background;
    out["ignored"] = info->ignored;
    out["mistakes"] = info->mistakes;
    out["split"] = Json::array({info->split[0], info->split[1], info->split[2]});
    if (with_bytes) out["bytes"] = static_cast<std::uint64_t>(info->bytes);
    return out;
}

Json reads_json(const ts::TrainingSet& set, const Json& wanted) {
    Json out = Json::array();
    for (const Json& list : wanted) {
        const std::vector<std::int64_t> rows = rows_of(list);
        const std::vector<float> features = set.features(rows);
        const std::vector<std::uint8_t> images = set.images(rows);
        const auto n = static_cast<std::int64_t>(rows.size());
        Json read = Json::object();
        read["rows"] = list;
        read["features_shape"] = Json::array({n, ts::kFeatures});
        read["features"] = sha_floats(features);
        read["images_shape"] =
            Json::array({n, set.pixels(), set.pixels(), 3});
        read["images"] = sha_of(images.data(), images.size());
        CHECK(features.size() == rows.size() * ts::kFeatures);
        CHECK(images.size() ==
              rows.size() * static_cast<size_t>(set.pixels() * set.pixels() * 3));
        out.push_back(read);
    }
    return out;
}

// {"rows": asked, "found": {"row": SHA-256 of its look}} in the order the
// rows were asked for, as Python's dict lists them.
Json looks_json(const ts::TrainingSet& set, const Json& asked) {
    const std::vector<std::int64_t> rows = rows_of(asked);
    const std::map<std::int64_t, std::vector<float>> found = set.looks(rows);
    Json listed = Json::object();
    for (const std::int64_t row : rows) {
        const auto it = found.find(row);
        if (it == found.end() || listed.contains(std::to_string(row))) continue;
        CHECK(it->second.size() == static_cast<size_t>(ts::kViews * ts::kFeatures));
        listed[std::to_string(row)] = sha_floats(it->second);
    }
    CHECK(listed.size() == found.size());
    Json out = Json::object();
    out["rows"] = asked;
    out["found"] = listed;
    return out;
}

Json splits_json(const ts::Table& table) {
    Json counts = Json::object();
    for (const auto& [name, held] : ts::split_counts(table)) {
        counts[name] = Json::array({held[0], held[1], held[2]});
    }
    Json objects = Json::object();
    for (const auto& [name, split] : ts::object_splits(table)) {
        objects[name] = split;
    }
    Json out = Json::object();
    out["split_counts"] = counts;
    out["object_splits"] = objects;
    return out;
}

void flatten(const Json& values, std::vector<float>& out) {
    if (values.is_array()) {
        for (const Json& value : values) flatten(value, out);
    } else {
        out.push_back(static_cast<float>(number_of(values)));
    }
}

// h5_describe, the float16 datasets' values by the SHA-256 of their
// float32 bytes, the creation time "<created>" when asked: as the script.
Json describe(const std::string& path, bool mask_created) {
    Json out = h5_describe(path);
    for (const char* name : {"features", "look_features"}) {
        if (!out["datasets"].contains(name)) continue;
        Json& info = out["datasets"][name];
        if (!info.contains("values")) continue;
        std::vector<float> values;
        flatten(info["values"], values);
        info.erase("values");
        info["values_sha256"] = sha_floats(values);
    }
    if (mask_created && out["attrs"].contains("created")) {
        out["attrs"]["created"]["value"] = "<created>";
    }
    return out;
}

// The expected state of an open set, field by field.
void check_state(const ts::TrainingSet& set, const Json& want) {
    CHECK(set.size() == want["len"].get<std::int64_t>());
    CHECK(set.metres() == want["metres"].get<double>());
    CHECK(set.pixels() == want["pixels"].get<int>());
    CHECK(differences(texts(set.classes()), want["classes"]) == "");
    const ts::Table table = set.table();
    CHECK(differences(table_json(table), want["table"]) == "");
    CHECK(differences(reads_json(set, Json::array()), Json::array()) == "");
    Json asked = Json::array();
    for (const Json& read : want["reads"]) asked.push_back(read["rows"]);
    CHECK(differences(reads_json(set, asked), want["reads"]) == "");
    CHECK(differences(looks_json(set, want["looks"]["rows"]), want["looks"]) ==
          "");
    CHECK(differences(splits_json(table), want["splits"]) == "");
}

// The expected file once closed.
void check_closed(const std::string& path, const Json& want, bool mask) {
    CHECK(differences(describe(path, mask), want["file_after_close"]) == "");
    CHECK(differences(info_json(ts::describe_file(path), false),
                      want["described"]) == "");
}

// -- the file read through HDF5 on its own ---------------------------------------

class RawFile {
public:
    RawFile(const std::string& path, bool write) {
        H5open();
        H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
        id_ = H5Fopen(path.c_str(), write ? H5F_ACC_RDWR : H5F_ACC_RDONLY,
                      H5P_DEFAULT);
        REQUIRE(id_ >= 0);
    }
    ~RawFile() { H5Fclose(id_); }
    RawFile(const RawFile&) = delete;
    RawFile& operator=(const RawFile&) = delete;
    hid_t get() const { return id_; }

    std::int64_t extent(const char* name) const {
        const hid_t dataset = H5Dopen2(id_, name, H5P_DEFAULT);
        REQUIRE(dataset >= 0);
        const hid_t space = H5Dget_space(dataset);
        hsize_t dims[4] = {};
        H5Sget_simple_extent_dims(space, dims, nullptr);
        H5Sclose(space);
        H5Dclose(dataset);
        return static_cast<std::int64_t>(dims[0]);
    }

    void resize(const char* name, std::int64_t rows) const {
        const hid_t dataset = H5Dopen2(id_, name, H5P_DEFAULT);
        REQUIRE(dataset >= 0);
        const hid_t space = H5Dget_space(dataset);
        hsize_t dims[4] = {};
        const int rank = H5Sget_simple_extent_dims(space, dims, nullptr);
        H5Sclose(space);
        REQUIRE(rank >= 1);
        dims[0] = static_cast<hsize_t>(rows);
        REQUIRE(H5Dset_extent(dataset, dims) >= 0);
        H5Dclose(dataset);
    }

    std::int64_t int_attribute(const char* name) const {
        std::int64_t value = -1;
        const hid_t attribute =
            H5Aopen_by_name(id_, ".", name, H5P_DEFAULT, H5P_DEFAULT);
        REQUIRE(attribute >= 0);
        H5Aread(attribute, H5T_NATIVE_INT64, &value);
        H5Aclose(attribute);
        return value;
    }

    std::string text_attribute(const char* name) const {
        const hid_t attribute =
            H5Aopen_by_name(id_, ".", name, H5P_DEFAULT, H5P_DEFAULT);
        REQUIRE(attribute >= 0);
        const hid_t type = H5Aget_type(attribute);
        char* value = nullptr;
        H5Aread(attribute, type, &value);
        std::string out = value != nullptr ? value : "";
        H5free_memory(value);
        H5Tclose(type);
        H5Aclose(attribute);
        return out;
    }

    void set_text_attribute(const char* name, const std::string& value) const {
        H5Adelete_by_name(id_, ".", name, H5P_DEFAULT);
        const hid_t type = H5Tcopy(H5T_C_S1);
        H5Tset_size(type, H5T_VARIABLE);
        H5Tset_cset(type, H5T_CSET_UTF8);
        const hid_t space = H5Screate(H5S_SCALAR);
        const hid_t attribute =
            H5Acreate_by_name(id_, ".", name, type, space, H5P_DEFAULT,
                              H5P_DEFAULT, H5P_DEFAULT);
        const char* pointer = value.c_str();
        H5Awrite(attribute, type, &pointer);
        H5Aclose(attribute);
        H5Sclose(space);
        H5Tclose(type);
    }

    // ``name`` made again at its length and of a fixed size: it can no
    // longer grow, so an append fails when it reaches it.
    void make_fixed(const char* name) const {
        const hid_t old = H5Dopen2(id_, name, H5P_DEFAULT);
        REQUIRE(old >= 0);
        const hid_t type = H5Dget_type(old);
        const hid_t space = H5Dget_space(old);
        hsize_t dims[4] = {};
        const int rank = H5Sget_simple_extent_dims(space, dims, nullptr);
        H5Sclose(space);
        H5Dclose(old);
        REQUIRE(H5Ldelete(id_, name, H5P_DEFAULT) >= 0);
        const hid_t fixed = H5Screate_simple(rank, dims, nullptr);
        const hid_t made = H5Dcreate2(id_, name, type, fixed, H5P_DEFAULT,
                                      H5P_DEFAULT, H5P_DEFAULT);
        REQUIRE(made >= 0);
        H5Dclose(made);
        H5Sclose(fixed);
        H5Tclose(type);
    }

private:
    hid_t id_ = -1;
};

// The Python tests' rows: class i of ``classes`` at (start + i, i), split
// i % 3, label id start + i; a hard negative is background.
std::vector<ts::NewRow> python_rows(const std::vector<std::string>& classes,
                                    int kind = ts::kLabel,
                                    const std::string& path = "a.tif",
                                    int start = 0) {
    std::vector<ts::NewRow> out;
    for (size_t i = 0; i < classes.size(); ++i) {
        ts::NewRow row;
        row.path = path;
        row.x = static_cast<double>(start + static_cast<int>(i));
        row.y = static_cast<double>(i);
        row.class_name = classes[i];
        row.kind = classes[i] != ts::kHardNegative || kind != ts::kLabel
                       ? kind
                       : ts::kBackground;
        row.split = static_cast<int>(i % 3);
        row.label_id = start + static_cast<std::int64_t>(i);
        out.push_back(row);
    }
    return out;
}

// The Python tests' snippets and descriptions: row i all (i + value).
std::vector<std::uint8_t> python_images(size_t n, int value = 0,
                                        int pixels = 16) {
    std::vector<std::uint8_t> out;
    for (size_t i = 0; i < n; ++i) {
        out.insert(out.end(), static_cast<size_t>(pixels * pixels * 3),
                   static_cast<std::uint8_t>((static_cast<int>(i) + value) % 256));
    }
    return out;
}

std::vector<float> python_features(size_t n, int value = 0) {
    std::vector<float> out;
    for (size_t i = 0; i < n; ++i) {
        out.insert(out.end(), ts::kFeatures,
                   static_cast<float>(static_cast<int>(i) + value));
    }
    return out;
}

std::string fresh(const std::string& name) {
    return to_utf8(work_dir("python_tests") / from_utf8(name));
}

}  // namespace

// -- the Python app's constants and names ----------------------------------------

TEST_CASE("The training set's constants are the Python app's",
          "[training_set]") {
    const Json& c = cases()["constants"];
    CHECK(ts::kFormat == c["format"].get<int>());
    CHECK(std::string(ts::kMark) == c["mark"].get<std::string>());
    CHECK(std::string(ts::kHardNegative) == c["hard_negative"].get<std::string>());
    CHECK(ts::kLabel == c["label"].get<int>());
    CHECK(ts::kBackground == c["background"].get<int>());
    CHECK(ts::kIgnored == c["ignored"].get<int>());
    CHECK(ts::kMistake == c["mistake"].get<int>());
    for (const auto& item : c["kinds"].items()) {
        CHECK(ts::kind_name(std::stoi(item.key())) ==
              item.value().get<std::string>());
    }
    CHECK(ts::kind_name(9) == "");
    CHECK(ts::kTrain == c["train"].get<int>());
    CHECK(ts::kValidate == c["validate"].get<int>());
    CHECK(ts::kTest == c["test"].get<int>());
    for (size_t s = 0; s < 3; ++s) {
        CHECK(std::string(ts::kSplitNames[s]) == c["splits"][s].get<std::string>());
    }
    CHECK(ts::kFeatures == c["features"].get<int>());
    CHECK(ts::kViews == c["views"].get<int>());
    CHECK(ts::kMetaChunk == c["meta_chunk"].get<int>());
    CHECK(ts::kFeatureChunk == c["feature_chunk"].get<int>());
    CHECK(std::string(kNetwork) == c["network"].get<std::string>());
}

TEST_CASE("The training set's file is one a size, named as the Python app "
          "names it",
          "[training_set]") {
    WINDOWS_PATHS();
    for (const Json& c : cases()["default_path"]) {
        INFO(c.dump());
        CHECK(ts::default_path(c["project"].get<std::string>(),
                               c["metres"].get<double>(),
                               c["pixels"].get<int>()) ==
              c["path"].get<std::string>());
    }
}

// -- a file the Python app wrote ---------------------------------------------------

TEST_CASE("A training set the Python app wrote is read, its update cut short "
          "dropped",
          "[training_set]") {
    const Json& c = cases()["python_file"];
    const std::string committed = fixtures() + "/" + c["file"].get<std::string>();
    // As committed: rows, a look and a source past the counts.
    {
        RawFile raw(committed, false);
        const std::int64_t rows = raw.int_attribute("rows");
        CHECK(raw.extent("images") == rows + 2);
        CHECK(raw.extent("split") == rows);
        CHECK(raw.extent("look_rows") == raw.int_attribute("looks") + 1);
        CHECK(raw.extent("source_paths") ==
              raw.int_attribute("sources_count") + 1);
    }
    // describe_file reads it as it is, opening it for reading only.
    CHECK(differences(info_json(ts::describe_file(committed), true),
                      c["described_as_committed"]) == "");

    const std::string path =
        copy_of(c["file"].get<std::string>(), work_dir("python_file") / "set.h5");
    {
        ts::TrainingSet set(path, 24.0, 16);
        check_state(set, c);
    }
    // What is left on disk: every count's rows, no more.
    check_closed(path, c, false);
    RawFile raw(path, false);
    for (const char* name : {"images", "labels", "gt", "kinds", "features",
                             "object_ids", "xs", "removed"}) {
        INFO(name);
        CHECK(raw.extent(name) == c["len"].get<std::int64_t>());
    }
}

TEST_CASE("A training set the Python app wrote takes appends as the Python "
          "app makes them",
          "[training_set]") {
    const Json& c = cases()["cpp_append"];
    const std::string path =
        copy_of("python_written.h5", work_dir("cpp_append") / "set.h5");
    {
        ts::TrainingSet set(path, 24.0, 16);
        CHECK(differences(run_ops(set, c["ops"]), c["results"]) == "");
        check_state(set, c);
    }
    check_closed(path, c, false);
    keep(path, "cpp_appended.h5");
}

TEST_CASE("A new training set is written as the Python app writes it",
          "[training_set]") {
    const Json& c = cases()["cpp_new"];
    const std::string path = to_utf8(work_dir("cpp_new") / "set.h5");
    {
        ts::TrainingSet set(path, c["metres"].get<double>(),
                            c["pixels"].get<int>());
        CHECK(set.size() == 0);
        CHECK(differences(run_ops(set, c["ops"]), c["results"]) == "");
        check_state(set, c);
    }
    check_closed(path, c, true);
    {
        RawFile raw(path, false);
        CHECK(std::regex_match(raw.text_attribute("created"),
                               std::regex(R"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ)")));
    }
    // Opened again, nothing past a count: nothing changes.
    { ts::TrainingSet again(path, c["metres"].get<double>(), c["pixels"].get<int>()); }
    check_closed(path, c, true);
    keep(path, "cpp_written.h5");
}

// -- refusals --------------------------------------------------------------------

TEST_CASE("A file that is not a training set of the size asked is refused in "
          "the Python app's words",
          "[training_set]") {
    WINDOWS_PATHS();
    const Json& r = cases()["refusals"];
    std::filesystem::path dir = work_dir("refusals");
    for (const Json& c : r["cases"]) {
        const std::string name = c["name"].get<std::string>();
        INFO(name);
        const std::filesystem::path target =
            dir / "refusals" / from_utf8(c["file"].get<std::string>());
        std::error_code ignored;
        std::filesystem::remove_all(target, ignored);
        std::filesystem::create_directories(target.parent_path());
        if (c.value("folder", false)) {
            std::filesystem::create_directories(target);
        } else if (c["source"].is_string()) {
            copy_of(c["source"].get<std::string>(), target);
        } else if (c["data"].is_array()) {
            std::string bytes;
            for (const Json& b : c["data"]) bytes += static_cast<char>(b.get<int>());
            std::FILE* file = open_file(target, "wb");
            REQUIRE(file != nullptr);
            std::fwrite(bytes.data(), 1, bytes.size(), file);
            std::fclose(file);
        }
        const std::optional<double> metres =
            c["metres"].is_null() ? std::nullopt
                                  : std::optional<double>(c["metres"].get<double>());
        const Json& want = c["outcome"];
        std::filesystem::path shown = dir;
        shown.make_preferred();
        const std::string expected_text =
            want.contains("text")
                ? [&] {
                      std::string text = want["text"].get<std::string>();
                      const std::string token = "{DIR}";
                      const size_t at = text.find(token);
                      if (at != std::string::npos) {
                          text.replace(at, token.size(), to_utf8(shown));
                      }
                      return text;
                  }()
                : std::string();
        try {
            ts::TrainingSet set(to_utf8(target), metres, c["pixels"].get<int>(),
                                c["create"].get<bool>());
            CHECK(want.value("opened", false));
            CHECK(set.size() == want["len"].get<std::int64_t>());
            CHECK(set.metres() == want["metres"].get<double>());
            CHECK(set.pixels() == want["pixels"].get<int>());
        } catch (const ts::OtherSize& e) {
            CHECK(want["error"] == "OtherSize");
            CHECK(std::string(e.what()) == expected_text);
            CHECK(e.metres() == want["metres"].get<double>());
            CHECK(e.pixels() == want["pixels"].get<std::int64_t>());
        } catch (const ts::NotATrainingSet& e) {
            CHECK(want["error"] == "NotATrainingSet");
            CHECK(std::string(e.what()) == expected_text);
        } catch (const ts::TrainingSetMissing& e) {
            CHECK(want["error"] == "FileNotFoundError");
            CHECK(std::string(e.what()) == expected_text);
        } catch (const ts::TrainingSetFileError& e) {
            CHECK(want["error"] == "OSError");
            CHECK(std::string(e.what()) == expected_text);
        } catch (const std::invalid_argument& e) {
            CHECK(want["error"] == "ValueError");
            CHECK(std::string(e.what()) == expected_text);
            // Nothing half made.
            CHECK_FALSE(std::filesystem::exists(target));
        }
        // A file refused is left as it was.
        if (want.contains("error") && c["source"].is_string()) {
            CHECK(file_bytes(to_utf8(target)) ==
                  file_bytes(fixtures() + "/" + c["source"].get<std::string>()));
        }
    }

    const Json& described = r["described"];
    CHECK(differences(info_json(ts::describe_file(fixtures() + "/seeds/export.h5"), true),
                      described["export"]) == "");
    CHECK(differences(info_json(ts::describe_file(fixtures() + "/seeds/other.h5"), true),
                      described["other"]) == "");
    CHECK(differences(info_json(ts::describe_file(fixtures() + "/seeds/newer.h5"), true),
                      described["newer"]) == "");
    CHECK(differences(info_json(ts::describe_file(to_utf8(dir / "refusals" / "folder.h5")), true),
                      described["folder"]) == "");
    CHECK(differences(info_json(ts::describe_file(to_utf8(dir / "nothing.h5")), true),
                      described["missing"]) == "");
    CHECK(differences(info_json(ts::describe_file(to_utf8(dir / "refusals" / "junk.h5")), true),
                      described["not HDF5"]) == "");
    CHECK(differences(info_json(ts::describe_file(to_utf8(dir / "refusals" / "empty.h5")), true),
                      described["empty"]) == "");
    int damaged = 0;
    for (const auto& [name, want] : described.items()) {
        if (name.rfind("damaged: ", 0) != 0) continue;
        INFO(name);
        ++damaged;
        CHECK(differences(info_json(ts::describe_file(
                                        fixtures() + "/seeds/" + name.substr(9)),
                                    true),
                          want) == "");
    }
    CHECK(damaged == 7);
}

TEST_CASE("Rows that do not fit are refused before anything is written, in "
          "the Python app's words",
          "[training_set]") {
    std::filesystem::path dir = work_dir("append_refusals");
    int refused = 0;
    for (const Json& c : cases()["append_refusals"]) {
        const std::string name = c["class"].get<std::string>();
        INFO(name << " kind " << c["kind"] << " split " << c["split"]);
        const std::string path = to_utf8(dir / "refused.h5");
        std::error_code ignored;
        std::filesystem::remove(from_utf8(path), ignored);
        ts::TrainingSet set(path, 24.0, 16);
        ts::NewRow row;
        row.path = "new.tif";
        row.x = 1.0;
        row.y = 2.0;
        row.class_name = name;
        row.kind = c["kind"].get<int>();
        row.split = c["split"].get<int>();
        std::string text;
        try {
            set.append({row}, std::vector<std::uint8_t>(16 * 16 * 3),
                       std::vector<float>(ts::kFeatures), {});
        } catch (const std::invalid_argument& e) {
            text = e.what();
            ++refused;
        }
        CHECK(text == c["text"].get<std::string>());
        CHECK(set.size() == c["rows"].get<std::int64_t>());
        CHECK(set.classes() == c["classes"].get<std::vector<std::string>>());
        CHECK(set.table().source_paths ==
              c["sources"].get<std::vector<std::string>>());
    }
    CHECK(refused == 7);
}

// -- the Python app's own tests of the module, ported ----------------------------

TEST_CASE("A new training set is in MIC's format", "[training_set]") {
    const std::string path = fresh("format.h5");
    {
        ts::TrainingSet set(path, 24.0, 16);
        set.append(python_rows({"boat", "buoy", ts::kHardNegative, "boat"}),
                   python_images(4), python_features(4), {{"a.tif", "m1"}});
    }
    const Json file = h5_describe(path);
    const Json& d = file["datasets"];
    CHECK(d["images"]["shape"] == Json::array({4, 16, 16, 3}));
    CHECK(d["images"]["type"]["class"] == "integer");
    CHECK(d["images"]["type"]["size"] == 1);
    CHECK(d["images"]["type"]["signed"] == false);
    CHECK(d["labels"]["type"]["size"] == 2);
    CHECK(d["labels"]["type"]["signed"] == false);
    CHECK(d["split"]["type"]["size"] == 1);
    CHECK(d["split"]["type"]["signed"] == false);
    CHECK(d["classes"]["values"] ==
          Json::array({"boat", "buoy", ts::kHardNegative}));
    CHECK(d["labels"]["values"] == Json::array({0, 1, 2, 0}));
    CHECK(d["gt"]["values"] == Json::array({1, 1, 0, 1}));
    CHECK(d["split"]["values"] == Json::array({0, 1, 2, 0}));
    CHECK(d["removed"]["values"] == Json::array({0, 0, 0, 0}));
    for (const char* name : {"label_ids", "kinds", "xs", "ys", "sources",
                             "object_ids", "features"}) {
        INFO(name);
        CHECK(d[name]["shape"][0] == 4);
    }
    CHECK(file["attrs"]["metres"]["value"] == 24.0);
    CHECK(file["attrs"]["pixels"]["value"] == 16);
}

TEST_CASE("A class added later goes before hard_negative", "[training_set]") {
    ts::TrainingSet set(fresh("later.h5"), 24.0, 16);
    set.append(python_rows({ts::kHardNegative, ts::kHardNegative,
                            ts::kHardNegative},
                           ts::kBackground),
               python_images(3), python_features(3), {});
    set.append(python_rows({"boat", "buoy"}, ts::kLabel, "a.tif", 3),
               python_images(2), python_features(2), {});
    const ts::Table table = set.table();
    CHECK(table.classes ==
          std::vector<std::string>{"boat", "buoy", ts::kHardNegative});
    // The earlier hard negatives follow the class to its new place.
    CHECK(table.class_names() ==
          std::vector<std::string>{ts::kHardNegative, ts::kHardNegative,
                                   ts::kHardNegative, "boat", "buoy"});
}

TEST_CASE("An update cut short is dropped when the set is next opened",
          "[training_set]") {
    const std::string path = fresh("short.h5");
    {
        ts::TrainingSet set(path, 24.0, 16);
        set.append(python_rows({"boat", "boat", "boat"}), python_images(3),
                   python_features(3), {{"a.tif", "m"}});
    }
    {
        // Rows written, not counted.
        RawFile raw(path, true);
        for (const char* name : {"images", "labels", "features", "xs"}) {
            raw.resize(name, raw.extent(name) + 2);
        }
    }
    {
        ts::TrainingSet set(path, 24.0, 16);
        CHECK(set.size() == 3);
        CHECK(set.table().size() == 3);
    }
    RawFile raw(path, false);
    CHECK(raw.extent("images") == 3);
    CHECK(raw.extent("labels") == 3);
}

TEST_CASE("The row count is written last: an append that fails part way "
          "leaves the set as it was",
          "[training_set]") {
    const std::string path = fresh("failing.h5");
    {
        ts::TrainingSet set(path, 24.0, 16);
        set.append(python_rows({"boat"}), python_images(1), python_features(1),
                   {});
    }
    {
        // The descriptions, written last of the rows, can no longer grow.
        RawFile raw(path, true);
        raw.make_fixed("features");
        raw.set_text_attribute("trunk", "an older network");
    }
    {
        ts::TrainingSet set(path, 24.0, 16);
        CHECK_THROWS_AS(set.append(python_rows({"boat", "boat"}),
                                   python_images(2), python_features(2), {}),
                        ts::TrainingSetFileError);
        CHECK(set.size() == 1);
    }
    RawFile raw(path, false);
    CHECK(raw.int_attribute("rows") == 1);
    // The rows before the descriptions were written; the count, and the
    // network named with it, were not.
    CHECK(raw.extent("images") == 3);
    CHECK(raw.extent("labels") == 3);
    CHECK(raw.text_attribute("trunk") == "an older network");
}

TEST_CASE("Every append names the network its rows came from",
          "[training_set]") {
    const std::string path = fresh("trunk.h5");
    {
        ts::TrainingSet set(path, 24.0, 16);
        RawFile raw(path, false);
        CHECK(raw.text_attribute("trunk") == kNetwork);
    }
    {
        RawFile raw(path, true);
        raw.set_text_attribute("trunk", "resnet18-imagenet");
    }
    {
        ts::TrainingSet set(path, 24.0, 16);
        // Nothing to add: nothing written.
        const ts::RowRange none = set.append({}, {}, {}, {});
        CHECK((none.start == 0 && none.stop == 0));
        {
            RawFile raw(path, false);
            CHECK(raw.text_attribute("trunk") == "resnet18-imagenet");
        }
        const ts::RowRange added = set.append(
            python_rows({"boat"}), python_images(1), python_features(1), {});
        CHECK((added.start == 0 && added.stop == 1));
    }
    RawFile raw(path, false);
    CHECK(raw.text_attribute("trunk") == kNetwork);
}

TEST_CASE("Another size or kind of file is refused", "[training_set]") {
    const std::string path = fresh("sized.h5");
    { ts::TrainingSet set(path, 24.0, 16); }
    try {
        ts::TrainingSet set(path, 30.0, 16);
        FAIL("opened at another square");
    } catch (const ts::OtherSize& e) {
        CHECK(e.metres() == 24.0);
        CHECK(e.pixels() == 16);
    }
    CHECK_THROWS_AS(ts::TrainingSet(path, 24.0, 32), ts::OtherSize);
    const std::string missing = fresh("absent.h5");
    CHECK_THROWS_AS(ts::TrainingSet(missing, 24.0, 16, false),
                    ts::TrainingSetMissing);
    CHECK_FALSE(std::filesystem::exists(from_utf8(missing)));
    CHECK_FALSE(ts::describe_file(fixtures() + "/seeds/export.h5").has_value());
}

TEST_CASE("Rows are read back in any order", "[training_set]") {
    ts::TrainingSet set(fresh("order.h5"), 24.0, 16);
    set.append(python_rows(std::vector<std::string>(8, "boat")),
               python_images(8, 10), python_features(8, 10), {});
    const std::vector<std::int64_t> wanted = {5, 1, 7, 1, 2};
    const std::vector<float> features = set.features(wanted);
    const std::vector<std::uint8_t> images = set.images(wanted);
    REQUIRE(features.size() == wanted.size() * ts::kFeatures);
    REQUIRE(images.size() == wanted.size() * 16 * 16 * 3);
    for (size_t k = 0; k < wanted.size(); ++k) {
        CHECK(features[k * ts::kFeatures] == static_cast<float>(wanted[k] + 10));
        CHECK(features[k * ts::kFeatures + 511] ==
              static_cast<float>(wanted[k] + 10));
        CHECK(images[k * 16 * 16 * 3] == wanted[k] + 10);
    }
    CHECK(set.features({}).empty());
    CHECK_THROWS_AS(set.features({8}), std::out_of_range);
    CHECK_THROWS_AS(set.images({-1}), std::out_of_range);
    std::vector<float> looks(2 * ts::kViews * ts::kFeatures);
    for (size_t i = 0; i < looks.size(); ++i) {
        looks[i] = static_cast<float>(static_cast<double>(i % 997) / 4.0);
    }
    set.add_looks({6, 2}, looks);
    const auto back = set.looks({2, 3, 6});
    REQUIRE(back.size() == 2);
    CHECK(back.count(2) == 1);
    CHECK(back.count(6) == 1);
    CHECK(back.at(6) == std::vector<float>(looks.begin(),
                                           looks.begin() + ts::kViews * ts::kFeatures));
    CHECK(set.table().looked == std::vector<std::int64_t>{6, 2});
}

TEST_CASE("A new display mark is a new source", "[training_set]") {
    ts::TrainingSet set(fresh("marks.h5"), 24.0, 16);
    const std::int64_t first = set.source_index("a.tif", "m1");
    CHECK(set.source_index("a.tif", "m1") == first);
    const std::int64_t second = set.source_index("a.tif", "m2");
    CHECK(second != first);
    CHECK(set.source_index("b.tif", "m1") == 2);
}

TEST_CASE("describe_file says what a training set holds", "[training_set]") {
    const std::string path = fresh("described.h5");
    {
        ts::TrainingSet set(path, 24.0, 16);
        std::vector<ts::NewRow> rows = python_rows({"boat", "boat", "buoy"});
        for (const auto& [kind, split] :
             std::vector<std::pair<int, int>>{{ts::kBackground, 0},
                                              {ts::kBackground, 1},
                                              {ts::kMistake, 2},
                                              {ts::kIgnored, 0}}) {
            ts::NewRow row;
            row.path = "a.tif";
            row.x = row.y = 1.0;
            row.class_name = ts::kHardNegative;
            row.kind = kind;
            row.split = split;
            rows.push_back(row);
        }
        set.append(rows, python_images(rows.size()),
                   python_features(rows.size()), {});
        set.set_removed({1});
    }
    const std::optional<ts::FileInfo> info = ts::describe_file(path);
    REQUIRE(info.has_value());
    CHECK(info->labels == std::vector<std::pair<std::string, std::int64_t>>{
                              {"boat", 1}, {"buoy", 1}});
    CHECK(info->background == 2);
    CHECK(info->mistakes == 1);
    CHECK(info->ignored == 1);
    CHECK(info->rows == 7);
    CHECK(info->active == 6);
    CHECK(info->split == std::array<std::int64_t, 3>{3, 1, 2});
    CHECK(info->bytes == std::filesystem::file_size(from_utf8(path)));
    CHECK_FALSE(ts::describe_file(fresh("nothing.h5")).has_value());
}

// -- splitting ----------------------------------------------------------------------

namespace {

std::vector<std::int64_t> bincount(const std::vector<std::string>& names,
                                   const std::vector<int>& splits,
                                   const std::string& name) {
    std::vector<std::int64_t> out(3, 0);
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i] == name) ++out.at(static_cast<size_t>(splits[i]));
    }
    return out;
}

}  // namespace

TEST_CASE("Splits are drawn as numpy draws them from a seed",
          "[training_set][splits]") {
    for (const Json& c : cases()["splits"]) {
        INFO("seed " << c["seed"].dump());
        std::vector<std::string> classes;
        for (const Json& v : c["classes"]) classes.push_back(v.get<std::string>());
        std::vector<std::string> objects;
        for (const Json& v : c["objects"]) objects.push_back(v.get<std::string>());
        ts::SplitCounts existing;
        for (const auto& item : c["existing"].items()) {
            existing[item.key()] = {item.value()[0].get<std::int64_t>(),
                                    item.value()[1].get<std::int64_t>(),
                                    item.value()[2].get<std::int64_t>()};
        }
        ts::ObjectSplits placed;
        for (const auto& item : c["object_splits"].items()) {
            placed[item.key()] = item.value().get<int>();
        }
        const std::array<double, 3> shares = {c["shares"][0].get<double>(),
                                              c["shares"][1].get<double>(),
                                              c["shares"][2].get<double>()};
        NumpyGenerator rng(c["seed"].get<std::uint64_t>());
        const std::vector<int> splits =
            ts::assign_splits(classes, objects, existing, placed, shares, rng);
        CHECK(differences(numbers(splits), c["splits"]) == "");
        // And not a draw more or less.
        CHECK(rng.next_u64() == c["next_raw"].get<std::uint64_t>());
    }
}

TEST_CASE("Every class is split near the shares", "[training_set][splits]") {
    std::vector<std::string> names(1000, "boat");
    names.insert(names.end(), 20, "buoy");
    for (std::uint64_t seed = 0; seed < 10; ++seed) {
        NumpyGenerator rng(seed);
        const std::vector<int> splits = ts::assign_splits(
            names, std::vector<std::string>(names.size()), {}, {},
            {0.7, 0.15, 0.15}, rng);
        for (const auto& [name, total] :
             std::vector<std::pair<std::string, double>>{{"boat", 1000.0},
                                                         {"buoy", 20.0}}) {
            const std::vector<std::int64_t> got = bincount(names, splits, name);
            const double want[3] = {0.7 * total, 0.15 * total, 0.15 * total};
            for (size_t s = 0; s < 3; ++s) {
                INFO(name << " split " << s << " seed " << seed);
                CHECK(std::abs(static_cast<double>(got[s]) - want[s]) <= 1.0);
            }
        }
    }
}

TEST_CASE("Splits are drawn at random", "[training_set][splits]") {
    const std::vector<std::string> names(50, "boat");
    const std::vector<std::string> none(50);
    NumpyGenerator one(1);
    NumpyGenerator two(2);
    CHECK(ts::assign_splits(names, none, {}, {}, {0.7, 0.15, 0.15}, one) !=
          ts::assign_splits(names, none, {}, {}, {0.7, 0.15, 0.15}, two));
}

TEST_CASE("Rows already there are topped up to the shares",
          "[training_set][splits]") {
    NumpyGenerator rng(0);
    std::vector<int> splits = ts::assign_splits(
        std::vector<std::string>(10, "boat"), std::vector<std::string>(10),
        {{"boat", {10, 0, 0}}}, {}, {0.5, 0.25, 0.25}, rng);
    std::sort(splits.begin(), splits.end());
    CHECK(splits == std::vector<int>{1, 1, 1, 1, 1, 2, 2, 2, 2, 2});
}

TEST_CASE("A linked object's views stay in one split", "[training_set][splits]") {
    const std::vector<std::string> names(60, "boat");
    std::vector<std::string> objects;
    for (int i = 0; i < 60; ++i) objects.push_back("obj" + std::to_string(i / 3));
    for (std::uint64_t seed = 0; seed < 20; ++seed) {
        INFO("seed " << seed);
        NumpyGenerator rng(seed);
        const std::vector<int> splits = ts::assign_splits(
            names, objects, {}, {{"obj0", 2}}, {0.7, 0.15, 0.15}, rng);
        std::map<std::string, std::set<int>> by_object;
        for (size_t i = 0; i < names.size(); ++i) {
            by_object[objects[i]].insert(splits[i]);
        }
        for (const auto& [object, held] : by_object) CHECK(held.size() == 1);
        // Where its rows already are.
        CHECK(by_object["obj0"] == std::set<int>{2});
        // Every split used, at every seed now that an object's views are
        // counted together (counted one by one, seeds 6, 7, 10, 14, 17
        // and 19 put no object in validation).
        std::set<int> used;
        for (const auto& [object, held] : by_object) used.insert(*held.begin());
        CHECK(used.size() == 3);
    }
}

TEST_CASE("Objects of several views are split near the shares",
          "[training_set][splits]") {
    // All of an object's views are counted when its split is chosen (they
    // were counted as each came up: 57 / 0 / 3, and no object in
    // validation for a quarter of the seeds).
    const std::vector<std::string> names(60, "boat");
    std::vector<std::string> objects;
    for (int i = 0; i < 60; ++i) objects.push_back("obj" + std::to_string(i / 3));
    const double want[3] = {0.7 * 60, 0.15 * 60, 0.15 * 60};
    for (std::uint64_t seed = 0; seed < 20; ++seed) {
        NumpyGenerator rng(seed);
        const std::vector<int> splits =
            ts::assign_splits(names, objects, {}, {}, {0.7, 0.15, 0.15}, rng);
        const std::vector<std::int64_t> got = bincount(names, splits, "boat");
        for (size_t s = 0; s < 3; ++s) {
            INFO("seed " << seed << " split " << s << " got " << got[s]);
            CHECK(std::abs(static_cast<double>(got[s]) - want[s]) <= 3.0);
        }
    }
    // Unlinked rows among them still come out at the shares.
    std::vector<std::string> mixed(30, "boat");
    mixed.insert(mixed.end(), 30, "buoy");
    std::vector<std::string> mixed_objects;
    for (int i = 0; i < 30; ++i) {
        mixed_objects.push_back("obj" + std::to_string(i / 3));
    }
    mixed_objects.insert(mixed_objects.end(), 30, "");
    NumpyGenerator rng(4);
    const std::vector<int> splits = ts::assign_splits(
        mixed, mixed_objects, {}, {}, {0.7, 0.15, 0.15}, rng);
    for (const std::string name : {"boat", "buoy"}) {
        const std::vector<std::int64_t> got = bincount(mixed, splits, name);
        const double each[3] = {21.0, 4.5, 4.5};
        for (size_t s = 0; s < 3; ++s) {
            INFO(name << " split " << s << " got " << got[s]);
            CHECK(std::abs(static_cast<double>(got[s]) - each[s]) <= 3.0);
        }
    }
}

TEST_CASE("split_counts and object_splits leave removed rows out",
          "[training_set][splits]") {
    ts::Table table;
    table.classes = {"boat", "buoy", ts::kHardNegative};
    table.labels = {0, 0, 1, 2, 0, 2};
    table.split = {0, 1, 2, 0, 1, 2};
    table.removed = {false, true, false, false, false, false};
    table.object_ids = {"o1", "o2", "", "", "o1", "o3"};
    const ts::SplitCounts counts = ts::split_counts(table);
    CHECK(counts == ts::SplitCounts{{"boat", {1, 1, 0}},
                                    {"buoy", {0, 0, 1}},
                                    {ts::kHardNegative, {1, 0, 1}}});
    // The first row not removed: o2's only row is.
    CHECK(ts::object_splits(table) == ts::ObjectSplits{{"o1", 0}, {"o3", 2}});
}
