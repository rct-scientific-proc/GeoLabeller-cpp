// The Model Review window's side parts - Details, the reference strip,
// Show on image and the description popup - against the Python app's own
// window (tests/oracle/make_review_parts_fixtures.py). The sessions are
// the grid's, replayed on a ReviewGrid, with the parts wired to it as the
// window wires them (the header of each part says how); after every step,
// everything each part shows, and every picture the window asked for,
// against what the Python widgets showed and asked for. Then the pure
// rules, case by case.

#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/python_lower.h"
#include "core/python_text.h"
#include "core/review_rules.h"
#include "fixture_values.h"
#include "raster/snippet_read.h"
#include "review_replay.h"
#include "view/review_description.h"
#include "view/review_detail.h"
#include "view/review_image.h"
#include "view/review_reference.h"

using namespace geolabeller;
using namespace geolabeller::view;
using namespace geolabeller::testing;

namespace {

const Json& fixture() {
    static const Json data =
        json_file(std::string(GEOLABELLER_FIXTURES) + "/review_parts/sessions.json");
    return data;
}

// The script's measure of a text in the popup: a line every 40 characters
// of a paragraph, 15 px a line.
int fake_height(const std::string& words) {
    const Json& constants = fixture().at("constants");
    const auto chars = constants.at("line_chars").get<size_t>();
    const int line_px = constants.at("line_px").get<int>();
    int lines = 0;
    size_t start = 0;
    while (true) {
        const size_t end = words.find('\n', start);
        const std::string paragraph =
            words.substr(start, end == std::string::npos ? std::string::npos : end - start);
        const size_t n = code_points(paragraph).size();
        lines += std::max<int>(1, static_cast<int>((n + chars - 1) / chars));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return lines * line_px;
}

Json pair_json(const std::optional<std::array<double, 2>>& p) {
    if (!p) return Json();
    return Json::array({(*p)[0], (*p)[1]});
}

// The image's display settings, a version of them as the script counted
// its changes.
DisplaySettings display_version(int version) {
    DisplaySettings settings;
    settings.band = 1 + version;
    return settings;
}

// int(settings.value(key, fallback)) as the window reads a number, a
// value that is not one giving the fallback.
int setting_int(const Json& options, const char* name, int fallback) {
    if (!options.contains(name)) return fallback;
    const std::optional<std::int64_t> value = python_int_of(options.at(name));
    return value ? static_cast<int>(*value) : fallback;
}

struct Parts {
    Replay replay;
    std::unique_ptr<ReviewDetail> detail;
    std::unique_ptr<ReviewReference> reference;
    ReviewImage image;
    bool image_made = false;            // the window made on the first M
    int view_w = 0;
    int view_h = 0;
    std::map<std::string, int> display;
    std::vector<std::string> pending;   // overview reads running, oldest first
    std::optional<DetailRead> detail_read;
    std::vector<ReferenceRead> ref_reads;
    Json image_events = Json::array();
    // Python's strip generation -> the model's. Python sometimes asks for
    // a batch twice in one step (an import: set_classes forces one, the
    // rebuild after it another, the first cancelled by the rebuild); the
    // model asks once. A step makes a new batch in both or in neither,
    // and the last batch's reads are the same; a Python generation the
    // model never made answers as a stale one.
    std::map<std::uint64_t, std::uint64_t> gen_of;

    std::uint64_t model_gen(std::uint64_t python_gen) const {
        const auto found = gen_of.find(python_gen);
        return found == gen_of.end() ? std::numeric_limits<std::uint64_t>::max()
                                     : found->second;
    }

    ReviewGrid& grid() { return *replay.grid; }
    const Project* project() const { return replay.project.get(); }

    DisplaySettings display_of(const std::string& path) const {
        const auto found = display.find(path);
        return display_version(found == display.end() ? 0 : found->second);
    }

    void make(const Json& options) {
        replay.make(options);
        bool shown = true;
        if (options.contains("details")) {
            shown = python_lower(python_str(options.at("details"))) != "false";
        }
        detail = std::make_unique<ReviewDetail>(
            setting_int(options, "context", kDetailDefaultContext), shown);
        reference = std::make_unique<ReviewReference>(
            setting_int(options, "ref_columns", kReferenceDefaultColumns), shown);
        image = ReviewImage{};
        image_made = false;
        pending.clear();
        display.clear();
    }

    // What the window does after every call into the grid.
    void wire() {
        const std::vector<ChipKey> reloaded = grid().take_reloads();
        detail->follow(grid(), project(), reloaded);
        reference->follow(grid(), project());
        image.follow(grid(), reloaded);
    }

    // The reads asked for, collected as the window hands them on.
    void collect() {
        if (auto read = detail->take_read()) detail_read = std::move(read);
        std::vector<ReferenceRead> reads = reference->take_reads();
        if (!reads.empty()) ref_reads = std::move(reads);
        for (std::string& path : image.take_reads()) pending.push_back(std::move(path));
        for (ImageEvent event : image.take_events()) {
            image_events.push_back(event == ImageEvent::Fit ? "fit" : "bring");
        }
    }

    // A step of the side parts; false when it is not one of theirs.
    bool run(const Json& s, std::optional<Json>& popup) {
        const std::string op = s.at("op").get<std::string>();
        ReviewGrid& g = grid();
        if (op == "view_size") {
            view_w = s.at("w").get<int>();
            view_h = s.at("h").get<int>();
        } else if (op == "detail_pixels") {
            std::optional<std::array<int, 2>> size;
            if (!s.at("size").is_null()) {
                size = std::array<int, 2>{s.at("size")[0].get<int>(), s.at("size")[1].get<int>()};
            }
            detail->take_pixels(s.at("key").get<ChipKey>(), size, g);
        } else if (op == "context") {
            detail->set_context(s.at("value").get<int>(), g);
        } else if (op == "measure_toggle") {
            detail->toggle_measure();
        } else if (op == "press" || op == "move") {
            const double x = s.at("x").get<double>();
            const double y = s.at("y").get<double>();
            // The widget's size then: the layout sizes it too.
            view_w = s.at("w").get<int>();
            view_h = s.at("h").get<int>();
            if (op == "move") {
                detail->move(x, y, view_w, view_h);
            } else {
                const std::string button = s.at("button").get<std::string>();
                detail->press(x, y,
                              button == "left"    ? DetailButton::Left
                              : button == "right" ? DetailButton::Right
                                                  : DetailButton::Middle,
                              view_w, view_h);
            }
        } else if (op == "as_new_tick") {
            const bool on = s.at("on").get<bool>();
            if (detail->tick_as_new(on)) g.set_as_new(on);
        } else if (op == "details") {
            const bool on = s.at("on").get<bool>();
            detail->set_shown(on, g);
            reference->set_shown(on, g, project());
        } else if (op == "ref_class") {
            reference->choose(s.at("index").get<int>(), g, project());
        } else if (op == "ref_columns") {
            reference->set_columns(s.at("value").get<int>());
        } else if (op == "ref_pixels") {
            reference->take_pixels(model_gen(s.at("gen").get<std::uint64_t>()),
                                   s.at("index").get<int>(), s.at("ok").get<bool>());
        } else if (op == "overview") {
            const auto index = s.at("index").get<size_t>();
            const std::string path = s.at("path").get<std::string>();
            REQUIRE(index < pending.size());
            REQUIRE(pending[index] == path);
            pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(index));
            std::optional<ImageOverviewSize> result;
            if (!s.at("result").is_null()) {
                const Json& r = s.at("result");
                result = ImageOverviewSize{r[0].get<int>(), r[1].get<int>(),
                                           r[2].get<double>()};
            }
            image.read_finished(path, result, display_of(path));
        } else if (op == "display") {
            display[s.at("path").get<std::string>()] = s.at("version").get<int>();
        } else if (op == "image_close") {
            image.close();
        } else if (op == "description") {
            const int heading_px = fixture().at("constants").at("heading_px").get<int>();
            const auto shown = review_description_popup(
                g, s.at("key").get<ChipKey>(), s.at("screen_h").get<int>(), heading_px,
                fake_height);
            popup = shown ? Json::array({shown->key, shown->heading, !shown->heading.empty(),
                                         shown->text})
                          : Json();
        } else {
            return false;
        }
        return true;
    }

    // The window's part beyond the grid for a step the grid replayed.
    void after_grid() {
        ReviewGrid& g = grid();
        if (replay.opened) image.close();       // its chip was the old file's
        if (replay.measure) detail->toggle_measure();
        if (replay.show_image) {
            const Chip* chip = g.chip(*g.detail_key());
            REQUIRE(chip != nullptr);
            image.show_chip(*chip, g.options().chip_px, standing_of(*chip),
                            display_of(chip->image_path));
            image_made = true;
        }
        const std::string op = replay.step->at("op").get<std::string>();
        if (op == "shown" && !replay.caught_up) {
            detail->shown_again(g);
            reference->shown_again(g, project());
        }
    }

    Json detail_state() const {
        const ReviewDetail& d = *detail;
        Json points = Json::array();
        for (const auto& p : d.measure_points()) points.push_back(Json::array({p[0], p[1]}));
        Json marks = Json::array();
        for (const DetailMark& m : d.marks()) marks.push_back(Json::array({m.col, m.row, m.text}));
        Json near = Json::array();
        for (const Near& n : d.near()) near.push_back(n.label_id);
        Json out = Json::object();
        out["key"] = optional_json(d.key());
        out["info"] = d.info_text();
        out["description"] = Json::array({d.description_text(), d.description_shown()});
        out["as_new"] = Json::array({d.as_new_shown(), d.as_new_checked()});
        out["image_button"] = d.image_button_enabled();
        out["context"] = d.context();
        out["measure"] = Json::array({d.measuring(), d.measuring(), points, d.measure_text(),
                                      pair_json(d.measure_hover())});
        out["measure_info"] = d.measure_info();
        out["message"] = d.message();
        out["picture"] = d.picture_size() ? Json::array({(*d.picture_size())[0],
                                                         (*d.picture_size())[1]})
                                          : Json();
        out["box"] = d.box() ? Json(std::vector<double>(d.box()->begin(), d.box()->end()))
                             : Json();
        out["centre"] = pair_json(d.centre());
        out["moved"] = d.moved();
        out["frame"] = pair_json(d.picture_frame());
        out["marks"] = marks;
        out["near"] = near;
        out["image"] = d.image_path().empty() ? Json() : Json(d.image_path());
        out["shown"] = d.shown();
        return out;
    }

    Json reference_state() const {
        const ReviewReference& r = *reference;
        Json choices = Json::array();
        for (const ReviewChoice& c : r.choices()) {
            choices.push_back(Json::array({c.text, optional_json(c.data)}));
        }
        Json examples = Json::array();
        Json tips = Json::array();
        Json pictures = Json::array();
        for (size_t i = 0; i < r.examples().size(); ++i) {
            const LearnExample& e = r.examples()[i];
            examples.push_back(Json::array({e.image_path, e.pixel_x, e.pixel_y, e.class_name,
                                            std::string(origin_name(e.origin))}));
            tips.push_back(r.tile_text(i));
            if (r.has_picture(i)) pictures.push_back(i);
        }
        Json out = Json::object();
        out["choices"] = choices;
        out["index"] = r.index();
        out["examples"] = examples;
        out["tips"] = tips;
        out["count"] = r.count_text();
        out["columns"] = Json::array({r.columns(), r.columns()});
        out["pictures"] = pictures;
        out["dirty"] = r.dirty();
        out["gen"] = r.generation();
        return out;
    }

    Json image_state() const {
        if (!image_made) return Json();
        const ReviewImage& w = image;
        const auto version = [](const DisplaySettings& d) { return d.band - 1; };
        Json kept = Json::array();
        for (const ReviewImage::Kept& k : w.kept()) {
            kept.push_back(Json::array({k.path, version(k.display)}));
        }
        const auto& box = w.box_rect();
        Json out = Json::object();
        out["visible"] = w.visible();
        out["title"] = w.title();
        out["info"] = w.text();
        out["path"] = optional_json(w.path());
        out["factor"] = w.factor();
        out["display"] = w.display() ? Json(version(*w.display())) : Json();
        out["chip"] = optional_json(w.chip_key());
        out["size"] = w.chip_px();
        out["standing"] = w.standing();
        out["box"] = Json::array({box[0], box[1], box[2], box[3], w.box_visible()});
        out["mark"] = Json::array({w.mark_pos()[0], w.mark_pos()[1], w.mark_visible(),
                                   w.mark_moved()});
        out["picture"] = Json::array({w.picture().width, w.picture().height});
        out["wanted"] = optional_json(w.wanted());
        out["kept"] = kept;
        return out;
    }
};

// The state as recorded: each part's fields as last written.
struct Expected {
    std::map<std::string, Json> parts;      // "detail", "reference", "image"
    Json grid_detail;
    Json pending = Json::array();

    void take(const Json& state) {
        for (const char* part : {"detail", "reference", "image"}) {
            if (!state.contains(part)) continue;
            const Json& value = state.at(part);
            if (value.is_object() && parts.count(part) && parts[part].is_object()) {
                for (const auto& [k, v] : value.items()) parts[part][k] = v;
            } else {
                parts[part] = value;
            }
        }
        if (state.contains("grid_detail")) grid_detail = state.at("grid_detail");
        if (state.contains("pending")) pending = state.at("pending");
    }
};

bool same_part(const char* name, const Json& want, const Json& got) {
    if (want.is_object() && got.is_object()) {
        bool same = true;
        for (const auto& [k, v] : want.items()) {
            if (!got.contains(k) || got.at(k) != v) {
                UNSCOPED_INFO(name << "." << k << "\n  want " << v.dump() << "\n  got  "
                                   << (got.contains(k) ? got.at(k).dump() : "missing"));
                same = false;
            }
        }
        return same;
    }
    if (want != got) {
        UNSCOPED_INFO(name << "\n  want " << want.dump() << "\n  got  " << got.dump());
        return false;
    }
    return true;
}

Json read_json(const DetailRead& r) {
    return Json::array({r.key, r.path, r.x, r.y, r.size});
}

Json read_json(const ReferenceRead& r) {
    return Json::array({r.generation, r.index, r.path, r.x, r.y, r.size});
}

}  // namespace

TEST_CASE("Details, the reference strip and Show on image follow the grid as in Python",
          "[review_parts]") {
    size_t steps = 0;
    size_t sessions = 0;
    size_t popups = 0;
    for (const Json& session : fixture().at("sessions")) {
        Parts parts;
        Expected expected;
        int at = 0;
        for (const Json& step : session.at("steps")) {
            const std::string op = step.at("op").get<std::string>();
            INFO("seed " << session.at("seed").get<int>() << " ("
                         << session.at("kind").get<std::string>() << ") step " << at << " "
                         << op);
            ++at;
            parts.detail_read.reset();
            parts.ref_reads.clear();
            parts.image_events = Json::array();
            std::optional<Json> popup;
            if (op == "classes" && step.contains("project")) {
                parts.replay.project = project_of(step.at("project"));
            }
            const std::uint64_t gen_before = parts.reference
                                                 ? parts.reference->generation()
                                                 : std::numeric_limits<std::uint64_t>::max();
            if (op == "new") {
                parts.make(step.at("options"));
                parts.gen_of.clear();
            } else if (parts.replay.run(step)) {
                parts.after_grid();
            } else if (!parts.run(step, popup)) {
                FAIL("unknown step " << op);
            }
            parts.wire();
            parts.collect();
            const Json& state = step.at("state");
            expected.take(state);
            bool same = true;
            const bool python_batch = state.contains("reference") &&
                                      state.at("reference").is_object() &&
                                      state.at("reference").contains("gen");
            const bool model_batch = parts.reference->generation() != gen_before;
            if (python_batch) {
                parts.gen_of[state.at("reference").at("gen").get<std::uint64_t>()] =
                    parts.reference->generation();
            }
            if (python_batch != model_batch) {
                UNSCOPED_INFO("a new reference batch: Python " << python_batch << ", model "
                                                               << model_batch);
                same = false;
            }
            same &= same_part("detail", expected.parts["detail"], parts.detail_state());
            Json want_reference = expected.parts["reference"];
            Json got_reference = parts.reference_state();
            want_reference.erase("gen");
            got_reference.erase("gen");
            same &= same_part("reference", want_reference, got_reference);
            same &= same_part("image", expected.parts["image"], parts.image_state());
            same &= same_part("grid_detail", expected.grid_detail,
                              optional_json(parts.grid().detail_key()));
            same &= same_part("pending", expected.pending, Json(parts.pending));
            // The reads asked for in this step: Details' last, the strip's
            // last set, and none when Python asked for none.
            const Json got_detail = parts.detail_read ? read_json(*parts.detail_read) : Json();
            const Json want_detail =
                state.contains("detail_reads") ? state.at("detail_reads").back() : Json();
            same &= same_part("detail_reads", want_detail, got_detail);
            Json want_ref = Json::array();
            if (state.contains("ref_reads")) {
                const Json& all = state.at("ref_reads");
                const auto last = all.back()[0].get<std::uint64_t>();
                for (const Json& r : all) {
                    if (r[0].get<std::uint64_t>() != last) continue;
                    Json read = r;
                    read[0] = parts.model_gen(last);
                    want_ref.push_back(read);
                }
            }
            Json got_ref = Json::array();
            for (const ReferenceRead& r : parts.ref_reads) got_ref.push_back(read_json(r));
            same &= same_part("ref_reads", want_ref, got_ref);
            same &= same_part("image_events",
                              state.contains("image_events") ? state.at("image_events")
                                                             : Json::array(),
                              parts.image_events);
            if (op == "description") {
                same &= same_part("popup", step.at("popup"), *popup);
                if (!step.at("popup").is_null()) ++popups;
            }
            if (!same) FAIL("the first difference: stopped here");
            ++steps;
        }
        ++sessions;
    }
    CHECK(sessions >= 40);
    CHECK(steps > 3000);
    CHECK(popups > 30);
}

TEST_CASE("The picture point and the near marks fit the picture in its widget",
          "[review_parts]") {
    const Json& cases = fixture().at("cases");
    for (const Json& c : cases.at("picture_point")) {
        const int pw = c[0].get<int>(), ph = c[1].get<int>();
        const int ww = c[2].get<int>(), wh = c[3].get<int>();
        const auto geometry = detail_geometry(pw, ph, ww, wh);
        if (c[6].is_null()) {
            // A widget of no width or height: no room for the picture.
            CHECK_FALSE(geometry);
        } else {
            REQUIRE(geometry);
            CHECK(Json::array({geometry->left, geometry->top, geometry->scale}) == c[6]);
        }
        const auto point = detail_picture_point(pw, ph, ww, wh, c[4].get<double>(),
                                                c[5].get<double>());
        CHECK(pair_json(point) == c[7]);
    }
    for (const Json& c : cases.at("marks")) {
        CHECK(detail_mark_on_picture(c[0].get<int>(), c[1].get<int>(), c[2].get<int>(),
                                     c[3].get<int>(), c[4].get<double>(),
                                     c[5].get<double>()) == c[6].get<bool>());
    }
    CHECK(cases.at("no_picture").get<bool>());
    CHECK(!ReviewDetail().picture_point(5, 5, 100, 100));
    CHECK(!ReviewDetail().geometry(100, 100));
}

TEST_CASE("The reference tiles share the strip's width", "[review_parts]") {
    for (const Json& c : fixture().at("cases").at("tile_px")) {
        const ReviewReference strip(c[2].get<int>());
        CHECK(strip.tile_px(c[0].get<int>(), c[1].get<int>()) == c[3].get<int>());
    }
}

TEST_CASE("The description popup is cut to the screen and placed beside the cursor",
          "[review_parts]") {
    const Json& cases = fixture().at("cases");
    const int heading_px = fixture().at("constants").at("heading_px").get<int>();
    for (const Json& c : cases.at("fit")) {
        const std::string text = c[0].get<std::string>();
        CHECK(review_description_fit(text, c[1].get<int>(),
                                     c[2].get<bool>() ? std::optional<int>(heading_px)
                                                      : std::nullopt,
                                     fake_height) == c[3].get<std::string>());
    }
    for (const Json& c : cases.at("place")) {
        const auto at = review_description_place(
            {c[0].get<int>(), c[1].get<int>()}, {c[2].get<int>(), c[3].get<int>()},
            {c[4].get<int>(), c[5].get<int>(), c[6].get<int>(), c[7].get<int>()});
        CHECK(at[0] == c[8].get<int>());
        CHECK(at[1] == c[9].get<int>());
    }
}

TEST_CASE("Details' words for chips of every kind", "[review_parts]") {
    // Chips made by the oracle, every field the words read set some way -
    // among them an earlier note naming its source file, which no file or
    // import gives a chip today.
    size_t sourced = 0;
    size_t crowded = 0;
    for (const Json& c : fixture().at("cases").at("info")) {
        const Json& j = c.at("chip");
        Chip chip;
        chip.key = j.at("key").get<ChipKey>();
        chip.image_path = j.at("image_path").get<std::string>();
        chip.image_name = j.at("image_name").get<std::string>();
        chip.group = j.at("group").get<std::string>();
        chip.pixel_x = j.at("x").get<double>();
        chip.pixel_y = j.at("y").get<double>();
        chip.predicted = j.at("predicted").get<std::string>();
        chip.score = j.at("score").get<double>();
        chip.rescaled = j.at("rescaled").get<bool>();
        if (!j.at("verdict").is_null()) chip.verdict = j.at("verdict").get<std::string>();
        chip.as_new = j.at("as_new").get<bool>();
        chip.source_x = chip.anchor_x = j.at("source")[0].get<double>();
        chip.source_y = chip.anchor_y = j.at("source")[1].get<double>();
        chip.description = j.at("description").get<std::string>();
        if (!j.at("earlier").is_null()) chip.earlier = verdict_of(j.at("earlier"));
        chip.label_gone = j.at("label_gone").get<bool>();
        for (const Json& n : j.at("near")) {
            chip.near.push_back({n[0].get<LabelId>(), n[1].get<std::string>(),
                                 n[2].get<double>(), n[3].get<double>(), n[4].get<double>()});
        }
        INFO("chip " << chip.key);
        ReviewDetail detail;
        detail.show_chip(chip, nullptr, nullptr);
        CHECK(detail.info_text() == c.at("info").get<std::string>());
        CHECK(Json::array({detail.description_text(), detail.description_shown()}) ==
              c.at("description"));
        CHECK(Json::array({detail.as_new_shown(), detail.as_new_checked()}) == c.at("as_new"));
        if (chip.reviewed_before() && !chip.earlier->source.empty()) ++sourced;
        if (chip.near.size() > 4) ++crowded;
    }
    CHECK(sourced > 20);
    CHECK(crowded > 20);
}

TEST_CASE("A chip's frame and its box on the whole image", "[review_parts]") {
    const Json& cases = fixture().at("cases");
    for (const Json& c : cases.at("frame_of")) {
        Chip chip;
        chip.pixel_x = c[0].get<double>();
        chip.pixel_y = c[1].get<double>();
        chip.image_width = c[2].get<int>();
        chip.image_height = c[3].get<int>();
        const auto frame = review_frame_of(chip, c[4].get<int>());
        CHECK(Json(std::vector<int>(frame.begin(), frame.end())) == c[5]);
    }
    for (const Json& c : cases.at("image_place")) {
        Chip chip;
        chip.image_width = c[0].get<int>();
        chip.image_height = c[1].get<int>();
        chip.pixel_x = c[5].get<double>();
        chip.pixel_y = c[6].get<double>();
        const ImageBoxPlace at = review_image_place(
            chip, c[7].get<int>(), {c[2].get<int>(), c[3].get<int>(), c[4].get<double>()});
        CHECK(Json(std::vector<double>(at.box.begin(), at.box.end())) == c[8]);
        CHECK(Json(std::vector<double>(at.mark.begin(), at.mark.end())) == c[9]);
    }
}

TEST_CASE("Python's line breaks and escapes for the description", "[review_parts]") {
    using V = std::vector<std::string>;
    CHECK(python_splitlines("") == V{});
    CHECK(python_splitlines("\n") == V{""});
    CHECK(python_splitlines("a\nb\n") == V{"a", "b"});
    CHECK(python_splitlines("a\r\n\r\nb") == V{"a", "", "b"});
    CHECK(python_splitlines("a\rb\x0b" "c\x0c" "d\x1c" "e") == V{"a", "b", "c", "d", "e"});
    CHECK(python_splitlines("x\xc2\x85y\xe2\x80\xa8z\xe2\x80\xa9w") == V{"x", "y", "z", "w"});
    CHECK(python_splitlines("\xe2\x80\xa7 no break") == V{"\xe2\x80\xa7 no break"});
    CHECK(html_escape_text("a <b> & \"c\"") == "a &lt;b&gt; &amp; \"c\"");
}

namespace {

Json colour4(DetailColour c) { return Json::array({c.r, c.g, c.b, c.a}); }
Json colour4(Colour c, int alpha = 255) { return Json::array({c.r, c.g, c.b, alpha}); }

}  // namespace

TEST_CASE("The parts' numbers and words are the Python modules'", "[review_parts]") {
    const Json& py = fixture().at("python");
    const Json& d = py.at("detail");
    CHECK(d.at("default_context") == kDetailDefaultContext);
    CHECK(d.at("description_lines") == kDetailDescriptionLines);
    CHECK(d.at("nothing") == kDetailNothing);
    CHECK(d.at("could_not_read") == kDetailCouldNotRead);
    CHECK(d.at("mark_ring_px") == kDetailMarkRingPx);
    CHECK(d.at("mark_gap_px") == kDetailMarkGapPx);
    CHECK(d.at("mark_px") == kDetailMarkPx);
    CHECK(d.at("near_ring_px") == kDetailNearRingPx);
    CHECK(d.at("box") == colour4(kDetailBoxColour));
    CHECK(d.at("mark") == colour4(kDetailMarkColour));
    CHECK(d.at("near") == colour4(kDetailNearColour));
    CHECK(d.at("moved") == colour4(kDetailMovedColour));
    const Json& r = py.at("reference");
    CHECK(r.at("max_shown") == kReferenceMaxShown);
    CHECK(r.at("default_columns") == kReferenceDefaultColumns);
    CHECK(r.at("max_columns") == kReferenceMaxColumns);
    CHECK(r.at("spacing") == kReferenceSpacing);
    CHECK(r.at("none_yet") == kReferenceNoneYet);
    const Json& i = py.at("image");
    CHECK(i.at("max_side") == kImageMaxSide);
    CHECK(i.at("overview_side") == raster::kOverviewSide);
    CHECK(i.at("kept") == kImageKept);
    CHECK(i.at("zoom_step") == kImageZoomStep);
    CHECK(i.at("min_zoom") == kImageMinZoom);
    CHECK(i.at("max_zoom") == kImageMaxZoom);
    CHECK(i.at("mark_gap_px") == kImageMarkGapPx);
    CHECK(i.at("mark_px") == kImageMarkPx);
    CHECK(i.at("box") == colour4(kImageBoxColour));
    CHECK(i.at("mark") == colour4(kImageMarkColour));
    CHECK(i.at("moved") == colour4(kImageMovedColour));
    CHECK(i.at("halo") == colour4(kImageHaloColour, 200));
    const Json& p = py.at("popup");
    CHECK(p.at("rest_ms") == kDescriptionRestMs);
    CHECK(p.at("wrap_px") == kDescriptionWrapPx);
    CHECK(p.at("offset_px") == kDescriptionOffsetPx);
    CHECK(p.at("screen_share") == kDescriptionScreenShare);
    CHECK(p.at("ellipsis") == "\xe2\x80\xa6");
}

TEST_CASE("Details lets go of what the last chip left", "[review_parts]") {
    // Python 3.0.0: the near marks stayed on a picture that failed to
    // read; clear() left the "as a new label" tick and the moved mark.
    Chip chip;
    chip.key = 1;
    chip.image_path = "C:/review/a.tif";
    chip.image_name = "a.tif";
    chip.pixel_x = 120.0;
    chip.pixel_y = 100.0;
    chip.source_x = chip.anchor_x = 100.0;
    chip.source_y = chip.anchor_y = 100.0;
    chip.as_new = true;
    chip.near = {Near{5, "rock", 110.0, 100.0, 10.0}};
    ReviewDetail detail;
    detail.show_chip(chip, nullptr, nullptr);
    detail.set_picture(chip, {96, 96}, {52.0, 52.0}, {68, 68, 64, 64});
    REQUIRE(detail.marks().size() == 1);
    CHECK(detail.moved());
    CHECK(detail.as_new_checked());
    detail.picture_failed();
    CHECK(detail.marks().empty());
    detail.set_picture(chip, {96, 96}, {52.0, 52.0}, {68, 68, 64, 64});
    detail.clear();
    CHECK_FALSE(detail.as_new_checked());
    CHECK_FALSE(detail.moved());
    CHECK(detail.marks().empty());
}

TEST_CASE("Details' words are escaped wherever a file or a person gave them",
          "[review_parts]") {
    Chip chip;
    chip.key = 2;
    chip.image_path = "C:/review/a.tif";
    chip.image_name = "a<b>&c.tif";
    chip.predicted = "v<i>";
    chip.score = 0.9;
    chip.pixel_x = chip.source_x = chip.anchor_x = 100.0;
    chip.pixel_y = chip.source_y = chip.anchor_y = 100.0;
    Verdict earlier;
    earlier.became = "x&y";
    earlier.by = "<Ann>";
    earlier.source = "r<1>.json";
    chip.earlier = earlier;
    chip.near = {Near{5, "r<o>ck", 110.0, 100.0, 10.0}};
    ReviewSuggestion suggestion;
    suggestion.class_name = "s<1>";
    suggestion.confidence = 0.75;
    suggestion.probabilities = {{"s<1>", 0.75}, {"t&u", 0.25}};
    ReviewDetail detail;
    detail.show_chip(chip, nullptr, &suggestion);
    const std::string text = detail.info_text();
    CHECK(text.find("suggested: s&lt;1&gt; 0.75") != std::string::npos);
    CHECK(text.find("t&amp;u") != std::string::npos);
    CHECK(text.find("<b>a&lt;b&gt;&amp;c.tif</b>") != std::string::npos);
    CHECK(text.find("model: v&lt;i&gt; 0.90") != std::string::npos);
    CHECK(text.find("earlier: x&amp;y by &lt;Ann&gt; (r&lt;1&gt;.json)") != std::string::npos);
    CHECK(text.find("r&lt;o&gt;ck at (110, 100)") != std::string::npos);
}
