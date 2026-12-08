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

using namespace geolabeller;
using namespace geolabeller::view;
using namespace geolabeller::testing;

namespace {

Json optional_json(const std::optional<std::string>& value) {
    return value ? Json(*value) : Json();
}

Json optional_json(const std::optional<std::int64_t>& value) {
    return value ? Json(*value) : Json();
}

Json optional_json(const std::optional<double>& value) {
    return value ? Json(*value) : Json();
}

Json colour_json(const std::optional<Colour>& colour) {
    if (!colour) return Json();
    return std::to_string(colour->r) + "," + std::to_string(colour->g) + "," +
           std::to_string(colour->b);
}

std::vector<Colour> colours_of(const Json& value) {
    std::vector<Colour> out;
    for (const Json& c : value) {
        out.push_back({static_cast<std::uint8_t>(c[0].get<int>()),
                       static_cast<std::uint8_t>(c[1].get<int>()),
                       static_cast<std::uint8_t>(c[2].get<int>())});
    }
    return out;
}

// The project as the script wrote it: classes, and each image with its
// labels [id, class, x, y, when created].
std::unique_ptr<Project> project_of(const Json& data) {
    auto project = std::make_unique<Project>();
    project->classes = data.at("classes").get<std::vector<std::string>>();
    for (const Json& image : data.at("images")) {
        const std::string path = image[0].get<std::string>();
        project->add_image(path, image[1].get<std::string>(), image[2].get<std::string>(),
                           image[3].get<int>(), image[4].get<int>());
        for (const Json& item : image[5]) {
            Label label;
            label.id = item[0].get<LabelId>();
            label.class_name = item[1].get<std::string>();
            label.pixel_x = item[2].get<double>();
            label.pixel_y = item[3].get<double>();
            if (!item[4].is_null()) {
                label.attribution["created"] = {{"by", "Tester"}, {"at", item[4]}};
            }
            project->put_label(path, std::move(label));
        }
    }
    return project;
}

Verdict note_of(const Json& v) {
    Verdict out;
    out.image = v[0].get<std::string>();
    out.pixel_x = v[1].get<double>();
    out.pixel_y = v[2].get<double>();
    out.predicted = v[3].get<std::string>();
    out.score = v[4].get<double>();
    out.became = v[5].get<std::string>();
    out.source = v[6].get<std::string>();
    if (!v[7].is_null()) out.label_id = v[7].get<LabelId>();
    out.by = v[8].get<std::string>();
    out.at = v[9].get<std::string>();
    out.group = v[10].get<std::string>();
    out.label_x = optional_number(v[11]);
    out.label_y = optional_number(v[12]);
    return out;
}

Verdict verdict_of(const Json& v) {
    Verdict out;
    out.image = v.at("image").get<std::string>();
    out.pixel_x = v.at("pixel_x").get<double>();
    out.pixel_y = v.at("pixel_y").get<double>();
    out.predicted = v.at("predicted").get<std::string>();
    out.score = v.at("score").get<double>();
    out.became = v.at("became").get<std::string>();
    out.source = v.at("source").get<std::string>();
    if (!v.at("label_id").is_null()) out.label_id = v.at("label_id").get<LabelId>();
    out.by = v.at("by").get<std::string>();
    out.at = v.at("at").get<std::string>();
    out.group = v.at("group").get<std::string>();
    out.label_x = optional_number(v.at("label_x"));
    out.label_y = optional_number(v.at("label_y"));
    return out;
}

// A chip as match_candidates gave it.
Chip matched_of(const Json& v) {
    Chip chip;
    chip.key = v[0].get<std::int64_t>();
    chip.image_path = v[1].get<std::string>();
    chip.image_name = v[2].get<std::string>();
    chip.group = v[3].get<std::string>();
    chip.pixel_x = chip.source_x = chip.anchor_x = v[4].get<double>();
    chip.pixel_y = chip.source_y = chip.anchor_y = v[5].get<double>();
    chip.predicted = v[6].get<std::string>();
    chip.score = v[7].get<double>();
    chip.rescaled = v[8].get<bool>();
    if (!v[9].is_null()) chip.earlier = note_of(v[9]);
    chip.image_width = v[10].get<int>();
    chip.image_height = v[11].get<int>();
    chip.file_x = v[12].get<double>();
    chip.file_y = v[13].get<double>();
    chip.description = v[14].get<std::string>();
    return chip;
}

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

KeyPress press_of(const Json& step) {
    const std::string name = step.at("key").get<std::string>();
    KeyPress press;
    static const std::map<std::string, SnippetKey> named = {
        {"Delete", SnippetKey::Delete},     {"Backspace", SnippetKey::Backspace},
        {"Escape", SnippetKey::Escape},     {"PageDown", SnippetKey::PageDown},
        {"PageUp", SnippetKey::PageUp},     {"Left", SnippetKey::Left},
        {"Right", SnippetKey::Right},       {"Up", SnippetKey::Up},
        {"Down", SnippetKey::Down},         {"Home", SnippetKey::Home},
        {"End", SnippetKey::End},           {"Space", SnippetKey::Space},
        {"Enter", SnippetKey::Enter}};
    const auto found = named.find(name);
    if (found != named.end()) {
        press.key = found->second;
    } else {
        REQUIRE(name.size() == 1);
        press.key = SnippetKey::Character;
        press.character = name[0];
    }
    press.ctrl = step.at("ctrl").get<bool>();
    press.shift = step.at("shift").get<bool>();
    press.alt = step.at("alt").get<bool>();
    return press;
}

struct Replay {
    Settings settings;
    std::unique_ptr<Project> project = std::make_unique<Project>();
    std::unique_ptr<ReviewGrid> grid;
    std::vector<Colour> colours;
    Json events = Json::array();
    const Json* step = nullptr;

    void make(const Json& options) {
        ReviewOptions o;
        if (options.contains("per_page")) o.per_page = options["per_page"].get<int>();
        if (options.contains("columns")) o.columns = options["columns"].get<int>();
        if (options.contains("chip_px")) o.chip_px = options["chip_px"].get<int>();
        if (options.contains("labelled_px")) o.labelled_px = options["labelled_px"].get<int>();
        if (options.contains("score_floor")) o.score_floor = options["score_floor"].get<double>();
        if (options.contains("show_reviewed")) {
            o.show_reviewed = options["show_reviewed"].get<bool>();
        }
        if (options.contains("show_labelled")) {
            o.show_labelled = options["show_labelled"].get<bool>();
        }
        if (options.contains("order")) {
            save_class_order(settings, options["order"].get<std::vector<std::string>>());
        }
        grid = std::make_unique<ReviewGrid>(settings, o);
        grid->project = [this]() { return project.get(); };
        grid->on_class_requested = [this](const std::string& name) {
            events.push_back(Json::array({"class", name}));
            if (step->contains("colours")) {
                project = project_of(step->at("project"));
                colours = colours_of(step->at("colours"));
                grid->set_classes(project->classes, colours);
            }
        };
    }

    // The main window's part after the project changed under the window.
    void project_changed(bool rebuild) {
        project = project_of(step->at("project"));
        if (step->contains("colours")) {
            colours = colours_of(step->at("colours"));
            grid->set_classes(project->classes, colours);
        }
        grid->refresh_earlier(rebuild);
    }

    void key(const Json& s) {
        const ReviewKey result = grid->key_pressed(press_of(s));
        switch (result) {
        case ReviewKey::OpenFile:
            events.push_back(Json::array({"open_dialog"}));
            break;
        case ReviewKey::Save:
            events.push_back(Json::array({"save"}));
            break;
        case ReviewKey::ProjectUndo:
        case ReviewKey::ProjectRedo:
            events.push_back(
                Json::array({result == ReviewKey::ProjectUndo ? "undo" : "redo"}));
            if (s.contains("project")) {
                project = project_of(s.at("project"));
                if (s.contains("classes_changed")) {
                    colours = colours_of(s.at("colours"));
                    grid->set_classes(project->classes, colours);
                }
                grid->refresh_earlier(false);
            }
            break;
        case ReviewKey::Import: {
            events.push_back(Json::array({"confirm", grid->import_summary()}));
            if (!s.at("confirm").get<bool>()) break;
            const std::vector<ChipKey> keys = grid->begin_import();
            events.push_back(Json::array({"import", keys, grid->source()}));
            project = project_of(s.at("project"));
            std::vector<std::pair<ChipKey, Verdict>> outcomes;
            for (const Json& item : s.at("outcomes")) {
                outcomes.emplace_back(item[0].get<ChipKey>(), verdict_of(item[1]));
            }
            grid->record_outcomes(outcomes);
            colours = colours_of(s.at("colours"));
            grid->set_classes(project->classes, colours);
            grid->refresh_earlier(true);
            grid->note(s.at("note").get<std::string>());
            break;
        }
        case ReviewKey::ShowOnImage:
            events.push_back(Json::array({"image", *grid->detail_key()}));
            break;
        case ReviewKey::Measure:
            events.push_back(Json::array({"measure"}));
            break;
        default:
            break;
        }
    }

    void run(const Json& s) {
        step = &s;
        const std::string op = s.at("op").get<std::string>();
        ReviewGrid& g = *grid;
        const auto key = [&s]() { return s.at("key").get<ChipKey>(); };
        if (op == "classes") {
            colours = colours_of(s.at("colours"));
            g.set_classes(s.at("names").get<std::vector<std::string>>(), colours);
        } else if (op == "open") {
            project = project_of(s.at("project"));
            if (s.at("opened").get<bool>()) {
                std::vector<Chip> chips;
                for (const Json& c : s.at("chips")) chips.push_back(matched_of(c));
                g.open(std::move(chips), s.at("name").get<std::string>());
            }
        } else if (op == "project") {
            project_changed(s.at("rebuild").get<bool>());
        } else if (op == "click") {
            g.click(key(), s.at("ctrl").get<bool>(), s.at("shift").get<bool>());
        } else if (op == "right_click") {
            g.right_click(key());
        } else if (op == "double_click") {
            g.double_click(key());
            if (s.contains("x")) g.recentre(key(), s.at("x").get<double>(), s.at("y").get<double>());
        } else if (op == "recentre") {
            if (s.contains("x")) g.recentre(key(), s.at("x").get<double>(), s.at("y").get<double>());
        } else if (op == "key") {
            this->key(s);
        } else if (op == "page") {
            g.step_page(s.at("delta").get<int>());
        } else if (op == "per_page") {
            g.set_per_page(s.at("value").get<int>());
        } else if (op == "columns") {
            g.set_columns(s.at("value").get<int>());
        } else if (op == "labelled_px") {
            g.set_labelled_px(s.at("value").get<int>());
        } else if (op == "chip_px") {
            g.set_chip_px(s.at("value").get<int>());
        } else if (op == "score_floor") {
            g.set_score_floor(s.at("value").get<double>());
        } else if (op == "show_reviewed") {
            g.set_show_reviewed(s.at("on").get<bool>());
        } else if (op == "show_labelled") {
            g.set_show_labelled(s.at("on").get<bool>());
        } else if (op == "predicted") {
            g.choose_predicted(s.at("index").get<int>());
        } else if (op == "show") {
            g.choose_show(s.at("index").get<int>());
        } else if (op == "order") {
            g.choose_order(s.at("index").get<int>());
        } else if (op == "suggested") {
            g.choose_suggested(s.at("index").get<int>());
        } else if (op == "label_pick") {
            g.pick_label(s.at("index").get<int>());
        } else if (op == "ignore_click") {
            g.click_ignore();
        } else if (op == "panel_click") {
            g.panel_click(s.at("row").get<int>());
        } else if (op == "panel_filter") {
            g.set_panel_filter(s.at("text").get<std::string>());
        } else if (op == "panel_enter") {
            g.panel_enter();
        } else if (op == "panel_escape") {
            g.panel_escape();
        } else if (op == "panel_drop") {
            CHECK(g.panel_drop(s.at("from").get<int>(), s.at("to").get<int>()));
        } else if (op == "ignore_rest") {
            g.ignore_rest_of_page();
        } else if (op == "suggest") {
            std::vector<std::pair<ChipKey, ReviewSuggestion>> suggestions;
            for (const Json& item : s.at("suggestions")) {
                ReviewSuggestion suggestion;
                suggestion.class_name = item[1].get<std::string>();
                suggestion.confidence = item[2].get<double>();
                for (const Json& p : item[3]) {
                    suggestion.probabilities.emplace_back(p[0].get<std::string>(),
                                                          p[1].get<double>());
                }
                suggestions.emplace_back(item[0].get<ChipKey>(), std::move(suggestion));
            }
            g.take_suggestions(std::move(suggestions));
            g.note(s.at("note").get<std::string>());
        } else if (op == "accept") {
            g.accept_suggestions();
        } else if (op == "accept_page") {
            g.set_accept_floor(s.at("floor").get<double>());
            g.accept_page();
        } else if (op == "auto_centre") {
            const auto pictures = s.at("pictures").get<std::set<ChipKey>>();
            std::map<ChipKey, Json> found;
            for (const Json& item : s.at("found")) found[item[0].get<ChipKey>()] = item[1];
            g.auto_centre([&](const Chip& chip) {
                ReviewCentreFound out;
                if (pictures.count(chip.key) == 0) {
                    out.waiting = true;
                    return out;
                }
                const auto at = found.find(chip.key);
                REQUIRE(at != found.end());
                if (!at->second.is_null()) {
                    out.centre = {at->second[0].get<double>(), at->second[1].get<double>()};
                }
                return out;
            });
        } else if (op == "as_new") {
            g.set_as_new(s.at("on").get<bool>());
        } else if (op == "hover") {
            g.hover_rest(key());
        } else if (op == "rename") {
            g.rename_verdicts(s.at("old").get<std::string>(), s.at("new").get<std::string>());
            project_changed(true);
        } else if (op == "add_class") {
            g.add_class(s.at("typed").get<std::string>());
        } else if (op == "remove_class") {
            project_changed(false);
        } else if (op == "show_on_image") {
            if (g.show_on_image()) events.push_back(Json::array({"image", *g.detail_key()}));
        } else if (op == "hidden_refresh") {
            project = project_of(s.at("project"));
            g.refresh_labels(false);
        } else if (op == "shown") {
            g.shown();
        } else {
            FAIL("unknown step " << op);
        }
    }
};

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
                replay.run(step);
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
