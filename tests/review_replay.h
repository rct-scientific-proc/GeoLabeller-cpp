#pragma once

// Replaying the Model Review window's sessions as the oracle scripts
// recorded them (tests/oracle/make_review_grid_fixtures.py and
// make_review_parts_fixtures.py, which drives the same steps): the project
// as written, the chips as matched, and each step of the grid played on a
// ReviewGrid with the main window's part (the project, its import and its
// undo) played as the script's host played it. Shared by the grid's test
// and the side parts' test.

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

namespace geolabeller::testing {

inline Json optional_json(const std::optional<std::string>& value) {
    return value ? Json(*value) : Json();
}

inline Json optional_json(const std::optional<std::int64_t>& value) {
    return value ? Json(*value) : Json();
}

inline Json optional_json(const std::optional<double>& value) {
    return value ? Json(*value) : Json();
}

inline Json colour_json(const std::optional<view::Colour>& colour) {
    if (!colour) return Json();
    return std::to_string(colour->r) + "," + std::to_string(colour->g) + "," +
           std::to_string(colour->b);
}

inline std::vector<view::Colour> colours_of(const Json& value) {
    std::vector<view::Colour> out;
    for (const Json& c : value) {
        out.push_back({static_cast<std::uint8_t>(c[0].get<int>()),
                       static_cast<std::uint8_t>(c[1].get<int>()),
                       static_cast<std::uint8_t>(c[2].get<int>())});
    }
    return out;
}

// The project as the script wrote it: classes, and each image with its
// labels [id, class, x, y, when created] - and, where the script gave
// them, its affine and EPSG code.
inline std::unique_ptr<Project> project_of(const Json& data) {
    auto project = std::make_unique<Project>();
    project->classes = data.at("classes").get<std::vector<std::string>>();
    for (const Json& image : data.at("images")) {
        const std::string path = image[0].get<std::string>();
        ImageEntry& entry = project->add_image(path, image[1].get<std::string>(),
                                               image[2].get<std::string>(),
                                               image[3].get<int>(), image[4].get<int>());
        if (image.size() > 6 && !image[6].is_null()) {
            entry.affine = image[6].get<std::array<double, 6>>();
            if (!image[7].is_null()) entry.crs_epsg = image[7].get<int>();
        }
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

inline Verdict note_of(const Json& v) {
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

inline Verdict verdict_of(const Json& v) {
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
inline Chip matched_of(const Json& v) {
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

inline view::KeyPress press_of(const Json& step) {
    using view::SnippetKey;
    const std::string name = step.at("key").get<std::string>();
    view::KeyPress press;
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

// One session's grid, replayed step by step. run() returns false for a
// step that is not the grid's (the caller's own).
struct Replay {
    Settings settings;
    std::unique_ptr<Project> project = std::make_unique<Project>();
    std::unique_ptr<view::ReviewGrid> grid;
    std::vector<view::Colour> colours;
    Json events = Json::array();
    const Json* step = nullptr;
    // What the last step asked of the window beyond the grid: the image
    // window (M with a chip in hand), Measure (R), a file opened, and
    // whether the window's showing caught up on a refresh owed.
    bool show_image = false;
    bool measure = false;
    bool opened = false;
    bool caught_up = false;

    void make(const Json& options) {
        view::ReviewOptions o;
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
        grid = std::make_unique<view::ReviewGrid>(settings, o);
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
        using view::ReviewKey;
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
            const std::vector<view::ChipKey> keys = grid->begin_import();
            events.push_back(Json::array({"import", keys, grid->source()}));
            project = project_of(s.at("project"));
            std::vector<std::pair<view::ChipKey, Verdict>> outcomes;
            for (const Json& item : s.at("outcomes")) {
                outcomes.emplace_back(item[0].get<view::ChipKey>(), verdict_of(item[1]));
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
            show_image = true;
            break;
        case ReviewKey::Measure:
            events.push_back(Json::array({"measure"}));
            measure = true;
            break;
        default:
            break;
        }
    }

    bool run(const Json& s) {
        using view::ChipKey;
        using view::ReviewGrid;
        using view::ReviewSuggestion;
        using view::ReviewCentreFound;
        step = &s;
        show_image = measure = opened = caught_up = false;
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
                opened = true;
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
            if (g.show_on_image()) {
                events.push_back(Json::array({"image", *g.detail_key()}));
                show_image = true;
            }
        } else if (op == "hidden_refresh") {
            project = project_of(s.at("project"));
            g.refresh_labels(false);
        } else if (op == "shown") {
            caught_up = g.shown();
        } else {
            return false;
        }
        return true;
    }
};

}  // namespace geolabeller::testing
