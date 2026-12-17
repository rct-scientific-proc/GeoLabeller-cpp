// The detector's files beside the project (core/detections.h) against the
// Python app's app/detection/detections.py (tests/oracle/
// make_detection_fixtures.py): the two paths; which detector is kept;
// record_of's record; write() - the proposals file's bytes after a run,
// fresh and over earlier files (notes carried over, answered proposals
// kept, other images' records kept, files that are not JSON or not UTF-8),
// and what it says it did; and read_notes.
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/detections.h"
#include "core/json.h"
#include "core/paths.h"
#include "core/python_json.h"
#include "core/python_text.h"
#include "core/review_outcomes.h"
#include "fixture_values.h"
#include "scratch.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using namespace geolabeller::detection;

namespace {

const Json& cases() {
    static const Json loaded = python_json_load(
        file_bytes(std::string(GEOLABELLER_FIXTURES) + "/detection/detections.json"));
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

std::filesystem::path work_dir(const std::string& name) {
    const std::filesystem::path dir = scratch_root() / "detections" / name;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

void write_bytes(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out << bytes;
}

// The bytes a string of code points below 256 stands for (the oracle's
// bytes, decoded as Latin-1 to be written as JSON).
std::string latin1(const std::string& text) {
    std::string out;
    for (const char32_t c : code_points(text)) out += static_cast<char>(c);
    return out;
}

// record_of's records for the oracle's [path, width, height, x, y, class,
// score, class_score, square_px] - and with a tenth, that note on it.
std::vector<Json> records_of(const Json& items) {
    std::vector<Json> out;
    for (const Json& item : items) {
        Json record = record_of(
            Proposal{item[3].get<double>(), item[4].get<double>(),
                     item[5].get<std::string>(), item[6].get<double>(),
                     item[7].get<double>()},
            ProposalImage{item[0].get<std::string>(), item[1].get<std::int64_t>(),
                          item[2].get<std::int64_t>()},
            item[8].get<double>());
        if (item.size() > 9) record["review"] = item[9];
        out.push_back(std::move(record));
    }
    return out;
}

}  // namespace

TEST_CASE("the proposals and detector paths are the Python app's", "[detections]") {
    WINDOWS_PATHS();
    REQUIRE(cases()["paths"].size() == 6);
    for (const Json& c : cases()["paths"]) {
        const std::string project = c["project"].get<std::string>();
        INFO(project);
        CHECK(proposals_path(project) == c["proposals"].get<std::string>());
        CHECK(detector_path(project) == c["detector"].get<std::string>());
    }
}

TEST_CASE("kept_detector: the format 3 file, else an old one, else none",
          "[detections]") {
    REQUIRE(cases()["kept"].size() == 4);
    for (const Json& c : cases()["kept"]) {
        const std::filesystem::path dir =
            work_dir("kept" + std::to_string(c["case"].get<int>()));
        const std::string project = to_utf8(dir / "survey.geolabel");
        if (c["h5"].get<bool>()) write_bytes(dir / "survey.detector.h5", "x");
        if (c["pt"].get<bool>()) write_bytes(dir / "survey.detector.pt", "x");
        const std::optional<std::string> found = kept_detector(project);
        INFO("case " << c["case"].get<int>());
        if (c["found"].is_null()) {
            CHECK_FALSE(found.has_value());
        } else {
            REQUIRE(found.has_value());
            CHECK(to_utf8(from_utf8(*found).filename()) == c["found"].get<std::string>());
            CHECK(from_utf8(*found).parent_path() == dir);
        }
    }
    // A folder of the name passes, as Path.exists() lets it.
    const std::filesystem::path dir = work_dir("kept_folder");
    std::filesystem::create_directories(dir / "survey.detector.pt");
    const std::optional<std::string> found = kept_detector(to_utf8(dir / "survey.geolabel"));
    REQUIRE(found.has_value());
    CHECK(to_utf8(from_utf8(*found).filename()) == "survey.detector.pt");
}

TEST_CASE("record_of writes the Python app's record", "[detections]") {
    const Json& inputs = cases()["records"]["inputs"];
    const Json& want = cases()["records"]["json"];
    REQUIRE(inputs.size() == 4);
    const std::vector<Json> records = records_of(inputs);
    for (size_t i = 0; i < records.size(); ++i) {
        CHECK(dumps(records[i]) == want[i].get<std::string>());
    }
}

TEST_CASE("write: the proposals file is the Python app's, byte for byte",
          "[detections]") {
    const Json& writes = cases()["writes"];
    REQUIRE(writes.size() == 13);
    const FileStamp stamp{cases()["created"].get<std::string>(),
                          cases()["creator"].get<std::string>()};
    const std::filesystem::path dir = work_dir("write");
    int index = 0;
    for (const Json& c : writes) {
        INFO(c["name"].get<std::string>());
        const std::filesystem::path path =
            dir / ("write_" + std::to_string(index++) + ".detections.json");
        if (!c["earlier"].is_null()) {
            const std::string text = c["earlier"].get<std::string>();
            write_bytes(path, c["earlier_bytes"].get<bool>() ? latin1(text) : text);
        }
        const Written written = write(
            to_utf8(path), records_of(c["proposals"]), strings_of(c["covered"]),
            strings_of(c["images"]), c["meta"].is_null() ? Json::object() : c["meta"],
            c["tolerance"].get<double>(), stamp);
        const std::string after = file_bytes(to_utf8(path));
        INFO(printable(after));
        CHECK(after == c["after"].get<std::string>());
        CHECK(written == Written{c["written"][0].get<std::int64_t>(),
                                 c["written"][1].get<std::int64_t>(),
                                 c["written"][2].get<std::int64_t>(),
                                 c["set_aside"].get<std::string>()});
        // A file that was not one is kept beside as it was.
        if (!written.set_aside.empty()) {
            const std::string text = c["earlier"].get<std::string>();
            CHECK(file_bytes(to_utf8(dir / from_utf8(written.set_aside))) ==
                  (c["earlier_bytes"].get<bool>() ? latin1(text) : text));
        }
        // Nothing is left beside it.
        std::filesystem::path temporary = path;
        temporary += ".tmp";
        CHECK_FALSE(std::filesystem::exists(temporary));
    }
}

TEST_CASE("write: a fresh file's stamp is now and GeoLabeller Slim", "[detections]") {
    const std::filesystem::path dir = work_dir("stamp");
    const std::string path = to_utf8(dir / "survey.detections.json");
    write(path, records_of(cases()["writes"][0]["proposals"]), {"C:/data/scene_01.tif"}, {});
    const Json data = python_json_load(file_bytes(path));
    CHECK(data["creator"].get<std::string>().starts_with("GeoLabeller Slim "));
    const std::string created = data["created"].get<std::string>();
    CHECK(created.size() == 20);
    CHECK(created.ends_with("Z"));
    CHECK(data["chips"].size() == 4);
    // The file is read back by Model Review's reader.
    CHECK(read_records(from_utf8(path)).records.size() == 4);
}

TEST_CASE("write: a file that cannot be read is not taken for empty",
          "[detections]") {
    // A folder where the file should be: Python's open() raises
    // PermissionError on Windows; the write is refused and nothing made.
    const std::filesystem::path dir = work_dir("folder");
    const std::filesystem::path path = dir / "survey.detections.json";
    std::filesystem::create_directories(path);
    CHECK_THROWS_AS(write(to_utf8(path), {}, {}, {}), ReviewFileError);
    CHECK(std::filesystem::is_directory(path));
}

TEST_CASE("an unreadable proposals file is kept under the first free name",
          "[detections]") {
    // aside_path, as the Python app's: ".json" off, ".unreadable.json" on,
    // then "-2", "-3"...
    const std::filesystem::path dir = work_dir("aside");
    const std::string path = to_utf8(dir / "survey.detections.json");
    const auto beside = [&](const char* name) { return to_utf8(dir / name); };
    CHECK(aside_path(path) == beside("survey.detections.unreadable.json"));
    write_bytes(dir / "survey.detections.unreadable.json", "kept");
    CHECK(aside_path(path) == beside("survey.detections.unreadable-2.json"));
    write_bytes(dir / "survey.detections.unreadable-2.json", "kept");
    CHECK(aside_path(path) == beside("survey.detections.unreadable-3.json"));
    CHECK(aside_path(to_utf8(dir / "plain")) == beside("plain.unreadable.json"));
    // A run over a file of nonsense, with one kept before it.
    write_bytes(dir / "survey.detections.json", "again");
    const Written written = write(path, {}, {}, {});
    CHECK(written.set_aside == "survey.detections.unreadable-3.json");
    CHECK(file_bytes(beside("survey.detections.unreadable-3.json")) == "again");
    CHECK(file_bytes(beside("survey.detections.unreadable.json")) == "kept");
    CHECK(write(path, {}, {}, {}).set_aside == "");
}

TEST_CASE("read_notes reads what people did with the proposals", "[detections]") {
    const Json& notes = cases()["notes"];
    REQUIRE(notes.size() == 7);
    const std::filesystem::path dir = work_dir("notes");
    int index = 0;
    for (const Json& c : notes) {
        const std::filesystem::path path = dir / ("notes_" + std::to_string(index++) + ".json");
        INFO("notes " << index - 1);
        if (!c["text"].is_null()) {
            // write_text on Windows: "\r\n" line ends.
            std::string text;
            for (const char ch : c["text"].get<std::string>()) {
                if (ch == '\n') text += '\r';
                text += ch;
            }
            write_bytes(path, text);
        }
        const Notes got = read_notes(to_utf8(path), strings_of(c["images"]));
        std::set<LabelId> imported;
        for (const Json& id : c["imported"]) imported.insert(id.get<LabelId>());
        CHECK(got.imported == imported);
        std::map<std::string, std::vector<std::pair<double, double>>> ignored;
        for (const auto& [image, places] : c["ignored"].items()) {
            for (const Json& place : places) {
                ignored[image].emplace_back(place[0].get<double>(), place[1].get<double>());
            }
        }
        CHECK(got.ignored == ignored);
        CHECK(got.noted == c["noted"].get<std::int64_t>());
    }
}
