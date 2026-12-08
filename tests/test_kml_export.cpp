// The labels as KML, against the files the Python app writes from the
// same projects (tests/oracle/make_kml_export_fixtures.py made the
// fixtures). The comparison is of bytes: the same document, the same
// escapes, the same digits, the same line ends.
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/kml_export.h"
#include "core/paths.h"
#include "core/project_io.h"
#include "core/version.h"
#include "fixture_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures = std::string(GEOLABELLER_FIXTURES) + "/kml_export/";

const Json& fixture() {
    static const Json data = json_file(kFixtures + "cases.json");
    return data;
}

std::filesystem::path scratch_file(const std::string& name) {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / "geolabeller-tests-kml";
    std::filesystem::create_directories(folder);
    return folder / from_utf8(name);
}

// The options a case was exported with.
KmlOptions options_of(const Json& entry) {
    KmlOptions options;
    if (entry["colours"].is_object()) {
        options.colours =
            entry["colours"].get<std::map<std::string, std::string>>();
    }
    if (entry["name"].is_string()) {
        options.name = entry["name"].get<std::string>();
    }
    options.created = fixture()["created"].get<std::string>();
    options.app_version = fixture()["app_version"].get<std::string>();
    return options;
}

// As the file holds it: every line end as Python writes one on Windows.
std::string with_windows_line_ends(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

// Where two texts part, with a little of each from there; empty when
// they are the same.
std::string difference(const std::string& mine, const std::string& theirs) {
    if (mine == theirs) return {};
    size_t at = 0;
    while (at < mine.size() && at < theirs.size() && mine[at] == theirs[at]) {
        ++at;
    }
    const size_t from = at < 60 ? 0 : at - 60;
    return "they part at byte " + std::to_string(at) + " of " +
           std::to_string(mine.size()) + " and " +
           std::to_string(theirs.size()) + "\nhere:   " +
           mine.substr(from, 140) + "\nPython: " + theirs.substr(from, 140);
}

}  // namespace

TEST_CASE("A project is written as the KML document Python writes") {
    int files = 0;
    int placemarks = 0;
    for (const Json& entry : fixture()["cases"]) {
        const std::string name = entry["case"].get<std::string>();
        INFO("case: " << name);
        const Project project = load_project(from_utf8(
            kFixtures + entry["project"].get<std::string>() + ".geolabel"));
        const std::string expected = file_bytes(kFixtures + name + ".kml");
        REQUIRE_FALSE(expected.empty());

        KmlReport report;
        const std::string document =
            kml_document(project, options_of(entry), &report);
        CHECK(difference(with_windows_line_ends(document), expected) == "");

        CHECK(report.written == entry["written"].get<int>());
        CHECK(report.no_ground == entry["no_ground"].get<int>());
        CHECK(report.rejected == entry["rejected"].get<int>());
        CHECK(report.classes ==
              entry["classes"].get<std::vector<std::pair<std::string, int>>>());
        CHECK(report.summary() == entry["summary"].get<std::string>());
        ++files;
        placemarks += report.written;
    }
    CHECK(files >= 8);
    CHECK(placemarks > 50);
}

TEST_CASE("The KML file on disk is Python's file, byte for byte") {
    for (const Json& entry : fixture()["cases"]) {
        const std::string name = entry["case"].get<std::string>();
        INFO("case: " << name);
        const Project project = load_project(from_utf8(
            kFixtures + entry["project"].get<std::string>() + ".geolabel"));
        // A file name beyond ASCII, as a project's own name may be.
        const std::filesystem::path file =
            scratch_file(name + " \xC3\xA9t\xC3\xA9 \xE8\x88\xB9.kml");
        const KmlReport report = write_kml(file, project, options_of(entry));
        CHECK(difference(file_bytes(to_utf8(file)),
                         file_bytes(kFixtures + name + ".kml")) == "");
        CHECK(report.summary() == entry["summary"].get<std::string>());
        std::filesystem::remove(file);
    }
}

TEST_CASE("A file that cannot be written is an error, not a silent nothing") {
    const Project project = load_project(from_utf8(kFixtures + "empty.geolabel"));
    const std::filesystem::path nowhere =
        scratch_file("no such folder") / "labels.kml";
    CHECK_THROWS_AS(write_kml(nowhere, project), std::runtime_error);
    CHECK_FALSE(std::filesystem::exists(nowhere));
}

TEST_CASE("Unless told otherwise the document names this build and now") {
    const Project project = load_project(from_utf8(kFixtures + "bare.geolabel"));
    const std::string document = kml_document(project);
    const std::string opening =
        std::string("<description>Labels written by GeoLabeller ") +
        version() + " on ";
    const size_t at = document.find(opening);
    REQUIRE(at != std::string::npos);
    const std::string moment = document.substr(at + opening.size(), 20);
    // "2026-12-07T21:30:05Z"
    REQUIRE(moment.size() == 20);
    const std::string shape = "dddd-dd-ddTdd:dd:ddZ";
    for (size_t i = 0; i < shape.size(); ++i) {
        INFO("moment: " << moment);
        if (shape[i] == 'd') {
            CHECK((moment[i] >= '0' && moment[i] <= '9'));
        } else {
            CHECK(moment[i] == shape[i]);
        }
    }
    CHECK(document.find("<name>GeoLabeller labels</name>") !=
          std::string::npos);
}

TEST_CASE("A colour is the aabbggrr Python makes of it, or white") {
    int white = 0;
    for (const Json& entry : fixture()["colours"]) {
        INFO("colour: " << entry["rgb"].dump());
        const std::string rgb =
            entry["rgb"].is_null() ? std::string()
                                   : entry["rgb"].get<std::string>();
        const std::string expected = entry["kml"].get<std::string>();
        CHECK(kml_colour(rgb) == expected);
        if (expected == "ffffffff") ++white;
    }
    CHECK(white > 20);
    CHECK(fixture()["colours"].size() - static_cast<size_t>(white) > 20);
}

TEST_CASE("An image's path gives the file name Python's PurePath gives") {
    int nameless = 0;
    for (const Json& entry : fixture()["names"]) {
        INFO("path: " << entry["path"].dump());
        const std::string expected = entry["name"].get<std::string>();
        CHECK(kml_image_name(entry["path"].get<std::string>()) == expected);
        if (expected.empty()) ++nameless;
    }
    CHECK(nameless > 15);
    CHECK(fixture()["names"].size() > 100);
}

TEST_CASE("An export is summed up in Python's words") {
    for (const Json& entry : fixture()["summaries"]) {
        KmlReport report;
        report.written = entry["written"].get<int>();
        report.no_ground = entry["no_ground"].get<int>();
        report.rejected = entry["rejected"].get<int>();
        report.classes =
            entry["classes"].get<std::vector<std::pair<std::string, int>>>();
        CHECK(report.summary() == entry["summary"].get<std::string>());
    }
    CHECK(fixture()["summaries"].size() > 10);
    CHECK(std::string(kKmlExtension) ==
          fixture()["extension"].get<std::string>());
}
