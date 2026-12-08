// The edit history: sessions of edits, undo and redo replayed against what
// the Python app's history gave for the same operations
// (tests/oracle/make_history_fixtures.py made the fixtures), and the rules
// the history keeps by itself.
#include <algorithm>
#include <chrono>
#include <deque>
#include <filesystem>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include "core/canonical_path.h"
#include "core/history.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "json_compare.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures = std::string(GEOLABELLER_FIXTURES) + "/";

// -- the changes an operation makes to the project, as the oracle's act() -----

struct EditFailed : std::runtime_error {
    EditFailed() : std::runtime_error("an edit that goes wrong part-way") {}
};

std::optional<double> number_or_none(const Json& value) {
    if (value.is_null()) return std::nullopt;
    return value.get<double>();
}

std::vector<std::string> texts(const Json& values) {
    return values.get<std::vector<std::string>>();
}

void set_image_field(ImageEntry& image, const std::string& field,
                     const Json& value) {
    if (field == "hard_negative_source") {
        image.hard_negative_source = value.get<bool>();
    } else if (field == "location") {
        image.location = value.get<std::string>();
    } else if (field == "group") {
        image.group = value.get<std::string>();
    } else if (field == "original_width") {
        image.original_width = value.get<int>();
    } else if (field == "original_height") {
        image.original_height = value.get<int>();
    } else if (field == "affine_coeffs") {
        if (value.is_null()) {
            image.affine.reset();
        } else {
            image.affine = value.get<std::array<double, 6>>();
        }
    } else if (field == "crs_epsg") {
        if (value.is_null()) {
            image.crs_epsg.reset();
        } else {
            image.crs_epsg = value.get<int>();
        }
    } else if (field == "crs_wkt") {
        image.crs_wkt = value.is_null() ? std::string()
                                        : value.get<std::string>();
    } else {
        FAIL("no such image field: " << field);
    }
}

void set_label_field(Label& label, const std::string& field,
                     const Json& value) {
    if (field == "class_name") {
        label.class_name = value.get<std::string>();
    } else if (field == "description") {
        label.description = value.get<std::string>();
    } else if (field == "review") {
        label.review = value.get<std::string>();
    } else if (field == "confidence") {
        label.confidence = value.get<int>();
    } else if (field == "length_m") {
        label.length_m = number_or_none(value);
    } else if (field == "width_m") {
        label.width_m = number_or_none(value);
    } else if (field == "orientation_px_rad") {
        label.orientation_px_rad = number_or_none(value);
    } else if (field == "orientation_deg") {
        label.orientation_deg = number_or_none(value);
    } else if (field == "orientation_derived") {
        label.orientation_derived = value.get<bool>();
    } else if (field == "masks") {
        label.masks = value;
    } else if (field == "attribution") {
        label.attribution = value;
    } else {
        FAIL("no such label field: " << field);
    }
}

void act(Project& project, const Json& a) {
    const std::string do_ = a["do"].get<std::string>();
    const auto text = [&](const char* key) {
        return a[key].get<std::string>();
    };
    const auto id = [&](const char* key) { return a[key].get<LabelId>(); };
    if (do_ == "add_image") {
        project.add_image(text("path"), text("name"), text("group"),
                          a["width"].get<int>(), a["height"].get<int>());
    } else if (do_ == "remove_image") {
        project.remove_image(text("path"));
    } else if (do_ == "set_image") {
        if (ImageEntry* image = project.image(text("path"))) {
            set_image_field(*image, text("field"), a["value"]);
        }
    } else if (do_ == "add_label") {
        project.add_label(text("class_name"), a["x"].get<double>(),
                          a["y"].get<double>(), number_or_none(a["lon"]),
                          number_or_none(a["lat"]), text("name"),
                          text("group"), text("path"), text("description"));
    } else if (do_ == "put_label") {
        Label label;
        label.id = id("id");
        label.class_name = text("class_name");
        label.pixel_x = a["x"].get<double>();
        label.pixel_y = a["y"].get<double>();
        label.lon = number_or_none(a["lon"]);
        label.lat = number_or_none(a["lat"]);
        label.unique_id = text("unique_id");
        label.object_id = text("object_id");
        project.put_label(text("path"), std::move(label));
    } else if (do_ == "remove_label") {
        project.remove_label(id("id"));
    } else if (do_ == "move_label") {
        project.move_label(id("id"), a["x"].get<double>(),
                           a["y"].get<double>(), number_or_none(a["lon"]),
                           number_or_none(a["lat"]), text("path"),
                           text("name"), text("group"));
    } else if (do_ == "set_label") {
        if (const auto found = project.find_label(id("id"))) {
            set_label_field(*found.label, text("field"), a["value"]);
        }
    } else if (do_ == "mask_rle_append") {
        project.find_label(id("id")).label->masks[0]["rle"].push_back(
            a["value"]);
    } else if (do_ == "link") {
        project.link_labels(id("first"), id("second"));
    } else if (do_ == "unlink") {
        project.unlink_label(id("id"));
    } else if (do_ == "set_group_id") {
        project.set_group_id(id("id"), text("text"));
    } else if (do_ == "add_class") {
        project.add_class(text("name"));
    } else if (do_ == "remove_class") {
        project.remove_class(text("name"));
    } else if (do_ == "rename_class") {
        project.rename_class(text("old"), text("new"));
    } else if (do_ == "set_classes") {
        project.classes = texts(a["values"]);
    } else if (do_ == "set_descriptions") {
        project.descriptions = texts(a["values"]);
    } else if (do_ == "set_mask_names") {
        project.mask_names = texts(a["values"]);
    } else if (do_ == "add_waypoint") {
        project.add_waypoint(a["lat"].get<double>(), a["lon"].get<double>(),
                             text("name"));
    } else if (do_ == "remove_waypoint") {
        project.remove_waypoint(a["id"].get<std::int64_t>());
    } else if (do_ == "rename_waypoint") {
        project.rename_waypoint(a["id"].get<std::int64_t>(), text("name"));
    } else if (do_ == "clear_labels") {
        project.clear_labels();
    } else if (do_ == "reverse_labels") {
        ImageEntry* image = project.image(text("path"));
        std::reverse(image->labels.begin(), image->labels.end());
    } else if (do_ == "fail") {
        throw EditFailed();
    } else {
        FAIL("no such change: " << do_);
    }
}

// The Python app's names for the project lists. Its history can also
// carry "model_review", which this project does not have: passed over.
const std::vector<std::pair<std::string, ProjectList>> kLists = {
    {"_next_waypoint_id", ProjectList::NextWaypointId},
    {"classes", ProjectList::Classes},
    {"descriptions", ProjectList::Descriptions},
    {"mask_names", ProjectList::MaskNames},
    {"waypoints", ProjectList::Waypoints},
};

EditScope scope_of(const Json& op) {
    EditScope scope;
    scope.labels = op["labels"].get<std::vector<LabelId>>();
    scope.images = texts(op["images"]);
    for (const Json& name : op["lists"]) {
        for (const auto& [python_name, list] : kLists) {
            if (name == python_name) scope.lists.push_back(list);
        }
    }
    scope.all_labels = op["all_labels"].get<bool>();
    if (!op["coalesce"].is_null()) {
        scope.coalesce = op["coalesce"].get<std::uint64_t>();
    }
    return scope;
}

// What a step names, as the oracle's summary() says it.
Json summary(const Step& step) {
    std::vector<LabelId> ids = step.label_ids();
    std::sort(ids.begin(), ids.end());
    std::set<std::string> images;
    for (const ImageChange& change : step.images) {
        images.insert(canonical_path(change.path));
    }
    Json lists = Json::array();
    for (const auto& [python_name, list] : kLists) {
        if (step.carries(list)) lists.push_back(python_name);
    }
    Json out = Json::object();
    out["name"] = step.name;
    out["serial"] = step.serial;
    out["labels"] = ids;
    out["images"] = images;
    out["lists"] = lists;
    out["order"] = step.image_order.has_value();
    out["next_id"] = {step.next_id_before, step.next_id_after};
    return out;
}

Json names_of(const std::deque<Step>& steps) {
    Json names = Json::array();
    for (const Step& step : steps) names.push_back(step.name);
    return names;
}

// -- comparing with the Python app's project ----------------------------------------

// A fixture names what it expects many times over by its number in the
// session's pool: the whole project again.
Json expanded(const Json& pool, const Json& number) {
    Json project = pool.at(number.get<size_t>());
    for (const char* key : {"classes", "waypoints", "descriptions",
                            "mask_names", "display_settings"}) {
        if (project.contains(key)) {
            project[key] = pool.at(project[key].get<size_t>());
        }
    }
    for (Json& image : project["images"]) {
        image = pool.at(image.get<size_t>());
        for (Json& label : image["labels"]) {
            label = pool.at(label.get<size_t>());
        }
    }
    return project;
}

// The identifiers each program makes for a new label or object are its own
// random ones. What must agree is which label has which: every identifier
// of mine stands for one of theirs, and the same one, from the operation
// that made it to the end of the session.
struct Identifiers {
    std::unordered_map<std::string, std::string> theirs_of;
    std::unordered_set<std::string> taken;

    // ``mine`` as the Python app would spell it, where the two projects
    // hold the same labels in the same places.
    void translate(Json& mine, const Json& theirs) {
        if (!mine.contains("images") || !theirs.contains("images")) return;
        Json& my_images = mine["images"];
        const Json& their_images = theirs["images"];
        for (size_t i = 0; i < my_images.size() && i < their_images.size();
             ++i) {
            Json& my_labels = my_images[i]["labels"];
            const Json& their_labels = their_images[i]["labels"];
            for (size_t k = 0;
                 k < my_labels.size() && k < their_labels.size(); ++k) {
                if (my_labels[k]["id"] != their_labels[k]["id"]) continue;
                for (const char* key : {"unique_id", "object_id"}) {
                    const std::string own =
                        my_labels[k][key].get<std::string>();
                    const std::string other =
                        their_labels[k][key].get<std::string>();
                    const auto known = theirs_of.find(own);
                    if (known != theirs_of.end()) {
                        my_labels[k][key] = known->second;
                    } else if (taken.insert(other).second) {
                        theirs_of.emplace(own, other);
                        my_labels[k][key] = other;
                    }
                    // Else theirs is already another of mine's: left as it
                    // is, the comparison reports it.
                }
            }
        }
    }
};

// Every lookup the project keeps agrees with its images' own lists, also
// for the labels and objects it once held.
struct Soundness {
    std::set<LabelId> ever_labels;
    std::set<std::string> ever_objects;

    std::vector<std::string> problems(Project& project) {
        std::vector<std::string> out;
        std::set<LabelId> held;
        std::unordered_map<std::string, std::vector<LabelId>> objects;
        for (const auto& image : project.images()) {
            if (project.image(image->path) != image.get()) {
                out.push_back("image " + image->path + " is not found");
            }
            for (const Label& label : image->labels) {
                if (!held.insert(label.id).second) {
                    out.push_back("label " + std::to_string(label.id) +
                                  " is held twice");
                }
                const auto found = project.find_label(label.id);
                if (found.label != &label || found.image != image.get() ||
                    project.image_of_label(label.id) != image.get()) {
                    out.push_back("label " + std::to_string(label.id) +
                                  " is not found where it is");
                }
                objects[label.object_id].push_back(label.id);
                ever_labels.insert(label.id);
                ever_objects.insert(label.object_id);
            }
        }
        for (const LabelId id : ever_labels) {
            if (held.count(id) == 0 && (project.find_label(id) ||
                                        project.image_of_label(id))) {
                out.push_back("label " + std::to_string(id) +
                              " is gone and still found");
            }
        }
        for (const std::string& object : ever_objects) {
            std::vector<LabelId> ids = objects[object];
            std::sort(ids.begin(), ids.end());
            if (project.object_label_ids(object) != ids ||
                project.object_size(object) != ids.size()) {
                out.push_back("object " + object +
                              " is not the labels that say it");
            }
        }
        return out;
    }
};

struct Session {
    Json data;
    std::string file;
};

const std::vector<Session>& sessions() {
    static const std::vector<Session> all = [] {
        std::vector<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::directory_iterator(
                 from_utf8(kFixtures + "history"))) {
            if (entry.path().extension() == ".json") {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end());
        std::vector<Session> out;
        for (const auto& file : files) {
            const Json group = read_json(to_utf8(file));
            for (const Json& one : group) {
                out.push_back({one, to_utf8(file.filename())});
            }
        }
        return out;
    }();
    return all;
}

Project small_project() {
    Project project;
    project.classes = {"car", "boat"};
    project.add_image("C:/u/a.tif", "a", "g", 100, 100);
    project.add_image("C:/u/b.tif", "b", "g", 100, 100);
    for (int i = 0; i < 3; ++i) {
        project.add_label("car", 10.0 + i, 10.0, -75.0, 40.0, "a", "g",
                          "C:/u/a.tif");
    }
    project.add_label("boat", 50.0, 50.0, -75.0, 40.0, "b", "g",
                      "C:/u/b.tif");
    return project;
}

}  // namespace

TEST_CASE("The fixtures hold the sessions the oracle wrote", "[history]") {
    CHECK(sessions().size() >= 43);
    size_t operations = 0;
    for (const Session& session : sessions()) {
        operations += session.data["steps"].size();
    }
    CHECK(operations >= 2000);
}

TEST_CASE("A session of edits, undo and redo goes as the Python app's does",
          "[history]") {
    const size_t number =
        GENERATE_COPY(range(size_t{0}, sessions().size()));
    const Json& session = sessions()[number].data;
    const std::string name = session["name"].get<std::string>();
    CAPTURE(sessions()[number].file, name);

    const std::string start = session["start"].get<std::string>();
    Project project =
        start.empty() ? Project() : load_project(from_utf8(kFixtures + start));
    EditHistory history(session["limit"].get<size_t>());
    int heard = 0;
    history.on_change([&heard] { ++heard; });
    Identifiers identifiers;
    Soundness soundness;

    size_t step_number = 0;
    for (const Json& step : session["steps"]) {
        const Json& op = step["op"];
        const Json& expect = step["expect"];
        const std::string kind = op["op"].get<std::string>();
        CAPTURE(step_number, op.dump());
        ++step_number;

        if (kind == "edit") {
            bool recorded = false;
            try {
                recorded = history.edit(
                    project, op["name"].get<std::string>(), scope_of(op),
                    [&] {
                        for (const Json& change : op["actions"]) {
                            act(project, change);
                        }
                    });
            } catch (const EditFailed&) {
            }
            REQUIRE(recorded == expect["recorded"].get<bool>());
        } else if (kind == "outside") {
            for (const Json& change : op["actions"]) act(project, change);
        } else if (kind == "undo" || kind == "redo") {
            const Step* done = kind == "undo" ? history.undo(project)
                                              : history.redo(project);
            const Json returned = done == nullptr ? Json() : Json(done->name);
            REQUIRE(returned == expect["returned"]);
        } else if (kind == "forget") {
            history.forget_images(texts(op["paths"]));
        } else if (kind == "clear") {
            history.clear();
        } else if (kind == "push_order") {
            Step made;
            made.name = op["name"].get<std::string>();
            made.image_order =
                ImageOrder{texts(op["before"]), texts(op["after"])};
            history.push(std::move(made));
        } else {
            FAIL("no such operation: " << kind);
        }

        // The project, as Save would write it.
        const Json theirs = expanded(session["pool"], expect["project"]);
        Json mine = project_to_json(project);
        identifiers.translate(mine, theirs);
        std::vector<std::string> differences;
        compare(mine, theirs, CompareOptions{}, differences);
        INFO(joined(differences));
        REQUIRE(differences.empty());
        const std::vector<std::string> unsound = soundness.problems(project);
        INFO(joined(unsound));
        REQUIRE(unsound.empty());

        // The history.
        REQUIRE(history.can_undo() == expect["can_undo"].get<bool>());
        REQUIRE(history.can_redo() == expect["can_redo"].get<bool>());
        REQUIRE(history.undo_name() == expect["undo_name"].get<std::string>());
        REQUIRE(history.redo_name() == expect["redo_name"].get<std::string>());
        REQUIRE(history.size() == expect["length"].get<size_t>());
        const EditHistory::Position position = history.position();
        REQUIRE(position.depth == expect["position"][0].get<size_t>());
        REQUIRE(position.serial ==
                expect["position"][1].get<std::uint64_t>());
        REQUIRE(heard == expect["heard"].get<int>());
        const auto step_on = [&](const std::deque<Step>& steps,
                                 const char* key) {
            const Json mine_on =
                steps.empty() ? Json() : summary(steps.back());
            const Json theirs_on =
                expect[key].is_null()
                    ? Json()
                    : session["pool"].at(expect[key].get<size_t>());
            INFO(key << ": " << mine_on.dump() << " / " << theirs_on.dump());
            REQUIRE(mine_on == theirs_on);
        };
        step_on(history.undo_steps(), "top");
        step_on(history.redo_steps(), "next");
        if (expect.contains("undo_names")) {
            REQUIRE(names_of(history.undo_steps()) == expect["undo_names"]);
            REQUIRE(names_of(history.redo_steps()) == expect["redo_names"]);
        }
    }
}

TEST_CASE("Every edit, undone, leaves the project it found; redone, the "
          "project it made",
          "[history]") {
    // Edits of every kind picked by a seeded generator. After each one
    // that made a step: undo, and the content digest is the one from
    // before; redo, and it is the one from after. Then a walk back and
    // forth through the whole history, every digest in its place.
    const unsigned seed = GENERATE(1u, 2u, 3u);
    CAPTURE(seed);
    std::mt19937 rng(seed);
    const auto below = [&](size_t n) {
        return static_cast<size_t>(rng() % static_cast<unsigned>(n));
    };
    const auto chance = [&](unsigned percent) {
        return rng() % 100u < percent;
    };

    Project project;
    project.classes = {"car", "boat", "tug"};
    std::vector<std::string> paths;
    for (int i = 0; i < 5; ++i) {
        paths.push_back("C:/p/img" + std::to_string(i) + ".tif");
        project.add_image(paths.back(), "img" + std::to_string(i), "g", 400,
                          300);
    }
    for (int i = 0; i < 20; ++i) {
        project.add_label(project.classes[below(3)], 1.0 + i, 2.0 + i,
                          14.5, 44.5, "", "g", paths[below(paths.size())]);
    }

    const size_t limit = seed == 3u ? 7 : kHistoryLimit;
    EditHistory history(limit);
    Soundness soundness;
    // The digest at each depth of the undo stack, deepest first.
    std::deque<std::string> behind{content_digest(project)};
    int made = 0;

    const auto ids = [&] {
        std::vector<LabelId> all;
        for (const auto& image : project.images()) {
            for (const Label& label : image->labels) all.push_back(label.id);
        }
        return all;
    };
    const auto object_ids = [&](std::vector<LabelId> of) {
        std::vector<LabelId> all = of;
        for (const LabelId id : of) {
            for (const auto& found : project.linked_labels(id)) {
                all.push_back(found.label->id);
            }
        }
        return all;
    };
    const auto recorded = [&](std::string_view name, EditScope scope,
                              const std::function<void()>& change) {
        const std::string before = content_digest(project);
        const bool joins = scope.coalesce && history.can_undo() &&
                           history.undo_steps().back().token ==
                               scope.coalesce &&
                           history.undo_steps().back().name == name;
        const bool pushed = history.edit(project, name, scope, change);
        const std::string after = content_digest(project);
        REQUIRE(soundness.problems(project).empty());
        if (!pushed) {
            REQUIRE(after == before);
            return;
        }
        ++made;
        if (joins) {
            // One step with the report before it: undone together, which
            // the walk below checks.
            behind.back() = after;
            return;
        }
        behind.push_back(after);
        if (behind.size() > history.size() + 1) behind.pop_front();
        REQUIRE(behind.size() == history.size() + 1);
        REQUIRE(history.undo(project) != nullptr);
        REQUIRE(content_digest(project) == before);
        REQUIRE(soundness.problems(project).empty());
        REQUIRE(history.redo(project) != nullptr);
        REQUIRE(content_digest(project) == after);
        REQUIRE(soundness.problems(project).empty());
    };

    for (int round = 0; round < 400; ++round) {
        const std::vector<LabelId> all = ids();
        const size_t kind = below(20);
        CAPTURE(round, kind);
        const LabelId one = all.empty() ? 0 : all[below(all.size())];
        const LabelId two = all.empty() ? 0 : all[below(all.size())];
        const std::string path = paths[below(paths.size())];
        if (kind < 4 || all.size() < 6) {
            // On an image the project has no entry for, the label makes
            // the entry: the image is named then, so undo takes it away.
            EditScope scope;
            if (!project.has_image(path)) scope.images = {path};
            recorded("Place label", scope, [&] {
                project.add_label(project.classes.empty()
                                      ? "car"
                                      : project.classes[below(
                                            project.classes.size())],
                                  5.0 + round, 7.0, 14.0, 44.0, "", "g",
                                  path, chance(30) ? "moored" : "");
            });
        } else if (kind == 4) {
            recorded("Remove label", {.labels = {one}},
                     [&] { project.remove_label(one); });
        } else if (kind == 5) {
            // Onto another image, sometimes one the project has not got.
            std::string target = path;
            if (chance(25)) {
                target = "C:/p/new" + std::to_string(round) + ".tif";
                paths.push_back(target);
            }
            EditScope scope{.labels = {one}};
            if (!project.has_image(target)) scope.images = {target};
            recorded("Move label", scope, [&] {
                project.move_label(one, 3.0, 4.0 + round, std::nullopt,
                                   std::nullopt, target, "moved", "g");
                project.find_label(one).label->masks = Json::array();
            });
        } else if (kind == 6) {
            recorded("Describe label", {.labels = {one}}, [&] {
                project.find_label(one).label->description =
                    chance(50) ? "wake" : "";
            });
        } else if (kind == 7) {
            // Box Link: one report per label, one step.
            const std::uint64_t token = history.turn_token();
            for (const LabelId other : {two, all[below(all.size())]}) {
                recorded("Link labels",
                         {.labels = object_ids({one, other}),
                          .coalesce = token},
                         [&] { project.link_labels(one, other); });
            }
            history.end_turn();
        } else if (kind == 8) {
            recorded("Unlink label", {.labels = object_ids({one})},
                     [&] { project.unlink_label(one); });
        } else if (kind == 9) {
            recorded("Set group ID", {.labels = object_ids({one})}, [&] {
                project.set_group_id(one, chance(50) ? " tow-7 " : "");
            });
        } else if (kind == 10) {
            const std::string name = chance(50) ? "barge" : "car";
            const bool is_new =
                std::find(project.classes.begin(), project.classes.end(),
                          name) == project.classes.end();
            EditScope scope{.labels = object_ids({one})};
            if (is_new) scope.lists = {ProjectList::Classes};
            recorded("Change class", scope, [&] {
                project.add_class(name);
                for (const LabelId id : scope.labels) {
                    project.find_label(id).label->class_name = name;
                }
            });
        } else if (kind == 11) {
            recorded("Paint mask", {.labels = {one}}, [&] {
                Json mask = Json::object();
                mask["name"] = "hull";
                mask["rle"] = std::to_string(round) + ",5,10";
                project.find_label(one).label->masks.push_back(mask);
                project.find_label(one).label->confidence = 1 + round % 5;
            });
        } else if (kind == 12) {
            if (project.classes.empty()) continue;
            const std::string gone =
                project.classes[below(project.classes.size())];
            recorded("Edit classes",
                     {.lists = {ProjectList::Classes}, .all_labels = true},
                     [&] {
                         project.remove_class(gone);
                         project.add_class("wreck");
                     });
        } else if (kind == 13) {
            if (project.classes.empty()) continue;
            const std::string old =
                project.classes[below(project.classes.size())];
            std::vector<LabelId> of_class;
            for (const auto& image : project.images()) {
                for (const Label& label : image->labels) {
                    if (label.class_name == old) of_class.push_back(label.id);
                }
            }
            recorded("Rename class",
                     {.labels = of_class, .lists = {ProjectList::Classes}},
                     [&] {
                         project.rename_class(old, chance(50) ? "van" : "car");
                     });
        } else if (kind == 14) {
            recorded("Waypoints",
                     {.lists = {ProjectList::Waypoints,
                                ProjectList::NextWaypointId}},
                     [&] {
                         if (project.waypoints.size() > 2 && chance(50)) {
                             project.remove_waypoint(project.waypoints[0].id);
                         } else {
                             project.add_waypoint(40.0, -75.0 + round);
                         }
                     });
        } else if (kind == 15) {
            // A flag, sometimes on an image the project has no entry for.
            const bool fresh = chance(30);
            const std::string target =
                fresh ? "C:/p/flag" + std::to_string(round) + ".tif" : path;
            if (fresh) paths.push_back(target);
            recorded("Flag hard negative", {.images = {target}}, [&] {
                ImageEntry& image =
                    project.add_image(target, "flagged", "g", 10, 10);
                image.hard_negative_source = !image.hard_negative_source;
                image.location = chance(50) ? "Bay" : "";
            });
        } else if (kind == 16) {
            // Remove Missing Images: an image and what is on it.
            if (project.image_count() < 4) continue;
            const ImageEntry* image = project.image(path);
            if (image == nullptr) continue;
            std::vector<LabelId> on_it;
            for (const Label& label : image->labels) on_it.push_back(label.id);
            recorded("Remove missing images",
                     {.labels = on_it, .images = {path}},
                     [&] { project.remove_image(path); });
        } else if (kind == 17) {
            // Re-seat: the record follows a cropped file.
            ImageEntry* image = project.image(path);
            if (image == nullptr || image->labels.empty()) continue;
            std::vector<LabelId> on_it;
            for (const Label& label : image->labels) on_it.push_back(label.id);
            recorded("Re-seat labels", {.labels = on_it, .images = {path}},
                     [&] {
                         image->original_width = 300 + round;
                         image->affine = std::array<double, 6>{
                             0.5, 0.0, 500000.0 + round, 0.0, -0.5, 5.0e6};
                         image->crs_epsg = 32633;
                         for (Label& label : image->labels) {
                             label.pixel_x += 1.5;
                         }
                     });
        } else if (kind == 18) {
            recorded("Presets",
                     {.lists = {ProjectList::Descriptions,
                                ProjectList::MaskNames}},
                     [&] {
                         project.descriptions.push_back("spring");
                         project.mask_names = {"hull",
                                               std::to_string(round)};
                     });
        } else {
            if (!chance(15)) continue;
            recorded("Clear all labels", {.all_labels = true},
                     [&] { project.clear_labels(); });
        }

        if (round % 40 == 39) {
            // All the way back, and forward again.
            REQUIRE(behind.size() == history.size() + 1);
            REQUIRE(content_digest(project) == behind.back());
            size_t depth = behind.size() - 1;
            while (history.undo(project) != nullptr) {
                --depth;
                REQUIRE(content_digest(project) == behind[depth]);
                REQUIRE(soundness.problems(project).empty());
            }
            REQUIRE(depth == 0);
            while (history.redo(project) != nullptr) {
                ++depth;
                REQUIRE(content_digest(project) == behind[depth]);
            }
            REQUIRE(depth == behind.size() - 1);
            REQUIRE(soundness.problems(project).empty());
        }
    }
    CHECK(made > 150);
}

TEST_CASE("A failed edit records nothing and the failure reaches the caller",
          "[history]") {
    Project project = small_project();
    EditHistory history;
    CHECK_THROWS_AS(history.edit(project, "Oops", {.labels = {1}},
                                 [&] {
                                     project.find_label(1).label->description =
                                         "half done";
                                     throw std::runtime_error("no");
                                 }),
                    std::runtime_error);
    CHECK_FALSE(history.can_undo());
    // What the edit did before it failed is done: the history does not
    // take it back.
    CHECK(project.find_label(1).label->description == "half done");
    // And the next edit is recorded as usual.
    CHECK(history.edit(project, "Describe label", {.labels = {1}}, [&] {
        project.find_label(1).label->description = "moored";
    }));
    CHECK(history.undo_name() == "Describe label");
}

TEST_CASE("An edit that changes nothing is no step", "[history]") {
    Project project = small_project();
    EditHistory history;
    int heard = 0;
    history.on_change([&] { ++heard; });
    CHECK_FALSE(history.edit(project, "Describe label", {.labels = {1}}, [&] {
        project.find_label(1).label->description.clear();
    }));
    CHECK_FALSE(history.edit(project, "Cancelled", {}, [] {}));
    CHECK_FALSE(history.edit(project, "Sweep",
                             {.images = {"C:/u/a.tif", "C:/u/none.tif"},
                              .lists = {ProjectList::Classes,
                                        ProjectList::Waypoints},
                              .all_labels = true},
                             [] {}));
    CHECK_FALSE(history.edit(project, "No such label", {.labels = {99}},
                             [&] { project.remove_label(99); }));
    CHECK_FALSE(history.push(Step{}));
    CHECK_FALSE(history.can_undo());
    CHECK(history.undo(project) == nullptr);
    CHECK(history.redo(project) == nullptr);
    CHECK(heard == 0);
    CHECK(history.position() == EditHistory::Position{0, 0});
}

TEST_CASE("The edits of one turn are one step, the next turn's another",
          "[history]") {
    Project project = small_project();
    EditHistory history;
    const std::string before = content_digest(project);
    const auto link = [&](LabelId other) {
        history.edit(project, "Link labels",
                     {.labels = {1, other}, .coalesce = history.turn_token()},
                     [&] { project.link_labels(1, other); });
    };
    // One frame: the gesture reports each link.
    link(2);
    link(3);
    CHECK(history.size() == 1);
    CHECK(history.turn_token() == history.turn_token());
    history.end_turn();
    // The next frame: another gesture, another step.
    const EditHistory::Position position = history.position();
    link(4);
    CHECK(history.size() == 2);
    CHECK(history.position() != position);
    history.end_turn();
    history.end_turn();
    CHECK(history.undo(project)->label_ids() == std::vector<LabelId>{1, 4});
    CHECK(project.linked_labels(1).size() == 3);
    CHECK(history.undo(project)->label_ids() ==
          std::vector<LabelId>{1, 2, 3});
    CHECK(content_digest(project) == before);
    CHECK(project.linked_labels(1).empty());
    // Without a token nothing joins, whatever the names.
    history.clear();
    for (const LabelId other : {LabelId{2}, LabelId{3}}) {
        history.edit(project, "Link labels", {.labels = {1, other}},
                     [&] { project.link_labels(1, other); });
    }
    CHECK(history.size() == 2);
}

TEST_CASE("A joined step's serial is new, so its position is another",
          "[history]") {
    Project project = small_project();
    EditHistory history;
    const auto size = [&](double metres) {
        history.edit(project, "Set size", {.labels = {1}, .coalesce = 5},
                     [&] { project.find_label(1).label->length_m = metres; });
    };
    size(1.0);
    const EditHistory::Position first = history.position();
    size(12.0);
    CHECK(history.position().depth == first.depth);
    CHECK(history.position().serial > first.serial);
    history.undo(project);
    CHECK_FALSE(project.find_label(1).label->length_m);
    history.redo(project);
    CHECK(*project.find_label(1).label->length_m == 12.0);
    // A step pushed after an undo begins a new line at the same depth.
    history.undo(project);
    size(3.0);
    CHECK(history.position().depth == first.depth);
    CHECK(history.position() != first);
}

TEST_CASE("Listeners hear every change, and one may add another",
          "[history]") {
    Project project = small_project();
    EditHistory history;
    std::vector<std::string> heard;
    int late = 0;
    int second = 0;
    // The first adds more while it is being told: they hear the changes
    // after this one, and the one after it in the list still hears this.
    history.on_change([&] {
        heard.push_back(history.undo_name());
        if (heard.size() > 1) return;
        for (int i = 0; i < 8; ++i) history.on_change([&late] { ++late; });
    });
    history.on_change([&second] { ++second; });
    history.edit(project, "One", {.labels = {1}},
                 [&] { project.find_label(1).label->description = "1"; });
    CHECK(second == 1);
    CHECK(late == 0);
    history.undo(project);
    history.redo(project);
    history.clear();
    history.clear();
    CHECK(heard == std::vector<std::string>{"One", "", "One", ""});
    CHECK(second == 4);
    CHECK(late == 3 * 8);
}

TEST_CASE("The id counter is only ever raised", "[history]") {
    Project project = small_project();
    EditHistory history;
    history.edit(project, "Place label", {}, [&] {
        project.add_label("car", 1.0, 1.0, 0.0, 0.0, "a", "g", "C:/u/a.tif");
    });
    CHECK(project.next_id == 6);
    history.undo(project);
    CHECK_FALSE(project.find_label(5));
    CHECK(project.next_id == 6);
    // A fresh id, not the undone one.
    CHECK(project.add_label("car", 2.0, 2.0, 0.0, 0.0, "a", "g",
                            "C:/u/a.tif")
              .id == 6);
    history.redo(project);
    CHECK(project.find_label(5));
    CHECK(project.next_id == 7);
    // The waypoint counter is a project list, and does go back.
    history.edit(project, "Add waypoint",
                 {.lists = {ProjectList::Waypoints,
                            ProjectList::NextWaypointId}},
                 [&] { project.add_waypoint(1.0, 2.0); });
    history.undo(project);
    CHECK(project.next_waypoint_id == 1);
}

TEST_CASE("A step keeps its own copies", "[history]") {
    Project project = small_project();
    EditHistory history;
    Json mask = Json::object();
    mask["name"] = "a";
    mask["rle"] = Json::array({1});
    project.find_label(1).label->masks.push_back(mask);
    history.edit(project, "Paint", {.labels = {1}}, [&] {
        project.find_label(1).label->masks[0]["rle"].push_back(9);
    });
    history.undo(project);
    CHECK(project.find_label(1).label->masks[0]["rle"] == Json::array({1}));
    history.redo(project);
    project.find_label(1).label->masks[0]["rle"].push_back(7);
    history.undo(project);
    history.redo(project);
    CHECK(project.find_label(1).label->masks[0]["rle"] ==
          Json::array({1, 9}));
    // A label the edit named and left alone is held once, for both sides.
    history.edit(project, "Review labels", {.labels = {1, 2}},
                 [&] { project.find_label(2).label->review = "accepted"; });
    const Step& step = history.undo_steps().back();
    REQUIRE(step.labels.size() == 2);
    CHECK(step.labels[0].before == step.labels[0].after);
    CHECK(step.labels[1].before != step.labels[1].after);
}

TEST_CASE("An image named under two spellings is one image of the step",
          "[history]") {
    // One gesture reporting twice, its first report naming the image
    // twice over. (The Python app keeps a state under each spelling, and
    // the stale one is put back last; here the path is the key.)
    Project project = small_project();
    EditHistory history;
    const auto locate = [&](std::vector<std::string> images,
                            const std::string& place) {
        history.edit(project, "Set location",
                     {.images = std::move(images), .coalesce = 3},
                     [&] { project.image("C:/u/a.tif")->location = place; });
    };
    locate({"C:\\u\\a.tif", "C:/u/a.tif"}, "Bay");
    locate({"C:/u/a.tif"}, "Harbour");
    REQUIRE(history.size() == 1);
    const Step& step = history.undo_steps().back();
    REQUIRE(step.images.size() == 1);
    CHECK(step.images[0].path == "C:/u/a.tif");
    history.undo(project);
    CHECK(project.image("C:/u/a.tif")->location.empty());
    history.redo(project);
    CHECK(project.image("C:/u/a.tif")->location == "Harbour");
    // And a report that spells it the other way joins the same state.
    locate({"C:\\u\\a.tif"}, "Quay");
    CHECK(history.undo_steps().back().images.size() == 1);
    history.undo(project);
    CHECK(project.image("C:/u/a.tif")->location.empty());
    // Forgotten under either spelling.
    history.redo(project);
    history.forget_images({"C:\\u\\a.tif"});
    CHECK_FALSE(history.can_undo());
}

TEST_CASE("A change to any field a label saves is a step, and is undone",
          "[history]") {
    // The survey project's first label has every field set. Each field of
    // its saved form is changed in turn, by way of the file form, so a
    // field added to the format later is tried here without a word.
    const Project survey =
        load_project(from_utf8(kFixtures + "project/written/survey.geolabel"));
    const Json saved = project_to_json(survey);
    const Json& label = saved["images"][0]["labels"][0];
    REQUIRE(label["id"] == 1);
    int tried = 0;
    for (const auto& [field, value] : label.items()) {
        // Not the label's own: the id names it, the distance is derived
        // from where it is, and the object's name belongs to every label
        // of the object.
        if (field == "id" || field == "geodesic_distance" ||
            field == "group_id") {
            continue;
        }
        CAPTURE(field);
        Json changed = saved;
        Json& target = changed["images"][0]["labels"][0][field];
        if (value.is_string()) {
            target = field == "review" ? "rejected"
                                       : value.get<std::string>() + " x";
        } else if (value.is_boolean()) {
            target = !value.get<bool>();
        } else if (value.is_number_integer()) {
            target = value.get<int>() - 1;
        } else if (value.is_number()) {
            target = value.get<double>() * 0.5 + 0.01;
        } else if (value.is_object()) {
            target.erase(target.begin().key());
        } else if (value.is_array()) {
            target.push_back(value[0]);
        } else {
            FAIL("a field of a kind this test has no change for");
        }
        const Project other = project_from_json(changed);
        const Label* wanted = other.image(survey.images()[0]->path)->find(1);
        REQUIRE(wanted != nullptr);

        Project project = project_from_json(saved);
        const std::string before = content_digest(project);
        EditHistory history;
        const bool recorded =
            history.edit(project, "Edit label", {.labels = {1}}, [&] {
                Label& mine = *project.find_label(1).label;
                const std::string object = mine.object_id;
                mine = *wanted;
                // Linking is the project's to do, not a field to set.
                mine.object_id = object;
            });
        if (field == "object_id") {
            CHECK_FALSE(recorded);
            continue;
        }
        CHECK(recorded);
        const std::string after = content_digest(project);
        CHECK(after != before);
        history.undo(project);
        CHECK(content_digest(project) == before);
        history.redo(project);
        CHECK(content_digest(project) == after);
        ++tried;
    }
    CHECK(tried >= 15);
}

TEST_CASE("A history that keeps every step", "[history]") {
    Project project = small_project();
    EditHistory history(0);
    for (int i = 0; i < 450; ++i) {
        history.edit(project, "Describe label", {.labels = {1}}, [&] {
            project.find_label(1).label->description = std::to_string(i);
        });
    }
    CHECK(history.size() == 450);
    CHECK(history.limit() == 0);
    EditHistory two(2);
    for (int i = 0; i < 5; ++i) {
        two.edit(project, "Step " + std::to_string(i), {.labels = {2}}, [&] {
            project.find_label(2).label->description = std::to_string(i);
        });
    }
    CHECK(two.size() == 2);
    CHECK(two.undo_steps().front().name == "Step 3");
    CHECK(two.position() == EditHistory::Position{2, 5});
}

TEST_CASE("A sweeping step walks an image's labels once, not once a label",
          "[history]") {
    // 80,000 labels on one image and a step that names them all: taken
    // one label at a time, each found by a walk along the list, that is
    // three thousand million labels looked at for each of the step's
    // passes - ten seconds and more (measured: 2.7 s at half the count,
    // and it grows with the square). Walked once it is a few tenths of a
    // second; the bound leaves room for a busy machine.
    const int count = 80000;
    Project project;
    project.classes = {"car", "auto"};
    project.add_image("C:/u/a.tif", "a", "g", 4000, 3000);
    std::vector<LabelId> ids;
    for (int i = 0; i < count; ++i) {
        ids.push_back(project
                          .add_label("car", i % 4000, i / 4000, 0.0, 0.0, "a",
                                     "g", "C:/u/a.tif")
                          .id);
    }
    EditHistory history;
    const auto started = std::chrono::steady_clock::now();
    history.edit(project, "Rename class",
                 {.labels = ids, .lists = {ProjectList::Classes}},
                 [&] { project.rename_class("car", "auto"); });
    history.undo(project);
    CHECK(project.find_label(ids[count / 2]).label->class_name == "car");
    history.redo(project);
    CHECK(project.find_label(ids[count / 2]).label->class_name == "auto");
    std::vector<LabelId> run(ids.begin() + 500, ids.begin() + 40500);
    history.edit(project, "Remove close labels", {.labels = run}, [&] {
        project.remove_labels(run);
    });
    CHECK(project.label_count() == static_cast<size_t>(count) - run.size());
    history.undo(project);
    const double seconds = std::chrono::duration<double>(
                               std::chrono::steady_clock::now() - started)
                               .count();
    CAPTURE(seconds);
    CHECK(seconds < 4.0);
    // And everything is where it was.
    const auto& labels = project.images()[0]->labels;
    REQUIRE(labels.size() == ids.size());
    bool in_place = true;
    for (size_t i = 0; i < labels.size(); ++i) {
        in_place = in_place && labels[i].id == ids[i];
    }
    CHECK(in_place);
}

TEST_CASE("Labels are taken out, put in at their places and images put in "
          "order",
          "[history][project]") {
    Project project = small_project();
    Soundness soundness;
    Label kept = *project.find_label(2).label;
    Label other = *project.find_label(1).label;
    project.remove_labels({2, 1, 99, 4});
    CHECK(project.label_count() == 1);
    CHECK_FALSE(project.find_label(2));
    CHECK(project.image_of_label(4) == nullptr);
    CHECK(project.image_of_label(3) == project.image("C:/u/a.tif"));
    CHECK(soundness.problems(project).empty());

    // At their places; past the end of the list is its end; two at one
    // place in the order given.
    std::vector<std::pair<size_t, Label>> arriving;
    arriving.emplace_back(0, other);
    arriving.emplace_back(0, kept);
    Label late = kept;
    late.id = 40;
    late.unique_id = "late";
    arriving.emplace_back(7, late);
    CHECK(project.insert_labels("C:\\u\\a.tif", std::move(arriving)));
    std::vector<LabelId> order;
    for (const Label& label : project.image("C:/u/a.tif")->labels) {
        order.push_back(label.id);
    }
    CHECK(order == std::vector<LabelId>{1, 2, 3, 40});
    CHECK(project.next_id == 41);
    CHECK(project.object_size(kept.object_id) == 2);
    CHECK(soundness.problems(project).empty());
    CHECK_FALSE(project.insert_labels("C:/u/none.tif", {{0, kept}}));

    // In any spelling of a path; one named twice keeps its first place,
    // one the project has not got is passed over, and those not named
    // follow in the order they had.
    project.add_image("C:/u/c.tif", "c", "g");
    project.add_image("C:/u/d.tif", "d", "g");
    project.reorder_images(
        {"C:\\u\\d.tif", "C:/u/none.tif", "C:/u/b.tif", "C:/u/d.tif"});
    std::vector<std::string> paths;
    for (const auto& image : project.images()) paths.push_back(image->path);
    CHECK(paths == std::vector<std::string>{"C:/u/d.tif", "C:/u/b.tif",
                                            "C:/u/a.tif", "C:/u/c.tif"});
    CHECK(project.image("C:/u/b.tif") == project.images()[1].get());
    CHECK(soundness.problems(project).empty());
}
