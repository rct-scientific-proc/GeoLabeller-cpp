// The Snippet Editor's strip against the Python app's own SnippetStrip
// (tests/oracle/make_snippet_strip_fixtures.py): after every step of 60
// random sessions, the Class dropdown, the Show filter and its counts,
// the rows and their captions, the snippet in hand, the line under the
// list, what the strip told its host, and what a value given to the
// snippet in hand would go to, and every entry's row key.

#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "fixture_values.h"
#include "view/snippet_strip.h"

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
    entry.pixel_x = number("pixel_x").value_or(0.0);
    entry.pixel_y = number("pixel_y").value_or(0.0);
    entry.class_name = text("class_name");
    entry.linked = value.value("linked", false);
    entry.object_id = text("object_id");
    entry.group_id = text("group_id");
    entry.description = text("description");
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

std::vector<const Worklist*> worklists_of(const Json& keys) {
    std::vector<const Worklist*> out;
    for (const Json& key : keys) {
        out.push_back(worklist_of(key.get<std::string>()));
    }
    return out;
}

Json optional_text(const std::optional<std::string>& text) {
    return text ? Json(*text) : Json();
}

// What the strip shows, as the oracle records it.
Json state_of(const SnippetStrip& strip, Json& events) {
    Json out = Json::object();
    Json items = Json::array();
    for (const auto& item : strip.class_items()) {
        items.push_back(Json::array(
            {item.text, item.separator ? Json() : Json(item.data)}));
    }
    out["class_items"] = items;
    out["class_index"] = strip.class_index();
    out["filter_texts"] = strip.filter_texts();
    out["filter_mode"] = strip.filter_mode();
    Json rows = Json::array();
    Json captions = Json::array();
    for (LabelId id : strip.rows()) {
        rows.push_back(id);
        captions.push_back(strip.caption(id));
    }
    out["rows"] = rows;
    out["captions"] = captions;
    out["current"] = strip.current_id() ? Json(*strip.current_id()) : Json();
    out["current_row"] = strip.current_row();
    out["message"] = strip.message();
    out["events"] = events;
    events = Json::array();
    Json stands = Json::array();
    if (const SnippetEntry* current = strip.current_entry()) {
        for (const SnippetEntry* entry :
             const_cast<SnippetStrip&>(strip).stands_for(current->label_id)) {
            stands.push_back(entry->label_id);
        }
    }
    out["stands_for"] = stands;
    Json keys = Json::array();
    for (const SnippetEntry& entry : strip.entries()) {
        keys.push_back(strip.row_key(entry));
    }
    out["row_keys"] = keys;
    out["shown_class"] = optional_text(strip.shown_class());
    out["shown_object"] = optional_text(strip.shown_object());
    return out;
}

}  // namespace

TEST_CASE("The strip lists, counts and steps as the Python strip does",
          "[snippet_strip]") {
    const Json fixture = json_file(std::string(GEOLABELLER_FIXTURES) +
                                   "/snippet_strip/sessions.json");
    size_t steps = 0;
    for (const Json& session : fixture.at("sessions")) {
        SnippetStrip strip;
        Json events = Json::array();
        strip.on_picked = [&events](const SnippetEntry* entry) {
            events.push_back(Json::array(
                {"picked", entry == nullptr ? Json() : Json(entry->label_id)}));
        };
        strip.on_rebuilt = [&events](bool anew) {
            events.push_back(Json::array({"rebuilt", anew}));
        };
        int at = 0;
        Json last = Json::object();
        for (const Json& step : session.at("steps")) {
            const std::string op = step.at("op").get<std::string>();
            INFO("seed " << session.at("seed").get<int>() << " step " << at
                         << " " << op);
            ++at;
            if (op == "worklists") {
                strip.set_worklists(worklists_of(step.at("keys")));
            } else if (op == "known") {
                strip.set_known_classes(
                    step.at("names").get<std::vector<std::string>>());
            } else if (op == "labels") {
                if (step.contains("shown_image")) {
                    const Json& image = step.at("shown_image");
                    strip.set_shown_image(
                        image.is_null() ? "" : image.get<std::string>());
                }
                std::vector<SnippetEntry> entries;
                for (const Json& value : step.at("entries")) {
                    entries.push_back(entry_of(value));
                }
                strip.set_labels(std::move(entries));
            } else if (op == "one_per_object") {
                strip.set_one_per_object(step.at("on").get<bool>());
            } else if (op == "shown_image") {
                const Json& image = step.at("image");
                strip.set_shown_image(image.is_null() ? ""
                                                      : image.get<std::string>());
            } else if (op == "class") {
                strip.choose_class(step.at("index").get<int>());
            } else if (op == "filter") {
                strip.set_filter_mode(step.at("mode").get<int>());
            } else if (op == "row") {
                strip.set_current_row(step.at("row").get<int>());
            } else if (op == "select") {
                CHECK(strip.select(step.at("label_id").get<LabelId>()) ==
                      step.at("result").get<bool>());
            } else if (op == "cycle") {
                strip.cycle(step.at("delta").get<int>());
            } else if (op == "edit") {
                const LabelId id = step.at("label_id").get<LabelId>();
                SnippetEntry* entry = strip.entry(id);
                REQUIRE(entry != nullptr);
                *entry = entry_of(step.at("entry"));
                if (step.at("many").get<bool>()) {
                    strip.refresh_many({id});
                } else {
                    strip.refresh(id);
                }
            } else if (op == "in_hand") {
                strip.current_in_hand = step.at("on").get<bool>();
            } else if (op == "show_object") {
                CHECK(strip.show_object(step.at("object_id").get<std::string>()) ==
                      step.at("result").get<bool>());
            } else if (op == "refill") {
                strip.refill();
            } else {
                FAIL("unknown step " << op);
            }
            const Json expected = step.at("state");
            const Json got = state_of(strip, events);
            for (const auto& [key, value] : expected.items()) {
                INFO(key);
                // A list the same as at the step before is null.
                const bool listed = key == "class_items" ||
                                    key == "filter_texts" || key == "rows" ||
                                    key == "captions" || key == "row_keys";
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
    CHECK(steps == 2500);
}

TEST_CASE("Worklists are each section's", "[snippet_strip]") {
    CHECK(worklist_of("notes") == nullptr);
    CHECK(worklist_of("bogus") == nullptr);
    SnippetEntry entry;
    const Worklist* review = worklist_of("review");
    REQUIRE(review != nullptr);
    entry.review = "bogus";
    CHECK_FALSE(review->is_done(entry));
    CHECK(review->badge(entry).empty());
    entry.review = kReviewRecheck;
    CHECK_FALSE(review->is_done(entry));
    CHECK(review->badge(entry) == "  [?]");
    const Worklist* confidence = worklist_of("confidence");
    entry.confidence = 7;
    CHECK_FALSE(confidence->is_done(entry));
    CHECK(confidence->badge(entry).empty());
    entry.confidence = 5;
    CHECK(confidence->badge(entry) == "  [5/5]");
    const Worklist* size = worklist_of("size");
    entry.length_m = 12.25;
    CHECK_FALSE(size->is_done(entry));
    CHECK(size->badge(entry) == "  [12.2\xC3\x97? m]");
    entry.width_m = 0.05;
    CHECK(size->is_done(entry));
    CHECK(size->badge(entry) == "  [12.2\xC3\x97" "0.1 m]");
}
