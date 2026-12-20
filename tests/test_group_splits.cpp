// Train / validate / test by group (project format 5.4): the rules as the
// Python app has them (tests/oracle/make_group_splits_fixtures.py made the
// fixture), the field in the project file, and a group's set through the
// session - given, dragged with its group, removed with it, saved.

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/canonical_path.h"
#include "core/group_splits.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "core/settings.h"
#include "json_compare.h"
#include "scratch.h"
#include "view/session.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using namespace geolabeller::view;

namespace {

const std::string kRules =
    std::string(GEOLABELLER_FIXTURES) + "/group_splits/rules.json";
const std::string kProjects = std::string(GEOLABELLER_FIXTURES) + "/project/";

// A folder of this run's own for one test's files, empty at the start.
std::filesystem::path scratch_dir(const std::string& name) {
    const std::filesystem::path dir = scratch_root() / "group_splits" / name;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

SplitsByGroup entries_of(const Json& data) {
    SplitsByGroup out;
    for (const auto& [group, split] : data.items()) {
        out[group] = split.get<std::string>();
    }
    return out;
}

// A session over image files that exist only as headers.
struct Bench {
    Settings settings;
    std::map<std::string, FileHeader> files;
    Session session;

    Bench()
        : session(settings,
                  [this](const std::string& path) -> std::optional<FileHeader> {
                      const auto found = files.find(path);
                      if (found == files.end()) return std::nullopt;
                      return found->second;
                  }) {
        session.camera().resize(800, 600);
        session.tick(100.0);
    }

    // An image in latitude and longitude, a tenth of a degree a side.
    LayerId add(const std::string& name, const std::string& group,
                double west) {
        FileHeader header;
        header.width = 1000;
        header.height = 1000;
        header.affine = {0.0001, 0.0, west, 0.0, -0.0001, 50.0};
        header.crs.epsg = 4326;
        const std::string path = canonical_path(
            "C:/imagery/" + (group.empty() ? std::string() : group + "/") +
            name + ".tif");
        files[path] = header;
        session.add_images({path}, group, true);
        return session.scene().id_of(path);
    }

    // survey > s1, s2, day2 > d1        area > a1
    void two_folders() {
        add("s1", "survey", 10.0);
        add("s2", "survey", 10.2);
        add("d1", "survey/day2", 10.4);
        add("a1", "area", 10.6);
    }

    const SplitsByGroup& splits() { return session.project().group_splits; }
    TreeNode* group(const std::string& path) {
        return session.tree().ensure_group(path);
    }
    std::string set_of(LayerId id) {
        const Layer* layer = session.scene().get(id);
        REQUIRE(layer != nullptr);
        const ImageEntry* image = session.project().image(layer->path);
        REQUIRE(image != nullptr);
        return split_of(splits(), image->group);
    }
};

}  // namespace

// -- the rules, as the Python app's ---------------------------------------------------

TEST_CASE("The sets and their names are the Python app's", "[group_splits]") {
    const Json rules = read_json(kRules);
    REQUIRE(rules["choices"].size() == kSplitChoices.size());
    for (size_t i = 0; i < kSplitChoices.size(); ++i) {
        const std::string choice = rules["choices"][i].get<std::string>();
        CHECK(kSplitChoices[i] == choice);
        CHECK(is_split_choice(choice));
        CHECK(is_split(choice) == (i < rules["splits"].size()));
        CHECK(split_title(choice) == rules["titles"][i].get<std::string>());
    }
    CHECK(rules["splits"].size() == 3);
    for (const char* word : {"", "Train", "TRAIN", "holdout", " train"}) {
        CHECK_FALSE(is_split_choice(word));
        CHECK(split_title(word).empty());
    }
}

TEST_CASE("What a group is given is its own entry or the nearest above it",
          "[group_splits]") {
    const Json rules = read_json(kRules);
    REQUIRE(rules["resolve"].size() >= 100);
    for (const Json& one : rules["resolve"]) {
        // An entry that is no set is looked past: such a fixture row is
        // made here as it is handed over, not through the file reader.
        const SplitsByGroup entries = entries_of(one[0]);
        const std::string path = one[1].get<std::string>();
        CAPTURE(one[0].dump(), path);
        const GivenSplit given = resolve_split(entries, path);
        CHECK(given.split == one[2][0].get<std::string>());
        CHECK(given.group == one[2][1].get<std::string>());
        CHECK(split_of(entries, path) == one[3].get<std::string>());
    }
}

TEST_CASE("A group given a set keeps an entry only when it says something",
          "[group_splits]") {
    const Json rules = read_json(kRules);
    REQUIRE(rules["set"].size() >= 300);
    size_t changes = 0;
    for (const Json& run : rules["set"]) {
        SplitsByGroup entries = entries_of(run["start"]);
        CAPTURE(run["start"].dump());
        for (const Json& step : run["steps"]) {
            const std::string path = step[0].get<std::string>();
            const std::string word = step[1].get<std::string>();
            CAPTURE(path, word);
            const bool changed = set_split(entries, path, word);
            CHECK(changed == step[2].get<bool>());
            CHECK(entries == entries_of(step[3]));
            changes += changed ? 1 : 0;
        }
    }
    CHECK(changes >= 200);
}

TEST_CASE("Only the four words are read from a file", "[group_splits]") {
    const Json rules = read_json(kRules);
    REQUIRE(rules["read"].size() >= 10);
    for (const Json& one : rules["read"]) {
        CAPTURE(one[0].dump());
        const SplitsByGroup read = group_splits_from_json(one[0]);
        CHECK(read == entries_of(one[1]));
        // Written back by group path, in order, and read the same again.
        const Json written = group_splits_to_json(read);
        CHECK(written == one[1]);
        CHECK(dump_as_python(written) == dump_as_python(one[1]));
        CHECK(group_splits_from_json(written) == read);
    }
    CHECK(group_splits_from_json(Json()).empty());
}

TEST_CASE("The status line names the group and its set", "[group_splits]") {
    const Json rules = read_json(kRules);
    REQUIRE(rules["describe"].size() == 12);
    for (const Json& one : rules["describe"]) {
        CHECK(describe_split(one[0].get<std::string>(),
                             one[1].get<std::string>()) ==
              one[2].get<std::string>());
    }
    CHECK(describe_split("survey", "") == "\"survey\" is in no set");
}

// -- the project file -------------------------------------------------------------------

TEST_CASE("The sets are a field of the project file", "[group_splits]") {
    // The Python app's file: read, and written back the same
    // (test_project compares the whole text).
    const Project survey =
        load_project(from_utf8(kProjects + "written/survey.geolabel"));
    const SplitsByGroup expected = {
        {"pictures", "test"},     {"survey", "train"},
        {"survey/custom", "none"}, {"survey/north", "validate"},
        {"\xc3\x85land/pass", "test"}};
    CHECK(survey.group_splits == expected);
    const Json written = project_to_json(survey);
    REQUIRE(written.contains("group_splits"));
    CHECK(written["version"] == "5.4");
    // By group path, in the order of the paths.
    std::vector<std::string> order;
    for (const auto& [group, split] : written["group_splits"].items()) {
        order.push_back(group);
    }
    CHECK(order == std::vector<std::string>{"pictures", "survey",
                                            "survey/custom", "survey/north",
                                            "\xc3\x85land/pass"});
    // After the display settings and before Model Review's memory, where
    // the Python app writes it.
    std::vector<std::string> keys;
    for (const auto& [key, value] : written.items()) keys.push_back(key);
    const auto at = std::find(keys.begin(), keys.end(), "group_splits");
    REQUIRE(at != keys.begin());
    CHECK(*(at - 1) == "display_settings");

    // Every image is in the set of its group, or of a group above it.
    std::map<std::string, std::string> by_group;
    for (const auto& image : survey.images()) {
        by_group[image->group] = split_of(survey.group_splits, image->group);
    }
    CHECK(by_group.at("survey/north") == "validate");
    CHECK(by_group.at("survey/custom").empty());
    CHECK(by_group.at("survey/local") == "train");
}

TEST_CASE("A project with no sets has no such field", "[group_splits]") {
    const Project empty =
        load_project(from_utf8(kProjects + "written/empty.geolabel"));
    CHECK(empty.group_splits.empty());
    const Json written = project_to_json(empty);
    CHECK_FALSE(written.contains("group_splits"));
    CHECK(written["version"] == "5.4");
}

TEST_CASE("A 5.3 file opens, with no sets, and is saved as 5.4",
          "[group_splits]") {
    Json file = read_json(kProjects + "tolerant/format_5_3.json");
    REQUIRE(file["version"] == "5.3");
    const Project project = project_from_json(file);
    CHECK(project.group_splits.empty());
    CHECK(project.image_count() == 1);
    CHECK(project_to_json(project)["version"] == "5.4");
    // What a 5.3 file says under the name is read all the same: the field
    // is looked for, not the number.
    file["group_splits"] = {{"gt", "test"}};
    CHECK(project_from_json(file).group_splits ==
          SplitsByGroup{{"gt", "test"}});
}

TEST_CASE("The formats on either side are refused", "[group_splits]") {
    Json file = Json::object();
    file["classes"] = Json::array();
    file["images"] = Json::array();
    for (const char* format : {"5.3", "5.4"}) {
        file["version"] = format;
        CHECK_NOTHROW(project_from_json(file));
    }
    for (const char* format : {"5.2", "4.9", "2.0", "1.0"}) {
        file["version"] = format;
        CAPTURE(format);
        try {
            (void)project_from_json(file);
            FAIL("an older format loaded");
        } catch (const ProjectFileError& error) {
            const std::string sentence = error.what();
            CHECK(sentence.find(format) != std::string::npos);
            CHECK(sentence.find("formats 5.3 and 5.4") != std::string::npos);
            CHECK(sentence.find("Python") != std::string::npos);
        }
    }
    for (const char* format : {"5.5", "6.0", "9.9"}) {
        file["version"] = format;
        CAPTURE(format);
        try {
            (void)project_from_json(file);
            FAIL("a newer format loaded");
        } catch (const ProjectFileError& error) {
            const std::string sentence = error.what();
            CHECK(sentence.find("newer than this program reads (5.4)") !=
                  std::string::npos);
        }
    }
}

TEST_CASE("Combined, the first project's sets win and the second's fill in",
          "[group_splits]") {
    const Project first =
        load_project(from_utf8(kProjects + "written/survey.geolabel"));
    const Project second =
        load_project(from_utf8(kProjects + "written/second.geolabel"));
    REQUIRE(second.group_splits ==
            SplitsByGroup{{"survey", "test"},
                          {"survey/south", "train"},
                          {"wrecks", "validate"}});
    const Project combined = combine_projects(first, second);
    SplitsByGroup expected = first.group_splits;
    expected["survey/south"] = "train";
    expected["wrecks"] = "validate";
    CHECK(combined.group_splits == expected);
    CHECK(combined.group_splits.at("survey") == "train");
    // As the Python app's Combine wrote it.
    const Json theirs = read_json(kProjects + "combined.geolabel");
    CHECK(project_to_json(combined)["group_splits"] == theirs["group_splits"]);
}

TEST_CASE("A set is part of what would be saved", "[group_splits]") {
    Project project =
        load_project(from_utf8(kProjects + "written/second.geolabel"));
    const std::string before = content_digest(project);
    project.group_splits["survey"] = "train";
    CHECK(content_digest(project) != before);
    project.group_splits["survey"] = "test";
    CHECK(content_digest(project) == before);
}

// -- through the session ----------------------------------------------------------------

TEST_CASE("A group is given a set, and its sub-groups with it",
          "[group_splits]") {
    Bench b;
    b.two_folders();
    const LayerId s1 = b.session.scene().order()[0];
    std::string error;
    const auto file = scratch_dir("group_splits_given") / "p.geolabel";
    REQUIRE(b.session.save_as(file, &error));
    REQUIRE_FALSE(b.session.has_unsaved_changes());

    REQUIRE(b.session.set_group_split("survey", "train"));
    CHECK(b.splits() == SplitsByGroup{{"survey", "train"}});
    CHECK(b.session.has_unsaved_changes());
    CHECK(b.session.status() == "\"survey\" is in the train set");
    CHECK(b.set_of(s1) == "train");
    for (const auto& image : b.session.project().images()) {
        CAPTURE(image->group);
        CHECK(split_of(b.splits(), image->group) ==
              (image->group == "area" ? "" : "train"));
    }
    // Not a step of the undo history: the menu takes it back.
    CHECK_FALSE(b.session.history().can_undo());

    // A sub-group of its own mind, and one in no set under a set.
    REQUIRE(b.session.set_group_split("survey/day2", "validate"));
    CHECK(b.splits() ==
          SplitsByGroup{{"survey", "train"}, {"survey/day2", "validate"}});
    REQUIRE(b.session.set_group_split("survey/day2", "none"));
    CHECK(b.splits() ==
          SplitsByGroup{{"survey", "train"}, {"survey/day2", "none"}});
    CHECK(b.session.status() == "\"survey/day2\" is in no set");
    // What it would inherit anyway is no entry of its own.
    REQUIRE(b.session.set_group_split("survey/day2", "train"));
    CHECK(b.splits() == SplitsByGroup{{"survey", "train"}});
}

TEST_CASE("The same set again is no change to the project",
          "[group_splits]") {
    Bench b;
    b.two_folders();
    REQUIRE(b.session.set_group_split("survey", "train"));
    std::string error;
    const auto file = scratch_dir("group_splits_same") / "p.geolabel";
    REQUIRE(b.session.save_as(file, &error));
    b.session.clear_status();

    CHECK_FALSE(b.session.set_group_split("survey", "train"));
    CHECK_FALSE(b.session.set_group_split("survey/day2", "train"));
    CHECK_FALSE(b.session.set_group_split("area", "none"));
    CHECK_FALSE(b.session.set_group_split("area", "holdout"));
    CHECK_FALSE(b.session.set_group_split("", "train"));
    CHECK_FALSE(b.session.has_unsaved_changes());
    CHECK(b.session.status().empty());
    CHECK(b.splits() == SplitsByGroup{{"survey", "train"}});

    // Changed and changed back: as saved again.
    REQUIRE(b.session.set_group_split("survey", "test"));
    CHECK(b.session.has_unsaved_changes());
    REQUIRE(b.session.set_group_split("survey", "train"));
    CHECK_FALSE(b.session.has_unsaved_changes());
}

TEST_CASE("Saved and opened again, the groups are in their sets",
          "[group_splits]") {
    const auto file = scratch_dir("group_splits_saved") / "sets.geolabel";
    {
        Bench b;
        b.two_folders();
        REQUIRE(b.session.set_group_split("survey", "train"));
        REQUIRE(b.session.set_group_split("survey/day2", "none"));
        REQUIRE(b.session.set_group_split("area", "test"));
        std::string error;
        REQUIRE(b.session.save_as(file, &error));
    }
    const Json written = read_json(to_utf8(file));
    CHECK(written["version"] == "5.4");
    CHECK(dump_as_python(written["group_splits"]) ==
          "{\n  \"area\": \"test\",\n  \"survey\": \"train\",\n"
          "  \"survey/day2\": \"none\"\n}");

    Bench b;
    std::string error;
    REQUIRE(b.session.open_project(file, &error));
    CHECK(b.splits() == SplitsByGroup{{"area", "test"},
                                      {"survey", "train"},
                                      {"survey/day2", "none"}});
    CHECK_FALSE(b.session.has_unsaved_changes());
    b.session.new_project();
    CHECK(b.splits().empty());
}

TEST_CASE("A dragged group takes its set along", "[group_splits]") {
    Bench b;
    b.two_folders();
    REQUIRE(b.session.set_group_split("survey", "train"));
    REQUIRE(b.session.set_group_split("survey/day2", "validate"));
    std::string error;
    const auto file = scratch_dir("group_splits_dragged") / "p.geolabel";
    REQUIRE(b.session.save_as(file, &error));

    b.session.move_node(b.group("survey"), b.group("area"));
    CHECK(b.splits() == SplitsByGroup{{"area/survey", "train"},
                                      {"area/survey/day2", "validate"}});
    CHECK(b.session.has_unsaved_changes());
    for (const auto& image : b.session.project().images()) {
        CAPTURE(image->group);
        const std::string expected =
            image->group == "area/survey"
                ? "train"
                : image->group == "area/survey/day2" ? "validate" : "";
        CHECK(split_of(b.splits(), image->group) == expected);
    }
}

TEST_CASE("A sub-group dragged out leaves the set it only inherited",
          "[group_splits]") {
    Bench b;
    b.two_folders();
    REQUIRE(b.session.set_group_split("survey", "train"));
    REQUIRE(b.session.set_group_split("area", "test"));
    b.session.move_node(b.group("survey/day2"), nullptr);
    CHECK(b.splits() == SplitsByGroup{{"area", "test"}, {"survey", "train"}});
    CHECK(split_of(b.splits(), "day2").empty());
    // ...and takes the set of the group it is dropped into.
    b.session.move_node(b.group("day2"), b.group("area"));
    CHECK(b.splits() == SplitsByGroup{{"area", "test"}, {"survey", "train"}});
    CHECK(split_of(b.splits(), "area/day2") == "test");
}

TEST_CASE("A set at the place a group is dropped stays", "[group_splits]") {
    Bench b;
    b.two_folders();
    REQUIRE(b.session.set_group_split("survey", "train"));
    REQUIRE(b.session.set_group_split("area/survey", "test"));
    b.session.move_node(b.group("survey"), b.group("area"));
    CHECK(b.splits() == SplitsByGroup{{"area/survey", "test"}});
}

TEST_CASE("An image dragged on its own moves no set", "[group_splits]") {
    Bench b;
    b.two_folders();
    const LayerId s1 = b.session.scene().order()[0];
    REQUIRE(b.session.set_group_split("survey", "train"));
    REQUIRE(b.session.set_group_split("area", "test"));
    REQUIRE(b.set_of(s1) == "train");
    b.session.move_node(b.session.tree().node_of(s1), b.group("area"));
    CHECK(b.splits() == SplitsByGroup{{"area", "test"}, {"survey", "train"}});
    // An image is in its group's set.
    CHECK(b.set_of(s1) == "test");
}

TEST_CASE("A removed group's set goes with it", "[group_splits]") {
    Bench b;
    b.two_folders();
    REQUIRE(b.session.set_group_split("survey", "train"));
    REQUIRE(b.session.set_group_split("survey/day2", "validate"));
    REQUIRE(b.session.set_group_split("area", "test"));

    // The sub-group goes: its entry with it, the group's above it stays.
    b.session.remove_nodes({b.group("survey/day2")});
    CHECK(b.splits() == SplitsByGroup{{"area", "test"}, {"survey", "train"}});
    // An image removed alone leaves its group's set be.
    b.session.remove_nodes(
        {b.session.tree().node_of(b.session.scene().order()[0])});
    CHECK(b.splits() == SplitsByGroup{{"area", "test"}, {"survey", "train"}});
    b.session.remove_nodes({b.group("survey")});
    CHECK(b.splits() == SplitsByGroup{{"area", "test"}});
}
