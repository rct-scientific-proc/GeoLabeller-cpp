// Model Review's window rules, the class order and Auto-center, against
// the Python app's app/model_review/window.py, detail.py, class_order.py
// and centering.py (tests/oracle/make_review_rules_fixtures.py made the
// fixtures, calling the window's own methods).
#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/class_order.h"
#include "core/json.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "core/review_centering.h"
#include "core/review_import.h"
#include "core/review_labelled.h"
#include "core/review_outcomes.h"
#include "core/review_rules.h"
#include "core/review_source.h"
#include "core/settings.h"
#include "fixture_values.h"
#include "json_compare.h"
#include "review_values.h"
#include "scratch.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures = std::string(GEOLABELLER_FIXTURES) + "/review_rules/";

const Json& fixture(const std::string& name) {
    static std::map<std::string, Json> files;
    auto found = files.find(name);
    if (found == files.end()) {
        found = files.emplace(name, read_json(kFixtures + name)).first;
    }
    return found->second;
}

Project project_named(const std::string& name) {
    return project_from_json(read_json(kFixtures + name));
}

std::vector<float> floats_from(const std::string& hex) {
    const std::string bytes = from_hex(hex);
    std::vector<float> out(bytes.size() / 4);
    std::memcpy(out.data(), bytes.data(), out.size() * 4);
    return out;
}

std::string float_bytes(const std::vector<float>& values) {
    std::string out(values.size() * 4, '\0');
    std::memcpy(out.data(), values.data(), out.size());
    return out;
}

void check_float(float actual, const Json& want) {
    INFO("want " << want.dump() << ", got " << python_float_repr(actual));
    CHECK(same_number(static_cast<double>(actual), want.get<double>()));
}

void check_project(const Project& project, const std::string& name) {
    Json mine = project_to_json(project);
    const Json theirs = read_json(kFixtures + name);
    CompareOptions options;
    options.skip_identifiers = true;
    std::vector<std::string> differences;
    compare(mine, theirs, options, differences);
    INFO(name << "\n" << joined(differences));
    CHECK(differences.empty());
}

// The window's session, as the C++ window (Phase 16) will hold it: the
// project, the chips, the labels held for the session only, the file.
struct Session {
    Project project;
    std::vector<Chip> chips;
    std::set<std::int64_t> borrowed;
    std::filesystem::path path;
    SeatSettings seat;
    double tolerance = 8.0;
    double labelled_px = 10.0;

    Chip* chip(std::int64_t key) {
        for (Chip& c : chips) {
            if (c.key == key) return &c;
        }
        return nullptr;
    }

    // _write_outcomes: each chip's record as it was opened, the labels'
    // places, and the file written; whether there was any to write.
    bool write(ReviewNotes& notes) {
        if (notes.empty()) return false;
        std::unordered_map<std::int64_t, RecordAnchor> anchors;
        for (const auto& [key, verdict] : notes) {
            if (const Chip* c = chip(key)) {
                anchors[key] = {c->image_name, c->file_x, c->file_y, c->predicted};
            }
        }
        place_labels(notes, chips, borrowed, project);
        std::vector<std::int64_t> misplaced;
        (void)write_outcomes(path, notes, &misplaced, anchors);
        CHECK(misplaced.empty());
        return true;
    }

    EarlierRefresh refresh() {
        return refresh_earlier(chips, project, borrowed, seat, labelled_px);
    }
};

void check_refresh(const EarlierRefresh& found, const Json& want) {
    CHECK(found.note == want["note"].get<std::string>());
    CHECK(found.moved == want["moved"].get<std::vector<std::int64_t>>());
    CHECK(found.near_changed == want["near_changed"].get<bool>());
    CHECK(found.standing_changed == want["standing_changed"].get<bool>());
}

}  // namespace

TEST_CASE("What a chip stands as is Python's: pending, Show: and Details", "[review]") {
    const Json& all = fixture("standing.json");
    std::vector<std::optional<std::string>> standings;
    for (const Json& s : all["standings"]) standings.push_back(optional_text(s));
    REQUIRE(all["chips"].size() == 224);
    for (const Json& one : all["chips"]) {
        const Chip chip = chip_from(one["chip"]);
        INFO(one["chip"].dump());
        CHECK(pending(chip) == one["pending"].get<bool>());
        CHECK(effective_verdict(chip) == optional_text(one["effective"]));
        for (size_t i = 0; i < standings.size(); ++i) {
            INFO("standing " << all["standings"][i].dump());
            CHECK(passes(chip, standings[i]) == one["passes"][i].get<bool>());
        }
        CHECK(standing_of(chip) == one["standing_of"].get<std::string>());
    }
}

TEST_CASE("Times are read as Python's C datetime.fromisoformat reads them", "[review]") {
    const Json& all = fixture("iso.json");
    REQUIRE(all["instants"].size() > 6000);
    size_t valid = 0;
    for (const Json& one : all["instants"]) {
        const std::string text = one[0].get<std::string>();
        INFO(printable(text));
        const std::optional<std::int64_t> found = iso_instant(text);
        if (one[1].is_null()) {
            CHECK_FALSE(found.has_value());
        } else {
            ++valid;
            REQUIRE(found.has_value());
            CHECK(*found == one[1].get<std::int64_t>());
        }
    }
    CHECK(valid > 2000);
    for (const Json& one : all["made_after"]) {
        INFO(one.dump());
        Label label;
        label.attribution = one["attribution"];
        Verdict note;
        note.at = one["at"].get<std::string>();
        CHECK(made_after(label, note) == one["after"].get<bool>());
    }
}

TEST_CASE("A chip is seated on its note's label by Python's rule", "[review]") {
    const Json& all = fixture("seat.json");
    const Project project = project_named(all["project"].get<std::string>());
    SeatSettings settings;
    settings.reach = all["reach"].get<double>();
    settings.chip_px = all["chip_px"].get<double>();
    std::set<std::int64_t> borrowed;
    REQUIRE(all["cases"].size() == 150);
    for (const Json& one : all["cases"]) {
        Chip chip = chip_from(one["before"]);
        INFO(one["before"].dump());
        if (one["borrowed_before"].get<bool>()) {
            borrowed.insert(chip.key);
        } else {
            borrowed.erase(chip.key);
        }
        if (!one["at_its_place"].is_null()) {
            const ImageEntry* on = project.image_of_label(*chip.earlier->label_id);
            REQUIRE(on != nullptr);
            const Label* label = on->find(*chip.earlier->label_id);
            REQUIRE(label != nullptr);
            CHECK(at_its_place(chip, *label, settings) ==
                  one["at_its_place"].get<std::string>());
        }
        seat_chip(chip, project, borrowed, settings);
        check_chip_state(chip, one["after"]);
        CHECK(borrowed.contains(chip.key) == one["borrowed_after"].get<bool>());
    }
}

TEST_CASE("The project's old memory answers for chips as Python pairs them", "[review]") {
    for (const Json& one : fixture("seat.json")["migrate"]) {
        std::vector<Verdict> memory;
        for (const Json& v : one["memory"]) memory.push_back(verdict_from(v));
        std::vector<Chip> chips;
        for (const Json& c : one["chips"]) chips.push_back(chip_from(c));
        const MigratedMemory migrated =
            migrate_memory(chips, memory, one["tolerance"].get<double>());
        const auto& moved = migrated.moved;
        REQUIRE(moved.size() == one["moved"].size());
        for (size_t i = 0; i < moved.size(); ++i) {
            CHECK(moved[i].first == one["moved"][i][0].get<std::int64_t>());
            check_verdict(moved[i].second, one["moved"][i][1]);
        }
        // Which entry each came from, and the entries the file's notes hold
        // already (3.0.0): what goes from the project once the file has them.
        REQUIRE(migrated.moving.size() == one["moving"].size());
        for (size_t i = 0; i < migrated.moving.size(); ++i) {
            CHECK(migrated.moving[i].first == one["moving"][i][0].get<std::int64_t>());
            CHECK(migrated.moving[i].second == one["moving"][i][1].get<size_t>());
        }
        CHECK(migrated.held == one["held"].get<std::vector<size_t>>());
        REQUIRE(chips.size() == one["after"].size());
        for (size_t i = 0; i < chips.size(); ++i) check_chip_state(chips[i], one["after"][i]);
    }
}

TEST_CASE("A review session runs as the Python window runs it", "[review]") {
    const Json& all = fixture("session.json");
    Session s;
    s.project = project_named(all["project"].get<std::string>());
    // The old memory, read from the 5.3 file as Python reads 5.0 to 5.2:
    // the entry that is not one left out.
    REQUIRE(s.project.model_review.size() == all["memory"].size());
    for (size_t i = 0; i < s.project.model_review.size(); ++i) {
        check_verdict(s.project.model_review[i], all["memory"][i]);
    }
    s.seat.reach = all["reach"].get<double>();
    s.seat.chip_px = all["chip_px"].get<double>();
    s.tolerance = all["tolerance"].get<double>();
    s.labelled_px = all["labelled_px"].get<double>();
    const std::filesystem::path folder = scratch_root() / "review_session";
    std::filesystem::create_directories(folder);
    s.path = folder / "review.json";
    std::string last = from_hex(all["review"].get<std::string>());
    {
        std::ofstream out(s.path, std::ios::binary | std::ios::trunc);
        out.write(last.data(), static_cast<std::streamsize>(last.size()));
    }
    const Json stamp = {{"by", "Tester"}, {"at", "2026-12-08T10:00:00Z"}};

    REQUIRE(all["steps"].size() == 24);
    for (const Json& step : all["steps"]) {
        const std::string op = step["op"].get<std::string>();
        const Json args = step.value("args", Json::object());
        INFO("step " << op << " " << args.dump());
        std::optional<EarlierRefresh> refreshed;
        if (op == "open") {
            const ParsedCandidates parsed = read_candidates(s.path);
            MatchedChips matched = match_candidates(
                parsed.candidates, s.project, parsed.malformed,
                [](const std::string&) { return std::optional<std::pair<int, int>>(); });
            CHECK(matched.report.summary() == all["report"].get<std::string>());
            s.chips = std::move(matched.chips);
            const MigratedMemory migrated =
                migrate_memory(s.chips, s.project.model_review, s.tolerance);
            const auto& moved = migrated.moved;
            std::vector<std::int64_t> moved_keys;
            for (const auto& [key, note] : moved) moved_keys.push_back(key);
            std::vector<std::int64_t> want_keys;
            for (const Json& one : step["moved"]) want_keys.push_back(one[0].get<std::int64_t>());
            CHECK(moved_keys == want_keys);
            std::unordered_map<std::int64_t, std::pair<std::optional<double>, std::optional<double>>>
                places;
            for (const Chip& c : s.chips) {
                if (c.earlier) places[c.key] = {c.earlier->label_x, c.earlier->label_y};
            }
            REQUIRE(places.size() == step["places"].size());
            for (const Json& place : step["places"]) {
                const auto& [x, y] = places.at(place[0].get<std::int64_t>());
                check_optional(x, place[1][0]);
                check_optional(y, place[1][1]);
            }
            refreshed = s.refresh();
            ReviewNotes notes = notes_to_place(s.chips, moved, places);
            const bool written = s.write(notes);
            // The entries the file now holds go from the project (3.0.0);
            // the rest stay, to be written back at every save.
            CHECK((drop_moved_memory(s.project.model_review, migrated, written) > 0) ==
                  step["memory_moved"].get<bool>());
            REQUIRE(s.project.model_review.size() == step["memory_after"].size());
            for (size_t i = 0; i < s.project.model_review.size(); ++i) {
                check_verdict(s.project.model_review[i], step["memory_after"][i]);
            }
            // The moved notes as they stand now: the chips' own.
            for (const Json& one : step["moved"]) {
                const Chip* c = s.chip(one[0].get<std::int64_t>());
                REQUIRE(c != nullptr);
                check_verdict(*c->earlier, one[1]);
            }
        } else if (op == "move") {
            REQUIRE(s.project.move_label(args["id"].get<LabelId>(), args["x"].get<double>(),
                                         args["y"].get<double>(), 0.0, 0.0));
        } else if (op == "remove") {
            s.project.remove_label(args["id"].get<LabelId>());
        } else if (op == "class") {
            const Project::Found found = s.project.find_label(args["id"].get<LabelId>());
            REQUIRE(found);
            found.label->class_name = args["class"].get<std::string>();
        } else if (op == "add") {
            const std::string path = args["path"].get<std::string>();
            const ImageEntry* image = s.project.image(path);
            REQUIRE(image != nullptr);
            const std::string name = image->name;
            const std::string group = image->group;
            s.project.add_label(args["class"].get<std::string>(), args["x"].get<double>(),
                                args["y"].get<double>(), 0.0, 0.0, name, group, path);
        } else if (op == "drop_image") {
            (void)s.project.remove_image(args["path"].get<std::string>());
        } else if (op == "verdict") {
            s.chip(args["key"].get<std::int64_t>())->verdict = optional_text(args["verdict"]);
        } else if (op == "recenter") {
            s.chip(args["key"].get<std::int64_t>())
                ->recenter(args["x"].get<double>(), args["y"].get<double>());
        } else if (op == "as_new") {
            s.chip(args["key"].get<std::int64_t>())->as_new = true;
        } else if (op == "import") {
            const VerdictImport result =
                apply_verdicts(s.project, s.chips, "review.json", stamp);
            CHECK(result.summary("review.json") == step["summary"].get<std::string>());
            take_outcomes(s.chips, result.outcomes, s.borrowed);
            ReviewNotes notes;
            for (const auto& [key, verdict] : result.outcomes) notes.emplace_back(key, verdict);
            s.write(notes);
            REQUIRE(notes.size() == step["outcomes"].size());
            for (size_t i = 0; i < notes.size(); ++i) {
                CHECK(notes[i].first == step["outcomes"][i][0].get<std::int64_t>());
                REQUIRE(notes[i].second.has_value());
                check_verdict(*notes[i].second, step["outcomes"][i][1]);
            }
            check_project(s.project, step["project"].get<std::string>());
        } else if (op == "rename") {
            const std::string old_name = args["old"].get<std::string>();
            const std::string new_name = args["new"].get<std::string>();
            ReviewNotes renamed = rename_verdicts(s.chips, old_name, new_name);
            s.write(renamed);
            s.project.rename_class(old_name, new_name);
            check_project(s.project, step["project"].get<std::string>());
            REQUIRE(s.project.model_review.size() == step["memory"].size());
            for (size_t i = 0; i < s.project.model_review.size(); ++i) {
                check_verdict(s.project.model_review[i], step["memory"][i]);
            }
        } else if (op != "refresh") {
            FAIL("an unknown step");
        }
        if (op == "refresh" || op == "import" || op == "rename" || op == "drop_image") {
            refreshed = s.refresh();
        }
        if (step.contains("refresh")) {
            REQUIRE(refreshed.has_value());
            check_refresh(*refreshed, step["refresh"]);
        }
        REQUIRE(s.chips.size() == step["chips"].size());
        for (size_t i = 0; i < s.chips.size(); ++i) {
            check_chip_state(s.chips[i], step["chips"][i]);
        }
        CHECK(std::vector<std::int64_t>(s.borrowed.begin(), s.borrowed.end()) ==
              step["borrowed"].get<std::vector<std::int64_t>>());
        const std::string now = file_bytes(to_utf8(s.path));
        if (step["file"].is_null()) {
            CHECK(now == last);
        } else {
            const std::string want = from_hex(step["file"].get<std::string>());
            INFO("want " << printable(want) << "\ngot  " << printable(now));
            CHECK(now == want);
        }
        last = now;
    }
}

TEST_CASE("The Measure line is Python's", "[review]") {
    const Json& all = fixture("measure.json");
    const Project project = project_named(all["project"].get<std::string>());
    for (const Json& one : all["cases"]) {
        INFO(one.dump());
        const ImageEntry* image =
            one[0].is_null() ? nullptr : project.image(one[0].get<std::string>());
        CHECK(length_text(image, {one[1][0].get<double>(), one[1][1].get<double>()},
                          {one[2][0].get<double>(), one[2][1].get<double>()}) ==
              one[3].get<std::string>());
    }
}

TEST_CASE("The review window's class order is Python's, kept in the settings", "[review]") {
    const Json& all = fixture("class_order.json");
    for (const Json& one : all["ordered"]) {
        CHECK(ordered_classes(one[0].get<std::vector<std::string>>(),
                              one[1].get<std::vector<std::string>>()) ==
              one[2].get<std::vector<std::string>>());
    }
    for (const Json& one : all["load"]) {
        INFO(one.dump());
        Settings settings;      // in memory: the user's file is not touched
        settings.set_text(kClassOrderKey, one[0].get<std::string>());
        CHECK(load_class_order(settings) == one[1].get<std::vector<std::string>>());
    }
    Settings none;
    CHECK(load_class_order(none).empty());
    for (const Json& one : all["save"]) {
        Settings settings;
        save_class_order(settings, one[0].get<std::vector<std::string>>());
        CHECK(settings.text(kClassOrderKey) == one[1].get<std::string>());
        CHECK(load_class_order(settings) == one[0].get<std::vector<std::string>>());
    }
    for (const Json& one : all["rename"]) {
        CHECK(with_rename(one[0].get<std::vector<std::string>>(), one[1].get<std::string>(),
                          one[2].get<std::string>()) ==
              one[3].get<std::vector<std::string>>());
    }
}

TEST_CASE("Auto-center finds Python's centre to the bit", "[review]") {
    const Json& all = fixture("centering.json");
    for (const Json& one : all["sums"]) {
        const std::vector<float> values = floats_from(one["values"].get<std::string>());
        INFO(values.size() << " values");
        check_float(numpy_sum(values), one["sum"]);
        if (!one["median"].is_null()) check_float(numpy_median(values), one["median"]);
    }
    REQUIRE(all["chips"].size() == 12);
    for (const Json& one : all["chips"]) {
        const std::vector<float> pixels = floats_from(one["pixels"].get<std::string>());
        const GreyChip gray{pixels, one["width"].get<int>(), one["height"].get<int>()};
        INFO(gray.width << " x " << gray.height);
        CHECK(fnv_hex(float_bytes(smoothed(gray))) == one["smoothed"].get<std::string>());
        const std::vector<float> weights = anomaly_weights(gray);
        CHECK(fnv_hex(float_bytes(weights)) == one["weights"].get<std::string>());
        check_float(numpy_sum(weights), one["weights_sum"]);
        for (const Json& find : one["find"]) {
            INFO(find.dump());
            const auto found = find_centre(
                gray, {find[0][0].get<double>(), find[0][1].get<double>()},
                find[1].get<double>());
            if (find[2].is_null()) {
                CHECK_FALSE(found.has_value());
            } else {
                REQUIRE(found.has_value());
                CHECK(same_number((*found)[0], find[2][0].get<double>()));
                CHECK(same_number((*found)[1], find[2][1].get<double>()));
            }
        }
    }
}
