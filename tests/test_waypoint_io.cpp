// Waypoint exchange against the Python app
// (tests/oracle/make_waypoint_io_fixtures.py made the fixtures): the GPX
// written byte for byte, every file read into the same waypoints or
// refused in the same sentence, and the same entries added to a project.
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/paths.h"
#include "core/version.h"
#include "core/waypoint_io.h"
#include "fixture_values.h"
#include "scratch.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/waypoint_io/";

std::filesystem::path scratch_file(const std::string& name) {
    const std::filesystem::path folder =
        scratch_root() / "waypoints";
    std::filesystem::create_directories(folder);
    return folder / from_utf8(name);
}

std::string with_windows_line_ends(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

void replace_all(std::string& text, const std::string& from,
                 const std::string& to) {
    for (size_t at = text.find(from); at != std::string::npos;
         at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
}

// What reading came to: the waypoints, or the sentence of the refusal.
struct Outcome {
    std::optional<WaypointsRead> read;
    std::string refusal;
};

template <class Read>
Outcome outcome_of(Read read) {
    Outcome out;
    try {
        out.read = read();
    } catch (const WaypointFileError& error) {
        out.refusal = error.what();
    }
    return out;
}

std::string shown(const Outcome& outcome) {
    if (!outcome.read) return "refused: " + outcome.refusal;
    std::string out = outcome.read->source + ", " +
                      std::to_string(outcome.read->skipped) + " skipped:";
    for (const FoundWaypoint& found : outcome.read->found) {
        out += " [" + printable(found.name) + "] " + std::to_string(found.lat) +
               "," + std::to_string(found.lon);
        if (out.size() > 600) return out + " ...";
    }
    return out;
}

bool same_found(const WaypointsRead& read, const Json& expected) {
    if (read.source != expected["source"].get<std::string>() ||
        read.skipped != expected["skipped"].get<int>() ||
        read.found.size() != expected["found"].size()) {
        return false;
    }
    for (size_t i = 0; i < read.found.size(); ++i) {
        const Json& theirs = expected["found"][i];
        if (read.found[i].name != theirs[0].get<std::string>() ||
            !same_number(read.found[i].lat, number_of(theirs[1])) ||
            !same_number(read.found[i].lon, number_of(theirs[2]))) {
            return false;
        }
    }
    return true;
}

struct Tally {
    int read = 0;
    int refused = 0;
    int own_answer = 0;
};

// Does the outcome answer the fixture's? ``path`` is the name the file
// went by, which the fixture writes as "{path}".
bool answers(const Outcome& outcome, const Json& expected,
             const std::string& path, Tally& tally) {
    if (expected.contains("cpp")) {
        ++tally.own_answer;
        const Json& cpp = expected["cpp"];
        if (cpp.is_object()) {
            return outcome.read && same_found(*outcome.read, cpp);
        }
        // Refused in this reader's own words: the file, and what about it
        // is not read here.
        const std::string& said = outcome.refusal;
        return cpp.get<std::string>() == "not read here" && !outcome.read &&
               said.rfind(path + " ", 0) == 0 &&
               (said.find("which is not read here") != std::string::npos ||
                said.find(" is UTF-16 text ") != std::string::npos);
    }
    if (expected.contains("error")) {
        ++tally.refused;
        std::string sentence = expected["error"].get<std::string>();
        replace_all(sentence, "{path}", path);
        return !outcome.read && outcome.refusal == sentence;
    }
    if (!expected.contains("found")) return false;      // Python raised
    ++tally.read;
    return outcome.read && same_found(*outcome.read, expected);
}

std::vector<Waypoint> waypoints_of(const Json& rows) {
    std::vector<Waypoint> out;
    std::int64_t id = 1;
    for (const Json& row : rows) {
        out.push_back({id++, row[0].get<std::string>(), number_of(row[1]),
                       number_of(row[2])});
    }
    return out;
}

}  // namespace

TEST_CASE("Waypoints are written as the GPX file Python writes") {
    const Json fixture = json_file(kFixtures + "write.json");
    for (const Json& entry : fixture["cases"]) {
        const std::string name = entry["case"].get<std::string>();
        INFO("case: " << name);
        const std::vector<Waypoint> waypoints =
            waypoints_of(entry["waypoints"]);
        GpxOptions options;
        // Python names itself where no creator is given; so does this
        // program, by its own version (the next test).
        options.creator = entry["creator"].is_null()
            ? "GeoLabeller " + fixture["app_version"].get<std::string>()
            : entry["creator"].get<std::string>();
        options.created = fixture["created"].get<std::string>();
        const std::string expected =
            file_bytes(kFixtures + "written/" + name + ".gpx");
        REQUIRE_FALSE(expected.empty());
        CHECK(with_windows_line_ends(gpx_document(waypoints, options)) ==
              expected);

        const std::filesystem::path file =
            scratch_file(name + " \xC3\xA9t\xC3\xA9 \xE8\x88\xB9.gpx");
        CHECK(write_gpx(file, waypoints, options) ==
              entry["count"].get<int>());
        CHECK(file_bytes(to_utf8(file)) == expected);

        // And read back from the disk, Python's file and this one alike.
        Tally tally;
        const std::string theirs = kFixtures + "written/" + name + ".gpx";
        const Outcome from_theirs =
            outcome_of([&] { return read_waypoints(from_utf8(theirs)); });
        INFO("read back: " << shown(from_theirs));
        CHECK(answers(from_theirs, entry["read"], theirs, tally));
        const Outcome from_mine =
            outcome_of([&] { return read_waypoints(file); });
        CHECK(answers(from_mine, entry["read"], to_utf8(file), tally));
        std::filesystem::remove(file);
    }
    CHECK(fixture["cases"].size() >= 6);
    CHECK(std::string(kGpxExtension) ==
          fixture["extension"].get<std::string>());
}

TEST_CASE("Unless told otherwise a GPX file names this build and now") {
    const std::string document = gpx_document({});
    CHECK(document.find(std::string("creator=\"GeoLabeller ") + version() +
                        "\"") != std::string::npos);
    const std::string opening = "<time>";
    const size_t at = document.find(opening);
    REQUIRE(at != std::string::npos);
    const std::string moment = document.substr(at + opening.size(), 20);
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
    const std::filesystem::path nowhere =
        scratch_file("no such folder") / "waypoints.gpx";
    CHECK_THROWS_AS(write_gpx(nowhere, {}), std::runtime_error);
}

TEST_CASE("A file is read into the waypoints Python finds, or refused in "
          "its sentence") {
    const Json fixture = json_file(kFixtures + "read.json");
    Tally tally;
    for (const Json& entry : fixture["cases"]) {
        const std::string document = document_bytes(entry, fixture["blobs"]);
        const Json& expected =
            fixture["outcomes"][entry["outcome"].get<size_t>()];
        const Outcome outcome = outcome_of(
            [&] { return parse_waypoints(document, "{path}"); });
        INFO("case: " << entry["name"].get<std::string>());
        INFO("here:   " << shown(outcome));
        INFO("Python: " << expected.dump().substr(0, 600));
        CHECK(answers(outcome, expected, "{path}", tally));
    }
    CHECK(tally.read > 300);
    CHECK(tally.refused > 500);
    CHECK(tally.own_answer > 20);
}

TEST_CASE("A file cut short or a byte shorter is read or refused as "
          "Python does") {
    const Json fixture = json_file(kFixtures + "read.json");
    for (const char* kind : {"gpx", "project"}) {
        const Json& derived = fixture["derived"][kind];
        const std::string base =
            document_bytes(derived["base"], fixture["blobs"]);
        const auto rows = derived["read"].get<std::vector<size_t>>();
        size_t row = 0;
        Tally tally;
        int wrong = 0;
        for_each_derived(
            base, from_hex(derived["put"].get<std::string>()),
            from_hex(derived["add"].get<std::string>()),
            [&](const std::string& document, bool cut_or_dropped) {
                if (!cut_or_dropped) return;
                REQUIRE(row < rows.size());
                const Json& expected = fixture["outcomes"][rows[row]];
                const Outcome outcome = outcome_of(
                    [&] { return parse_waypoints(document, "{path}"); });
                if (!answers(outcome, expected, "{path}", tally)) {
                    if (++wrong <= 5) {
                        INFO(kind << " row " << row << ": "
                                  << printable(document));
                        INFO("here:   " << shown(outcome));
                        INFO("Python: " << expected.dump().substr(0, 600));
                        CHECK(false);
                    }
                }
                ++row;
            });
        CHECK(row == rows.size());
        CHECK(wrong == 0);
        CHECK(tally.read > 80);
        CHECK(tally.refused > 250);
    }
}

TEST_CASE("A file that cannot be opened is refused in Python's sentence") {
    const Json fixture = json_file(kFixtures + "write.json");
    const auto refusal = [&](const std::filesystem::path& file) {
        return outcome_of([&] { return read_waypoints(file); }).refusal;
    };
    const auto sentence = [&](const char* key,
                              const std::filesystem::path& file) {
        std::string text = fixture["files"][key].get<std::string>();
        replace_all(text, "{path}", to_utf8(file));
        return text;
    };
    const std::filesystem::path missing = scratch_file("no such file.gpx");
    CHECK(refusal(missing) == sentence("missing", missing));
    const std::filesystem::path folder = scratch_file("x").parent_path();
#ifdef _WIN32
    CHECK(refusal(folder) == sentence("folder", folder));
#else
    // Windows refuses a folder opened as a file with "Permission denied";
    // elsewhere the system says what it is, and Python passes that on.
    CHECK(refusal(folder) ==
          "Could not read " + to_utf8(folder) + ": Is a directory");
#endif

    // The file's name is given as it was asked for, beyond ASCII too.
    const std::filesystem::path odd =
        scratch_file("w\xC3\xA4ypoints \xE8\x88\xB9.gpx");
    {
        std::ofstream out(odd, std::ios::binary | std::ios::trunc);
        out << "<kml/>";
    }
    CHECK(refusal(odd) == to_utf8(odd) + " is XML but not GPX (its root "
                                         "element is <kml>).");
    std::filesystem::remove(odd);
}

TEST_CASE("The entries to add are the ones Python plans, and are added "
          "as it adds them") {
    const Json fixture = json_file(kFixtures + "plan.json");
    int added = 0;
    int here_already = 0;
    for (const Json& entry : fixture["plans"]) {
        INFO("plan: " << entry["name"].get<std::string>());
        Project project;
        for (const Json& row : entry["have"]) {
            project.waypoints.push_back(
                {row[0].get<std::int64_t>(), row[1].get<std::string>(),
                 number_of(row[2]), number_of(row[3])});
        }
        project.next_waypoint_id = entry["next_id"].get<std::int64_t>();
        std::vector<FoundWaypoint> found;
        for (const Json& row : entry["found"]) {
            found.push_back({row[0].get<std::string>(), number_of(row[1]),
                             number_of(row[2])});
        }

        const WaypointImportPlan plan = plan_import(project, found);
        CHECK(plan.already == entry["already"].get<int>());
        const auto fresh = entry["fresh"].get<std::vector<size_t>>();
        REQUIRE(plan.fresh.size() == fresh.size());
        for (size_t i = 0; i < fresh.size(); ++i) {
            INFO("entry " << i << " is the file's " << fresh[i]);
            CHECK(plan.fresh[i].name == found[fresh[i]].name);
            CHECK(same_number(plan.fresh[i].lat, found[fresh[i]].lat));
            CHECK(same_number(plan.fresh[i].lon, found[fresh[i]].lon));
        }
        added += static_cast<int>(fresh.size());
        here_already += plan.already;

        const size_t before = project.waypoints.size();
        const std::vector<Waypoint> made = apply_import(project, plan.fresh);
        REQUIRE(made.size() == entry["made"].size());
        REQUIRE(project.waypoints.size() == before + made.size());
        for (size_t i = 0; i < made.size(); ++i) {
            const Json& theirs = entry["made"][i];
            INFO("made " << i);
            CHECK(made[i].id == theirs[0].get<std::int64_t>());
            CHECK(made[i].name == theirs[1].get<std::string>());
            CHECK(same_number(made[i].lat, number_of(theirs[2])));
            CHECK(same_number(made[i].lon, number_of(theirs[3])));
            // The project holds what was handed back.
            CHECK(project.waypoints[before + i].id == made[i].id);
            CHECK(project.waypoints[before + i].name == made[i].name);
        }
        CHECK(project.next_waypoint_id ==
              entry["next_id_after"].get<std::int64_t>());
    }
    CHECK(added > 400);
    CHECK(here_already > 400);
}

TEST_CASE("Two positions are the same place where Python says they are") {
    const Json fixture = json_file(kFixtures + "plan.json");
    int same = 0;
    for (const Json& pair : fixture["pairs"]) {
        INFO("pair: " << pair.dump());
        const bool expected = pair[4].get<bool>();
        CHECK(same_place({number_of(pair[0]), number_of(pair[1])},
                         {number_of(pair[2]), number_of(pair[3])}) ==
              expected);
        if (expected) ++same;
    }
    CHECK(same > 30);
    CHECK(fixture["pairs"].size() - static_cast<size_t>(same) > 30);
    CHECK(kSamePlaceDeg == fixture["same_place_deg"].get<double>());
}
