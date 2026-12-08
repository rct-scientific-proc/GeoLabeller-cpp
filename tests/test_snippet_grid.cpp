// The Snippet Editor's Grid view against the Python app's own
// OrientationEditor (tests/oracle/make_snippet_grid_fixtures.py): after
// every step of 40 random sessions, the page and its buttons, the pick,
// Change class, each cell's caption and review, the mode, the reject
// waiting to be told from a double-click, and what the Grid told its host.

#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "fixture_values.h"
#include "view/snippet_grid.h"

using namespace geolabeller;
using namespace geolabeller::view;
using namespace geolabeller::testing;

namespace {

// An entry as the fixture holds it: a field left out is empty, and the
// image's path is C:/imagery/<image_name>.tif.
SnippetEntry entry_of(const Json& value) {
    const auto text = [&value](const char* key) {
        return value.contains(key) ? value.at(key).get<std::string>()
                                   : std::string();
    };
    const auto number = [&value](const char* key) -> std::optional<double> {
        return value.contains(key) ? optional_number(value.at(key))
                                   : std::nullopt;
    };
    SnippetEntry entry;
    entry.label_id = value.at("label_id").get<LabelId>();
    entry.image_name = text("image_name");
    entry.image_path = "C:/imagery/" + entry.image_name + ".tif";
    entry.group = text("group");
    entry.class_name = text("class_name");
    entry.object_id = text("object_id");
    entry.group_id = text("group_id");
    entry.orientation_px_rad = number("orientation_px_rad");
    entry.orientation_deg = number("orientation_deg");
    entry.orientation_derived = value.value("orientation_derived", false);
    entry.confidence = value.value("confidence", 0);
    entry.review = text("review");
    entry.length_m = number("length_m");
    entry.width_m = number("width_m");
    entry.masks = value.contains("masks") ? value.at("masks") : Json::array();
    return entry;
}

Json ids_of(const std::vector<LabelId>& ids) {
    Json out = Json::array();
    for (LabelId id : ids) out.push_back(id);
    return out;
}

Json state_of(const SnippetGrid& grid, const SnippetStrip& strip, Json& events) {
    Json out = Json::object();
    out["cells"] = ids_of(grid.cells());
    out["page"] = grid.page();
    out["page_text"] = grid.page_text();
    out["back"] = grid.can_go_back();
    out["on"] = grid.can_go_on();
    out["selected"] = ids_of(grid.selected());
    out["selected_text"] = grid.selected_text();
    out["can_change"] = grid.can_change_class();
    Json captions = Json::array();
    Json reviews = Json::array();
    for (LabelId id : grid.cells()) {
        captions.push_back(grid.caption(id));
        reviews.push_back(grid.cell_review(id));
    }
    out["captions"] = captions;
    out["reviews"] = reviews;
    out["mode"] = grid.mode();
    out["rows"] = ids_of(strip.rows());
    out["current"] = strip.current_id() ? Json(*strip.current_id()) : Json();
    out["events"] = events;
    events = Json::array();
    return out;
}

}  // namespace

TEST_CASE("The Grid pages, picks and marks as the Python grid does",
          "[snippet_grid]") {
    const Json fixture = json_file(std::string(GEOLABELLER_FIXTURES) +
                                   "/snippet_grid/sessions.json");
    size_t steps = 0;
    for (const Json& session : fixture.at("sessions")) {
        SnippetStrip strip;
        SnippetGrid grid(strip);
        Json events = Json::array();
        strip.on_rebuilt = [&grid](bool anew) { grid.strip_rebuilt(anew); };
        grid.on_review_marked = [&events](LabelId id, const std::string& s) {
            events.push_back(Json::array({"review_marked", Json::array({id}), s}));
        };
        grid.on_reviews_marked = [&events](const std::vector<LabelId>& ids,
                                           const std::string& s) {
            events.push_back(Json::array({"reviews_marked", ids_of(ids), s}));
        };
        grid.on_classes_requested = [&events](const std::vector<LabelId>& ids,
                                              const std::string& name) {
            events.push_back(Json::array({"classes", ids_of(ids), name}));
        };
        grid.on_open_requested = [&events](LabelId id) {
            events.push_back(Json::array({"open", Json::array({id}), ""}));
        };
        int at = 0;
        Json last = Json::object();
        for (const Json& step : session.at("steps")) {
            const std::string op = step.at("op").get<std::string>();
            INFO("seed " << session.at("seed").get<int>() << " step " << at
                         << " " << op);
            ++at;
            if (op == "worklists") {
                std::vector<const Worklist*> worklists;
                for (const Json& key : step.at("keys")) {
                    worklists.push_back(worklist_of(key.get<std::string>()));
                }
                strip.set_worklists(worklists);
            } else if (op == "view") {
                const bool single = step.at("single").get<bool>();
                grid.set_active(!single);
                strip.current_in_hand = single;
            } else if (op == "labels") {
                std::vector<SnippetEntry> entries;
                for (const Json& value : step.at("entries")) {
                    entries.push_back(entry_of(value));
                }
                strip.set_labels(std::move(entries));
            } else if (op == "class") {
                strip.choose_class(step.at("index").get<int>());
            } else if (op == "filter") {
                strip.set_filter_mode(step.at("mode").get<int>());
            } else if (op == "one_per_object") {
                strip.set_one_per_object(step.at("on").get<bool>());
            } else if (op == "select") {
                CHECK(strip.select(step.at("label_id").get<LabelId>()) ==
                      step.at("result").get<bool>());
            } else if (op == "page") {
                grid.step_page(step.at("delta").get<int>());
            } else if (op == "pick") {
                grid.pick(step.at("label_id").get<LabelId>(),
                          step.at("ctrl").get<bool>(),
                          step.at("shift").get<bool>());
            } else if (op == "select_all") {
                grid.select_all();
            } else if (op == "select_none") {
                CHECK(grid.select_none() == step.at("result").get<bool>());
            } else if (op == "classes") {
                grid.set_classes(step.at("names").get<std::vector<std::string>>());
            } else if (op == "class_text") {
                grid.class_text = step.at("text").get<std::string>();
            } else if (op == "apply_class") {
                grid.apply_class();
            } else if (op == "mode") {
                grid.set_mode(step.at("mode").get<std::string>());
            } else if (op == "review_shown") {
                grid.set_review_shown(step.at("on").get<bool>());
            } else if (op == "orientation_shown") {
                grid.set_orientation_shown(step.at("on").get<bool>());
            } else if (op == "key") {
                const std::string key = step.at("key").get<std::string>();
                const bool used = key == "Escape" ? grid.key_pressed(0, true)
                                                  : grid.key_pressed(key[0], false);
                CHECK(used == step.at("result").get<bool>());
            } else if (op == "review_click") {
                grid.review_clicked(step.at("label_id").get<LabelId>(),
                                    step.at("asked").get<std::string>(), 0.0);
            } else if (op == "open") {
                grid.open_requested(step.at("label_id").get<LabelId>());
            } else if (op == "flush") {
                grid.flush_review();
            } else if (op == "accept_page") {
                grid.accept_page();
            } else if (op == "refresh_review") {
                const LabelId id = step.at("label_id").get<LabelId>();
                REQUIRE(strip.entry(id) != nullptr);
                strip.entry(id)->review = step.at("review").get<std::string>();
                grid.refresh_review(id);
            } else {
                FAIL("unknown step " << op);
            }
            const Json expected = step.at("state");
            Json got = state_of(grid, strip, events);
            const Json pending = expected.at("pending");
            CHECK(grid.review_waiting() == !pending.is_null());
            for (const auto& [key, value] : expected.items()) {
                if (key == "pending") continue;
                INFO(key);
                const bool listed = key == "cells" || key == "captions" ||
                                    key == "reviews" || key == "rows";
                if (listed && value.is_null()) {
                    CHECK(got.at(key).dump() == last.at(key).dump());
                } else {
                    CHECK(got.at(key).dump() == value.dump());
                    last[key] = value;
                }
            }
            ++steps;
        }
    }
    CHECK(steps > 1500);
}

TEST_CASE("A reject waits for the double-click time", "[snippet_grid]") {
    SnippetStrip strip;
    SnippetGrid grid(strip);
    strip.on_rebuilt = [&grid](bool anew) { grid.strip_rebuilt(anew); };
    std::vector<std::pair<LabelId, std::string>> marked;
    grid.on_review_marked = [&marked](LabelId id, const std::string& status) {
        marked.emplace_back(id, status);
    };
    SnippetEntry entry;
    entry.label_id = 7;
    entry.class_name = "boat";
    entry.image_name = "a";
    strip.set_labels({entry});
    grid.set_mode(kGridReview);
    grid.set_double_click_time(0.4);
    grid.review_clicked(7, kReviewRejected, 10.0);
    CHECK(grid.cell_review(7) == kReviewRejected);     // shown at once
    CHECK(strip.entry(7)->review.empty());               // stored later
    grid.tick(10.3);
    CHECK(marked.empty());
    grid.tick(10.4);
    REQUIRE(marked.size() == 1);
    CHECK(strip.entry(7)->review == kReviewRejected);
    // A double-click takes the first click back.
    grid.review_clicked(7, kReviewRejected, 20.0);     // again: unrejected
    CHECK(grid.cell_review(7).empty());
    grid.open_requested(7);
    grid.tick(30.0);
    CHECK(marked.size() == 1);
    CHECK(strip.entry(7)->review == kReviewRejected);
}
