// The Model Review window's grid against the Python app's own
// ModelReviewWindow (tests/oracle/make_review_grid_fixtures.py): after
// every step of random and scripted sessions, the chips listed and on the
// page, the page and its buttons, the cursor, the anchor, the pick, the
// active label, the chip in hand, the four boxes, every cell's words,
// colour, frame, tooltip and hover text, the status line, the Import
// button, the Labels panel, the local undo, every chip's own state, and
// what the window told its host.

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/class_order.h"
#include "core/project.h"
#include "core/review_source.h"
#include "core/settings.h"
#include "fixture_values.h"
#include "view/review_grid.h"
#include "review_replay.h"

using namespace geolabeller;
using namespace geolabeller::view;
using namespace geolabeller::testing;

namespace {

Json choices_json(const std::vector<ReviewChoice>& choices, bool enabled) {
    Json out = Json::array();
    for (const ReviewChoice& choice : choices) {
        Json item = Json::array({choice.text, optional_json(choice.data)});
        if (enabled) item.push_back(choice.enabled);
        out.push_back(item);
    }
    return out;
}

Json chip_digest(const Chip& c) {
    Json near = Json::array();
    for (const Near& n : c.near) near.push_back(n.label_id);
    Json earlier;
    if (c.earlier) {
        earlier = Json::array({c.earlier->became, optional_json(c.earlier->label_id),
                               optional_json(c.earlier->label_x),
                               optional_json(c.earlier->label_y)});
    }
    return Json::array({c.key, optional_json(c.verdict), c.pixel_x, c.pixel_y, c.anchor_x,
                        c.anchor_y, c.as_new, c.label_gone, optional_json(c.held), near,
                        earlier});
}

// Everything the script records of the window, from the grid.
Json state_of(const ReviewGrid& grid, const Settings& settings) {
    Json out = Json::object();
    out["listed"] = grid.listed();
    out["shown"] = grid.shown_keys();
    out["page"] = grid.page();
    out["pages"] = grid.page_count();
    out["page_text"] = grid.page_text();
    out["back"] = grid.can_go_back();
    out["on"] = grid.can_go_on();
    out["cursor"] = optional_json(grid.cursor());
    out["anchor"] = optional_json(grid.anchor());
    out["selected"] = Json(std::vector<ChipKey>(grid.selected().begin(), grid.selected().end()));
    out["active"] = optional_json(grid.active());
    out["detail"] = optional_json(grid.detail_key());
    out["classes"] = grid.classes();
    out["label_index"] = grid.label_index();
    out["ignore"] = grid.ignore_checked();
    out["status"] = grid.status_text();
    out["import"] = Json::array({grid.import_text(), grid.can_import()});
    out["predicted"] = choices_json(grid.predicted_choices(), false);
    out["predicted_index"] = grid.predicted_index();
    out["show"] = choices_json(grid.show_choices(), true);
    out["show_index"] = grid.show_index();
    out["suggested"] = choices_json(grid.suggested_choices(), false);
    out["suggested_index"] = grid.suggested_index();
    out["order_index"] = grid.order_index();
    Json cells = Json::array();
    Json tips = Json::array();
    for (const ReviewCell& cell : grid.cells()) {
        const int flags = (cell.selected ? 1 : 0) | (cell.earlier ? 2 : 0) |
                          (cell.cursor ? 4 : 0) | (cell.labelled ? 8 : 0);
        cells.push_back(Json::array({cell.key, cell.score, cell.verdict,
                                     colour_json(cell.colour), flags}));
        tips.push_back(Json::array({cell.hover_text, cell.tooltip == cell.hover_text}));
    }
    out["cells"] = cells;
    out["tips"] = tips;
    Json panel = Json::array();
    for (const ReviewPanelRow& row : grid.panel_rows()) {
        panel.push_back(Json::array({row.verdict, row.text, colour_json(row.colour)}));
    }
    out["panel"] = panel;
    out["panel_current"] = grid.panel_current();
    out["panel_filter"] = grid.panel_filter();
    out["order_saved"] = load_class_order(settings);
    out["undo"] = Json::array({grid.undo_count(), optional_json(grid.undo_what()),
                               grid.redo_count(), optional_json(grid.redo_what())});
    return out;
}

}  // namespace

TEST_CASE("The review grid lists, pages, labels and undoes as the Python window does",
          "[review_grid]") {
    const Json fixture = json_file(std::string(GEOLABELLER_FIXTURES) +
                                   "/review_grid/sessions.json");
    size_t steps = 0;
    size_t sessions = 0;
    for (const Json& session : fixture.at("sessions")) {
        Replay replay;
        Json expected = Json::object();
        std::map<ChipKey, Json> chips_expected;
        Json chip_keys = Json::array();
        int at = 0;
        for (const Json& step : session.at("steps")) {
            const std::string op = step.at("op").get<std::string>();
            INFO("seed " << session.at("seed").get<int>() << " (" <<
                 session.at("kind").get<std::string>() << ") step " << at << " " << op);
            ++at;
            if (op == "new") {
                replay.make(step.at("options"));
            } else {
                if (!replay.run(step)) FAIL("unknown step " << op);
            }
            const Json& want = step.at("state");
            for (const auto& [name, value] : want.items()) {
                if (name == "chips") {
                    for (const Json& digest : value) {
                        chips_expected[digest[0].get<ChipKey>()] = digest;
                    }
                } else if (name == "chip_keys") {
                    chip_keys = value;
                } else if (name != "events") {
                    expected[name] = value;
                }
            }
            const Json got = state_of(*replay.grid, replay.settings);
            bool same = true;
            for (const auto& [name, value] : expected.items()) {
                if (got.at(name) != value) {
                    INFO(name << "\n  want " << value.dump() << "\n  got  " << got.at(name).dump());
                    CHECK(false);
                    same = false;
                }
            }
            Json keys = Json::array();
            for (const Chip& chip : replay.grid->chips()) {
                keys.push_back(chip.key);
                const Json digest = chip_digest(chip);
                const auto wanted = chips_expected.find(chip.key);
                if (wanted == chips_expected.end() || wanted->second != digest) {
                    INFO("chip " << chip.key << "\n  want "
                                 << (wanted == chips_expected.end() ? std::string("none")
                                                                    : wanted->second.dump())
                                 << "\n  got  " << digest.dump());
                    CHECK(false);
                    same = false;
                }
            }
            if (keys != chip_keys) {
                INFO("chip keys\n  want " << chip_keys.dump() << "\n  got  " << keys.dump());
                CHECK(false);
                same = false;
            }
            Json events = Json::array();
            if (want.contains("events")) {
                for (const Json& event : want.at("events")) {
                    if (event[0] != "say") events.push_back(event);
                }
            }
            if (replay.events != events) {
                INFO("events\n  want " << events.dump() << "\n  got  " << replay.events.dump());
                CHECK(false);
                same = false;
            }
            replay.events = Json::array();
            if (!same) {
                FAIL("the first difference: stopped here");
            }
            ++steps;
        }
        ++sessions;
    }
    CHECK(sessions >= 50);
    CHECK(steps > 3000);
}

TEST_CASE("The review grid's keys answer what the window must do", "[review_grid]") {
    Settings settings;
    ReviewGrid grid(settings);
    Project project;
    grid.project = [&project]() { return &project; };
    const auto press = [&grid](SnippetKey key, char c = 0, bool ctrl = false,
                               bool shift = false) {
        KeyPress p;
        p.key = key;
        p.character = c;
        p.ctrl = ctrl;
        p.shift = shift;
        return grid.key_pressed(p);
    };
    CHECK(press(SnippetKey::Character, 'O', true) == ReviewKey::OpenFile);
    CHECK(press(SnippetKey::Character, 'S', true) == ReviewKey::Save);
    CHECK(press(SnippetKey::Character, 'Z', true) == ReviewKey::ProjectUndo);
    CHECK(press(SnippetKey::Character, 'Y', true) == ReviewKey::ProjectRedo);
    CHECK(press(SnippetKey::Character, 'Z', true, true) == ReviewKey::ProjectRedo);
    CHECK(press(SnippetKey::Enter, 0, true) == ReviewKey::Done);    // nothing to import
    CHECK(press(SnippetKey::Character, 'R') == ReviewKey::Measure);
    CHECK(press(SnippetKey::Character, 'M') == ReviewKey::Done);    // no chip in hand
    CHECK(press(SnippetKey::Character, 'X') == ReviewKey::Ignored);
    CHECK(press(SnippetKey::Character, '0', false, true) == ReviewKey::Ignored);
    CHECK(review_key_hint(0) == "1");
    CHECK(review_key_hint(9) == "\xe2\x87\xa7" "1");
    CHECK(review_key_hint(18) == " ");
}

TEST_CASE("Add class refuses the HDF5 export's own class", "[review_grid]") {
    // Python 3.0.0: Model Review's Add class took "hard_negative", which
    // Edit Classes, Rename Class and the Snippet Editor refuse - unless
    // the project has it already (written before the guard).
    Settings settings;
    ReviewGrid grid(settings);
    Project project;
    project.classes = {"vessel", "rock"};
    grid.project = [&project]() { return &project; };
    std::vector<std::string> asked;
    int refused = 0;
    grid.on_class_requested = [&](const std::string& name) {
        asked.push_back(name);
        project.classes.push_back(name);
        grid.set_classes(project.classes, {});
    };
    grid.on_reserved_refused = [&refused]() { ++refused; };
    grid.set_classes(project.classes, {});
    grid.add_class("  hard_negative ");
    CHECK(refused == 1);
    CHECK(asked.empty());
    CHECK(grid.active() == std::optional<std::string>("vessel"));
    grid.add_class("shadow");
    CHECK(asked == std::vector<std::string>{"shadow"});
    CHECK(grid.active() == std::optional<std::string>("shadow"));
    project.classes.push_back(kReservedClass);
    grid.set_classes(project.classes, {});
    grid.add_class(kReservedClass);
    CHECK(refused == 1);
    CHECK(asked.size() == 1);
    CHECK(grid.active() == std::optional<std::string>(kReservedClass));
}

TEST_CASE("The classes given again change no verdict", "[review_grid]") {
    // Python 3.0.0: set_classes marked the reference strip out of date at
    // every call, and an import - which calls it between its notes and
    // its rebuild - had the strip ask for its pictures twice.
    Settings settings;
    ReviewGrid grid(settings);
    Project project;
    grid.project = [&project]() { return &project; };
    grid.set_classes({"vessel", "rock"}, {});
    const std::uint64_t before = grid.verdict_changes();
    grid.set_classes({"vessel", "rock"}, {});
    CHECK(grid.verdict_changes() == before);
    grid.set_classes({"vessel", "rock", "shadow"}, {});
    CHECK(grid.verdict_changes() == before + 1);
    grid.set_classes({"rock", "vessel", "shadow"}, {});
    CHECK(grid.verdict_changes() == before + 2);
}
