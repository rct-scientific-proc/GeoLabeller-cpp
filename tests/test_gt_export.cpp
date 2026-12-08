// The ground truth exports, against the files the Python app's two menu
// actions wrote (tests/oracle/make_gt_export_fixtures.py made the fixtures
// by running those actions on a stand-in window).
//
// A file is compared byte for byte. Where the project is georeferenced
// the file also holds numbers worked out through PROJ (corners, geodesic
// sizes and distances, the place of a label that had none), and the
// Python app's PROJ and this build's are two builds of it: those numbers
// are first compared within the tolerances of json_compare.h and taken
// from the Python app's file, and then every byte must be the same.
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/gt_export.h"
#include "core/json.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "json_compare.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/gt_export/";

const Json& texts() {
    static const Json file = read_json(kFixtures + "texts.json");
    return file;
}

Project fixture_project(const std::string& name) {
    return load_project(from_utf8(kFixtures + name + ".geolabel"));
}

// A file as it is on disk, line endings and all.
std::string bytes_of(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

// The text a project file holds for ``data``: Python's json.dumps with
// two spaces, written through a text-mode file on Windows.
std::string file_text(const Json& data) {
    const std::string plain = dump_as_python(data);
    std::string text;
    for (const char c : plain) {
        if (c == '\n') text += '\r';
        text += c;
    }
    return text;
}

std::string scratch_file(const std::string& name) {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / "geolabeller-tests-gt-export";
    std::filesystem::create_directories(folder);
    return to_utf8(folder / from_utf8(name));
}

}  // namespace

TEST_CASE("A ground truth export writes the file the Python app writes",
          "[gt_export]") {
    REQUIRE(texts()["cases"].size() == 6);
    for (const Json& one : texts()["cases"]) {
        const std::string name = one["project"].get<std::string>();
        const bool labelled_only = one["labelled_only"].get<bool>();
        INFO(name << (labelled_only ? ", labelled only" : ", every image"));
        const Project project = fixture_project(name);
        const Json before = project_to_json(project);
        const std::string file = scratch_file(
            name + (labelled_only ? ".labelled.json" : ".all.json"));
        std::filesystem::remove(from_utf8(file));

        const GroundTruthExport done =
            write_ground_truth(project, file, labelled_only);
        CHECK(done.written);
        CHECK(done.labels == one["labels"].get<size_t>());
        CHECK(done.images == one["images"].get<size_t>());
        CHECK(project_to_json(project) == before);

        // The status line names the file as it was chosen.
        const std::string chosen = one["chosen"].get<std::string>();
        const std::string theirs_file = one["file"].get<std::string>();
        CHECK(ground_truth_file_name(chosen) == theirs_file);
        const std::string status = labelled_only
            ? exported_labelled_status(done.labels, done.images, theirs_file)
            : exported_status(done.labels, theirs_file);
        CHECK(status == one["status"].get<std::string>());
        CHECK(done.message ==
              (labelled_only
                   ? exported_labelled_status(done.labels, done.images, file)
                   : exported_status(done.labels, file)));

        const std::string mine = bytes_of(from_utf8(file));
        const std::string theirs =
            bytes_of(from_utf8(kFixtures + one["expected"].get<std::string>()));
        REQUIRE_FALSE(theirs.empty());
        if (name == "plain") {
            // Nothing in it comes from PROJ: the very same bytes.
            CHECK(mine == theirs);
        }
        Json folded = Json::parse(mine);
        std::vector<std::string> differences;
        compare(folded, Json::parse(theirs), CompareOptions{}, differences);
        INFO(joined(differences));
        CHECK(differences.empty());
        CHECK(file_text(folded) == theirs);
        // What was written is what ground_truth_json says is written.
        CHECK(mine == file_text(ground_truth_json(project, labelled_only)));
        // No temporary file is left beside it.
        CHECK_FALSE(std::filesystem::exists(from_utf8(file + ".tmp")));
        std::filesystem::remove(from_utf8(file));
    }
}

TEST_CASE("The labelled-only export leaves out exactly the images without "
          "labels",
          "[gt_export]") {
    for (const char* name : {"survey", "plain", "labelled", "unlabelled"}) {
        INFO(name);
        const Project project = fixture_project(name);
        const Json all = ground_truth_json(project, false);
        CHECK(all == project_to_json(project));
        Json expected = all;
        expected["images"] = Json::array();
        for (const Json& image : all["images"]) {
            if (!image["labels"].empty()) expected["images"].push_back(image);
        }
        CHECK(ground_truth_json(project, true) == expected);
    }
    // The fixtures do have images that are left out, and one that has none.
    CHECK(ground_truth_json(fixture_project("survey"), true)["images"].size() ==
          4);
    CHECK(project_to_json(fixture_project("survey"))["images"].size() == 6);
    CHECK(ground_truth_json(fixture_project("labelled"), true) ==
          ground_truth_json(fixture_project("labelled"), false));
}

TEST_CASE("A project without labels is not exported, and is told why in the "
          "Python app's words",
          "[gt_export]") {
    REQUIRE(texts()["refusals"].size() == 2);
    for (const Json& one : texts()["refusals"]) {
        const bool labelled_only = one["labelled_only"].get<bool>();
        const Project project =
            fixture_project(one["project"].get<std::string>());
        const std::string file = scratch_file("never.json");
        std::filesystem::remove(from_utf8(file));
        const GroundTruthExport done =
            write_ground_truth(project, file, labelled_only);
        CHECK_FALSE(done.written);
        CHECK(done.message == one["text"].get<std::string>());
        CHECK(one["text"] == no_labels_to_export_text());
        CHECK(one["title"] == kExportTitle);
        CHECK_FALSE(std::filesystem::exists(from_utf8(file)));
    }
    CHECK(no_labelled_images_text() == "No labeled images to export.");
}

TEST_CASE("The export actions' captions, file names and error box are the "
          "Python app's",
          "[gt_export]") {
    const Json& all = texts();
    CHECK(all["captions"] == Json::array({kExportGroundTruthCaption,
                                          kExportLabelledOnlyCaption}));
    CHECK(all["filters"] == Json::array({kExportFileFilter}));

    CHECK(ground_truth_file_name("gt") == "gt.json");
    CHECK(ground_truth_file_name("gt.json") == "gt.json");
    CHECK(ground_truth_file_name("gt.JSON") == "gt.JSON.json");
    CHECK(ground_truth_file_name("gt.json.bak") == "gt.json.bak.json");
    CHECK(ground_truth_file_name(".json") == ".json");
    CHECK(ground_truth_file_name("json") == "json.json");

    for (const Json& one : all["failures"]) {
        CHECK(one["title"] == kExportErrorTitle);
        CHECK(export_failed_text(one["why"].get<std::string>()) ==
              one["text"].get<std::string>());
    }
}

TEST_CASE("An export that cannot be written says so and leaves nothing "
          "behind",
          "[gt_export]") {
    const Project project = fixture_project("plain");
    const std::string file = scratch_file("no such folder/out.json");
    for (const bool labelled_only : {false, true}) {
        CHECK_THROWS_AS(write_ground_truth(project, file, labelled_only),
                        std::runtime_error);
        CHECK_FALSE(std::filesystem::exists(from_utf8(file)));
    }
}
