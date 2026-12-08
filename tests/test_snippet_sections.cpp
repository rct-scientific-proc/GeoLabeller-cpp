// The Snippet Editor's sections other than Masks against the Python app's
// own window (tests/oracle/make_snippet_sections_fixtures.py): after every
// step of 40 random sessions - a pick, Notes typed and left, headings drawn
// on the Single view and on Grid cells and carried to linked labels,
// lengths and widths measured and shared, ratings and review marks by
// button and key, Delete and its question, One per object, sections on and
// off - what the main window was told, every section's panel, the arrow
// and the measured lines, and every label's fields.

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "fixture_values.h"
#include "view/snippet_sections.h"

using namespace geolabeller;
using namespace geolabeller::view;
using namespace geolabeller::testing;

namespace {

SnippetEntry entry_of(const Json& value) {
    const auto text = [&value](const char* key) {
        return value.contains(key) ? value.at(key).get<std::string>() : std::string();
    };
    const auto number = [&value](const char* key) -> std::optional<double> {
        return value.contains(key) ? optional_number(value.at(key)) : std::nullopt;
    };
    SnippetEntry entry;
    entry.label_id = value.at("label_id").get<LabelId>();
    entry.image_name = text("image_name");
    entry.image_path = text("image_path");
    entry.group = text("group");
    entry.pixel_x = value.value("pixel_x", 0.0);
    entry.pixel_y = value.value("pixel_y", 0.0);
    entry.class_name = text("class_name");
    entry.linked = value.value("linked", false);
    entry.object_id = text("object_id");
    entry.group_id = text("group_id");
    entry.description = text("description");
    entry.lon = number("lon");
    entry.lat = number("lat");
    entry.orientation_px_rad = number("orientation_px_rad");
    entry.orientation_deg = number("orientation_deg");
    entry.orientation_derived = value.value("orientation_derived", false);
    entry.confidence = value.value("confidence", 0);
    entry.review = text("review");
    entry.length_m = number("length_m");
    entry.width_m = number("width_m");
    entry.masks = Json::array();
    for (int i = 0; i < value.value("masks", 0); ++i) {
        entry.masks.push_back(Json{{"name", "hull"}});
    }
    return entry;
}

Json number_or_null(std::optional<double> value) {
    return value ? Json(*value) : Json();
}

Json ids_json(const std::vector<LabelId>& ids) {
    Json out = Json::array();
    for (LabelId id : ids) out.push_back(id);
    return out;
}

// Numbers within a part in 10^9 (geodesics and angles go through PROJ and
// the maths library on both sides); everything else exactly.
void compare(const Json& mine, const Json& theirs, const std::string& at,
             std::vector<std::string>& out) {
    if (mine.is_number() && theirs.is_number() && !mine.is_boolean() &&
        !theirs.is_boolean()) {
        const double a = mine.get<double>();
        const double b = theirs.get<double>();
        if (a != b && std::abs(a - b) > 1e-9 * std::max(1.0, std::abs(b))) {
            out.push_back(at + ": " + mine.dump() + " != " + theirs.dump());
        }
        return;
    }
    if (mine.is_array() && theirs.is_array() && mine.size() == theirs.size()) {
        for (size_t i = 0; i < mine.size(); ++i) {
            compare(mine[i], theirs[i], at + "/" + std::to_string(i), out);
        }
        return;
    }
    if (mine.is_object() && theirs.is_object() && mine.size() == theirs.size()) {
        for (const auto& item : theirs.items()) {
            if (!mine.contains(item.key())) {
                out.push_back(at + ": no " + item.key());
                continue;
            }
            compare(mine.at(item.key()), item.value(), at + "/" + item.key(), out);
        }
        return;
    }
    if (mine != theirs) out.push_back(at + ": " + mine.dump() + " != " + theirs.dump());
}

Json fields_of(const SnippetEntry& entry) {
    return Json::array({number_or_null(entry.orientation_px_rad),
                        number_or_null(entry.orientation_deg), entry.orientation_derived,
                        number_or_null(entry.length_m), number_or_null(entry.width_m),
                        entry.confidence, entry.review, entry.description,
                        entry.group_id});
}

// The window round the sections, as the Python SnippetEditor is: the list,
// the sections switched on, what the sections tell the main window.
struct Window {
    std::map<std::string, ImageEntry> images;
    SnippetStrip strip;
    SnippetSections sections;
    Json events = Json::array();
    std::array<int, 2> corner{0, 0};
    std::map<std::string, bool> on{{"notes", true},  {"orientation", true},
                                   {"masks", true},  {"size", true},
                                   {"confidence", true}, {"review", true}};

    explicit Window(const Json& image_records)
        : sections(strip, [this](const std::string& path) -> const ImageEntry* {
              const auto found = images.find(path);
              return found == images.end() ? nullptr : &found->second;
          }) {
        for (const Json& record : image_records) {
            if (!record.at("readable").get<bool>()) continue;
            ImageEntry image;
            image.path = record.at("path").get<std::string>();
            image.original_width = record.at("width").get<int>();
            image.original_height = record.at("height").get<int>();
            if (!record.at("affine").is_null()) {
                std::array<double, 6> affine{};
                for (int i = 0; i < 6; ++i) affine[i] = record.at("affine")[i].get<double>();
                image.affine = affine;
                if (!record.at("epsg").is_null()) {
                    image.crs_epsg = record.at("epsg").get<int>();
                } else {
                    image.crs_wkt = record.at("wkt").get<std::string>();
                }
            }
            images[image.path] = image;
        }
        strip.on_picked = [this](const SnippetEntry* entry) {
            sections.show_entry(entry ? strip.entry(entry->label_id) : nullptr, corner);
        };
        SectionOut& out = sections.out;
        out.orientation_changed = [this](LabelId id, std::optional<double> rad,
                                         std::optional<double> deg, bool derived) {
            events.push_back(Json::array(
                {"orientation", Json::array({id}),
                 Json::array({number_or_null(rad), number_or_null(deg), derived})}));
        };
        out.size_changed = [this](LabelId id, std::optional<double> length,
                                  std::optional<double> width) {
            events.push_back(Json::array(
                {"size", Json::array({id}),
                 Json::array({number_or_null(length), number_or_null(width)})}));
        };
        out.confidence_changed = [this](LabelId id, int value) {
            events.push_back(Json::array({"confidence", Json::array({id}), value}));
        };
        out.confidences_changed = [this](const std::vector<LabelId>& ids, int value) {
            events.push_back(Json::array({"confidences", ids_json(ids), value}));
        };
        out.review_changed = [this](LabelId id, const std::string& status) {
            events.push_back(Json::array({"review", Json::array({id}), status}));
        };
        out.reviews_changed = [this](const std::vector<LabelId>& ids,
                                     const std::string& status) {
            events.push_back(Json::array({"reviews", ids_json(ids), status}));
        };
        out.remove_requested = [this](LabelId id) {
            events.push_back(Json::array({"remove", Json::array({id}), nullptr}));
        };
        out.description_changed = [this](LabelId id, const std::string& text) {
            events.push_back(Json::array({"description", Json::array({id}), text}));
        };
        out.group_id_changed = [this](LabelId id, const std::string& text) {
            events.push_back(Json::array({"group_id", Json::array({id}), text}));
        };
        out.advance_requested = [this] { strip.cycle(1); };
        apply_sections();
    }

    void apply_sections() {
        std::vector<const Worklist*> worklists;
        for (const char* key : {"notes", "orientation", "masks", "size", "confidence",
                                "review"}) {
            if (!on[key]) continue;
            if (const Worklist* worklist = worklist_of(key)) worklists.push_back(worklist);
        }
        strip.set_worklists(worklists);
        sections.size.shown = on["size"];
    }

    Json state() {
        Json out = Json::object();
        out["current"] = strip.current_id() ? Json(*strip.current_id()) : Json();
        out["corner"] = Json::array({corner[0], corner[1]});
        out["events"] = events;
        events = Json::array();
        const NotesSection& notes = sections.notes;
        out["notes"] = Json::array({notes.description, notes.group_id, notes.enabled()});
        out["orientation"] = Json::array({sections.orientation.readout(),
                                          sections.orientation.can_clear()});
        const SizeSection& size = sections.size;
        out["size"] = Json::array(
            {size.length_text(), size.width_text(),
             size.target() == SizeSection::Target::Length ? "length" : "width",
             size.live_text(), size.note(), size.can_clear(), size.available()});
        Json lines = Json::array();
        for (const SizeSection::Line& line : size.lines()) {
            lines.push_back(Json::array({line.sx, line.sy, line.ex, line.ey, line.caption}));
        }
        out["lines"] = lines;
        const ConfidenceSection& confidence = sections.confidence;
        out["confidence"] = Json::array(
            {confidence.value(), confidence.enabled(), confidence.can_clear()});
        const ReviewSection& review = sections.review;
        out["review"] =
            Json::array({review.status_text(), review.can_clear(), review.enabled()});
        const auto arrow = sections.orientation.arrow(corner, on["orientation"]);
        out["arrow"] = arrow ? Json::array({arrow->angle_rad, arrow->derived, arrow->x,
                                            arrow->y})
                             : Json();
        return out;
    }
};

// The list as the Python oracle records it.
Json list_state(const SnippetStrip& strip) {
    Json captions = Json::array();
    for (LabelId id : strip.rows()) captions.push_back(strip.caption(id));
    return Json{{"rows", ids_json(strip.rows())},
                {"captions", captions},
                {"filter_texts", strip.filter_texts()},
                {"message", strip.message()}};
}

// A key's removal question, asked or not, against the Python one; the
// answer given as it was there.
void check_question(SnippetSections& sections, bool asked, const Json& step) {
    const Json& question = step.at("question");
    CHECK(asked == !question.is_null());
    if (!asked) return;
    CHECK(sections.review.removal_question() == question.get<std::string>());
    if (step.at("answer").get<bool>()) sections.review.remove();
}

std::array<double, 4> line_of(const Json& step) {
    const Json& line = step.at("line");
    return {line[0].get<double>(), line[1].get<double>(), line[2].get<double>(),
            line[3].get<double>()};
}

}  // namespace

TEST_CASE("The Snippet Editor's sections do as the Python app's do",
          "[snippet_sections]") {
    const Json fixture = json_file(std::string(GEOLABELLER_FIXTURES) +
                                   "/snippet_sections/sessions.json");
    size_t steps = 0;
    for (const Json& session : fixture.at("sessions")) {
        Window window(fixture.at("images"));
        std::map<LabelId, Json> last_fields;
        Json last_list;
        for (const Json& step : session.at("steps")) {
            ++steps;
            const std::string op = step.at("op").get<std::string>();
            const Json& want = step.at("state");
            INFO("seed " << session.at("seed").get<int>() << " step " << steps << " "
                         << op);
            // The Single view's window, as the Python one stood after the
            // step: a pick in the step moves it, and nothing else does.
            window.corner = {want.at("corner")[0].get<int>(),
                             want.at("corner")[1].get<int>()};
            SnippetSections& sections = window.sections;
            SnippetStrip& strip = window.strip;
            if (op == "labels") {
                std::vector<SnippetEntry> entries;
                for (const Json& value : step.at("entries")) entries.push_back(entry_of(value));
                sections.size.share_with_linked = step.at("size_linked").get<bool>();
                strip.set_shown_image("");
                strip.set_labels(entries);
            } else if (op == "select") {
                CHECK(strip.select(step.at("label_id").get<LabelId>()) ==
                      step.at("result").get<bool>());
            } else if (op == "step") {
                strip.cycle(step.at("delta").get<int>());
            } else if (op == "type_description") {
                sections.notes.description = step.at("text").get<std::string>();
                sections.notes.description_typed = true;
            } else if (op == "type_group") {
                sections.notes.group_id = step.at("text").get<std::string>();
                sections.notes.group_typed = true;
            } else if (op == "notes_escape") {
                sections.notes.put_back();
            } else if (op == "notes_leave") {
                if (step.at("which") == "description") {
                    sections.notes.store_description();
                } else {
                    sections.notes.store_group_id();
                }
            } else if (op == "orient_single") {
                const auto l = line_of(step);
                sections.orientation.single_line(l[0], l[1], l[2], l[3], window.corner);
            } else if (op == "orient_grid") {
                const auto l = line_of(step);
                sections.orientation.grid_line(step.at("label_id").get<LabelId>(), l[0],
                                               l[1], l[2], l[3]);
            } else if (op == "orient_clear") {
                sections.orientation.clear(step.at("label_id").get<LabelId>());
            } else if (op == "orient_clear_single") {
                sections.orientation.clear_in_hand();
            } else if (op == "propagate") {
                sections.orientation.propagate = step.at("on").get<bool>();
            } else if (op == "measure_moved") {
                const auto l = line_of(step);
                sections.size.line_moved(l[0], l[1], l[2], l[3]);
            } else if (op == "measure_drawn") {
                const auto l = line_of(step);
                sections.size.line_drawn(l[0], l[1], l[2], l[3]);
            } else if (op == "measure_clear") {
                sections.size.clear();
            } else if (op == "size_key") {
                const char letter = step.at("key").get<std::string>()[0];
                CHECK(sections.size.key(letter) == step.at("result").get<bool>());
            } else if (op == "size_linked") {
                sections.size.share_with_linked = step.at("on").get<bool>();
            } else if (op == "rate") {
                sections.confidence.rate(step.at("value").get<int>());
            } else if (op == "confidence_key") {
                const char letter = step.at("key").get<std::string>()[0];
                CHECK(sections.confidence.key(letter) == step.at("result").get<bool>());
            } else if (op == "confidence_advance") {
                sections.confidence.advance = step.at("on").get<bool>();
            } else if (op == "mark") {
                sections.review.mark(step.at("status").get<std::string>());
            } else if (op == "review_key") {
                const std::string key = step.at("key").get<std::string>();
                const bool is_delete = key == "Delete";
                const auto result = sections.review.key(is_delete ? 0 : key[0], is_delete);
                check_question(sections, result == ReviewSection::KeyResult::AskRemove,
                               step);
                CHECK((result != ReviewSection::KeyResult::NotMine) ==
                      step.at("result").get<bool>());
            } else if (op == "window_key") {
                // To the sections switched on, in their order.
                const std::string key = step.at("key").get<std::string>();
                const bool is_delete = key == "Delete";
                const auto result =
                    sections.key(is_delete ? 0 : key[0], is_delete, window.on["size"],
                                 window.on["confidence"], window.on["review"]);
                check_question(sections, result == SnippetSections::KeyResult::AskRemove,
                               step);
                CHECK((result != SnippetSections::KeyResult::NotMine) ==
                      step.at("result").get<bool>());
            } else if (op == "filter") {
                strip.set_filter_mode(step.at("mode").get<int>());
            } else if (op == "review_advance") {
                sections.review.advance = step.at("on").get<bool>();
            } else if (op == "one_per_object") {
                strip.set_one_per_object(step.at("on").get<bool>());
            } else if (op == "section") {
                // A header already so is not toggled: nothing is applied.
                bool& on = window.on[step.at("key").get<std::string>()];
                const bool want_on = step.at("on").get<bool>();
                if (on != want_on) {
                    on = want_on;
                    window.apply_sections();
                }
            } else {
                FAIL("unknown step " << op);
            }

            Json got = window.state();
            std::vector<std::string> differences;
            for (const char* key : {"current", "events", "notes", "orientation", "size",
                                    "lines", "confidence", "review", "arrow"}) {
                compare(got.at(key), want.at(key), key, differences);
            }
            // The list, against the last one recorded (only changes are).
            if (want.contains("list")) last_list = want.at("list");
            compare(list_state(strip), last_list, "list", differences);
            // Every label's fields, against the ones the step changed.
            for (const auto& [id_text, fields] : want.at("fields").items()) {
                const LabelId id = static_cast<LabelId>(std::stoll(id_text));
                const SnippetEntry* entry = strip.entry(id);
                REQUIRE(entry != nullptr);
                last_fields[id] = fields;
            }
            for (const SnippetEntry& entry : strip.entries()) {
                const auto found = last_fields.find(entry.label_id);
                if (found == last_fields.end()) continue;
                compare(fields_of(entry), found->second,
                        "fields/" + std::to_string(entry.label_id), differences);
            }
            for (const std::string& difference : differences) {
                INFO(difference);
                CHECK(false);
            }
            if (!differences.empty()) break;
        }
    }
    CHECK(steps > 2000);
}
