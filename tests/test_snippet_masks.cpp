// The Snippet Editor's Masks section against the Python app's own
// MaskEditor, MaskSection and MaskPaintCanvas
// (tests/oracle/make_snippet_masks_fixtures.py): every action of the
// scripted and random sessions repeated on view::SnippetMasks, and after
// each the events (masks stored, names, a message) and the state - each
// layer's runs, the list and the mask in hand, the texts, Add Mask's and
// Delete's tooltips, the preview, the polygon, the brush, the tolerance,
// overlap and the canvas's flags. Then what the model adds for drawing,
// which Python leaves to its painter.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/json.h"
#include "core/masks.h"
#include "core/settings.h"
#include "fixture_values.h"
#include "view/single_view.h"
#include "view/snippet_masks.h"

using namespace geolabeller;
using namespace geolabeller::view;
using namespace geolabeller::testing;

namespace {

const Json& masks_fixture() {
    static const Json fixture = json_file(std::string(GEOLABELLER_FIXTURES) +
                                          "/snippet_masks/sessions.json");
    return fixture;
}

// The raw values of a window as the script wrote them: the file's own
// numbers, little-endian, band after band.
RawWindow raw_of(const Json& value) {
    const std::string bytes = from_hex(value.at("hex").get<std::string>());
    const std::string dtype = value.at("dtype").get<std::string>();
    RawWindow raw;
    raw.width = value.at("width").get<int>();
    raw.height = value.at("height").get<int>();
    const int bands = value.at("bands").get<int>();
    const size_t count = static_cast<size_t>(raw.width) * raw.height;
    const auto at = [&](size_t index) -> double {
        const char* p = bytes.data();
        if (dtype == "uint8") return static_cast<unsigned char>(p[index]);
        if (dtype == "uint16") {
            std::uint16_t v = 0;
            std::memcpy(&v, p + index * 2, 2);
            return v;
        }
        if (dtype == "float32") {
            float v = 0;
            std::memcpy(&v, p + index * 4, 4);
            return v;
        }
        FAIL("a dtype the test does not read: " << dtype);
        return 0.0;
    };
    for (int band = 0; band < bands; ++band) {
        std::vector<double> values(count);
        for (size_t i = 0; i < count; ++i) values[i] = at(band * count + i);
        raw.bands.push_back(std::move(values));
    }
    return raw;
}

raster::RgbImage picture_of(const Json& value) {
    raster::RgbImage out;
    out.width = value.at("width").get<int>();
    out.height = value.at("height").get<int>();
    const std::string bytes = from_hex(value.at("hex").get<std::string>());
    out.rgb.assign(bytes.begin(), bytes.end());
    return out;
}

std::optional<raster::Window> window_of(const Json& value) {
    if (value.is_null()) return std::nullopt;
    return raster::Window{value[0].get<int>(), value[1].get<int>(),
                          value[2].get<int>(), value[3].get<int>()};
}

Json window_json(const raster::Window& w) {
    return Json::array({w.x, w.y, w.width, w.height});
}

MaskButton button_of(const Json& value) {
    if (value.is_null()) return MaskButton::None;
    const std::string name = value.get<std::string>();
    return name == "L" ? MaskButton::Left
           : name == "R" ? MaskButton::Right
                         : MaskButton::Middle;
}

struct Key {
    SnippetKey key = SnippetKey::Other;
    char character = 0;
};

Key key_of(const std::string& name) {
    if (name == "Enter" || name == "KeypadEnter") return {SnippetKey::Enter};
    if (name == "Backspace") return {SnippetKey::Backspace};
    if (name == "Escape") return {SnippetKey::Escape};
    if (name == "[") return {SnippetKey::LeftBracket};
    if (name == "]") return {SnippetKey::RightBracket};
    if (name == "Space") return {SnippetKey::Space};
    if (name == "Delete") return {SnippetKey::Delete};
    return {SnippetKey::Character, name[0]};
}

std::string runs_of(const Bitmap& bitmap) { return rle_text(encode_rle(bitmap)); }

Json optional_text(const std::optional<std::string>& text) {
    return text ? Json(*text) : Json();
}

// What the script records of the Python editor, from the model.
Json state_of(const SnippetMasks& m) {
    Json out = Json::object();
    out["current"] = m.current() ? Json(*m.current()) : Json();
    out["window"] = window_json(m.window());
    out["frame"] = m.frame() ? window_json(*m.frame()) : Json();
    Json layers = Json::array();
    for (const MaskRow& row : m.rows()) {
        const Bitmap* layer = m.layer(row.name);
        layers.push_back(Json::array(
            {row.name, row.unreadable || layer == nullptr ? Json() : Json(runs_of(*layer))}));
    }
    out["layers"] = layers;
    out["row"] = m.current_row() ? *m.current_row() : -1;
    out["active"] = optional_text(m.active());
    out["canvas_active"] = optional_text(m.active());
    out["stats"] = m.stats_text();
    out["tidy"] = m.tidy_note();
    out["note"] = m.name_note();
    out["names"] = m.mask_names();
    out["name_text"] = m.mask_name_text();
    out["brush"] = m.brush();
    out["speck_limit"] = m.speck_limit();
    out["tolerance"] = m.tolerance();
    out["overlap"] = m.allow_overlap();
    out["editable"] = m.editable();
    out["tips"] = Json::array({m.add_tip(), m.delete_tip()});
    out["read_only"] = m.read_only();
    out["section"] = m.section_shown();
    out["peek"] = m.peeking();
    out["tool"] = m.tool();
    out["painting"] = m.painting();
    out["wand_down"] = m.wand_down();
    out["panning"] = m.panning();
    out["hover"] = m.hover_cell() ? Json::array({(*m.hover_cell())[0], (*m.hover_cell())[1]})
                                  : Json();
    Json polygon = Json::array();
    for (const PolygonPoint& p : m.polygon()) polygon.push_back(Json::array({p.x, p.y}));
    out["polygon"] = polygon;
    out["cursor"] = m.polygon_cursor()
                        ? Json::array({m.polygon_cursor()->x, m.polygon_cursor()->y})
                        : Json();
    out["polygon_erase"] = m.polygon_erases();
    if (m.preview()) {
        const bool any = std::find(m.preview()->bits.begin(), m.preview()->bits.end(), 1) !=
                         m.preview()->bits.end();
        const auto colour = m.preview_colour();
        out["preview"] = Json::array(
            {runs_of(*m.preview()),
             any ? Json::array({colour[0], colour[1], colour[2], colour[3]}) : Json()});
    } else {
        out["preview"] = Json();
    }
    return out;
}

// One session of the script's, repeated.
struct Replay {
    const Json& session;
    SnippetMasks masks;
    std::map<LabelId, Json> masks_by_label;
    std::map<LabelId, std::string> paths;
    Json events = Json::array();
    std::optional<raster::RgbImage> picture;    // as read, before adjusting
    int brightness = 0;
    int contrast = 0;

    explicit Replay(const Json& s) : session(s) {
        for (const Json& entry : session.at("entries")) {
            const auto id = entry.at("id").get<LabelId>();
            masks_by_label[id] = entry.at("masks");
            paths[id] = entry.at("path").get<std::string>();
        }
        masks.on_masks_changed = [this](LabelId id, const Json& list) {
            events.push_back(Json::array({"masks", id, list}));
            masks_by_label[id] = list;
        };
        masks.on_mask_names_changed = [this](const std::vector<std::string>& names) {
            events.push_back(Json::array({"names", names}));
        };
        masks.on_message = [this](const std::string& title, const std::string& text) {
            events.push_back(Json::array({"message", title, text}));
        };
        Settings settings;
        const Json& given = session.at("settings");
        if (given.contains(kOverlapKey)) {
            settings.set_flag(kOverlapKey, given.at(kOverlapKey).get<bool>());
        }
        if (given.contains(kWandToleranceKey)) {
            settings.set_number(kWandToleranceKey, given.at(kWandToleranceKey).get<double>());
        }
        masks.restore_settings(settings);
    }

    void show(const Json& action) {
        const Json& fixture = masks_fixture();
        masks.finish_stroke();
        if (action.at("id").is_null()) {
            picture.reset();
            masks.show(nullptr);
            return;
        }
        MaskSnippet snippet;
        snippet.label_id = action.at("id").get<LabelId>();
        snippet.image_path = paths.at(snippet.label_id);
        snippet.masks = masks_by_label.at(snippet.label_id);
        snippet.window = *window_of(action.at("window"));
        snippet.frame = window_of(action.at("frame"));
        snippet.readable = action.at("readable").get<bool>();
        if (!action.at("dims").is_null()) {
            snippet.image_size = std::array<int, 2>{action.at("dims")[0].get<int>(),
                                                    action.at("dims")[1].get<int>()};
        }
        if (!action.at("raw").is_null()) {
            const Json& raw = fixture.at("raw").at(action.at("raw").get<std::string>());
            snippet.raw = raw_of(raw);
            if (!raw.at("nodata").is_null()) snippet.nodata = raw.at("nodata").get<double>();
        }
        picture.reset();
        if (!action.at("display").is_null()) {
            picture = picture_of(
                fixture.at("display").at(action.at("display").get<std::string>()));
            snippet.shown = apply_display_adjust(*picture, brightness, contrast);
        }
        masks.show(&snippet);
    }

    void run(const Json& action) {
        const std::string what = action.at("do").get<std::string>();
        const auto pointer = [&action] {
            const double scale = action.at("scale").get<double>();
            MaskPointer p;
            p.x = action.at("x").get<int>() / scale;
            p.y = action.at("y").get<int>() / scale;
            p.scale = scale;
            p.button = button_of(action.at("button"));
            p.shift = action.at("shift").get<bool>();
            return p;
        };
        if (what == "show") {
            show(action);
        } else if (what == "masks") {
            masks_by_label[action.at("id").get<LabelId>()] = action.at("masks");
        } else if (what == "adjust") {
            const int b = action.at("b").get<int>();
            const int c = action.at("c").get<int>();
            if (b != brightness || c != contrast) {
                brightness = b;
                contrast = c;
                if (picture) masks.set_shown_pixels(apply_display_adjust(*picture, b, c));
            }
        } else if (what == "reset_adjust") {
            brightness = contrast = 0;
            if (picture) masks.set_shown_pixels(*picture);
        } else if (what == "press") {
            masks.press(pointer());
        } else if (what == "double") {
            masks.double_click(pointer());
        } else if (what == "move") {
            masks.move(pointer());
        } else if (what == "release") {
            masks.release(pointer());
        } else if (what == "leave") {
            masks.left();
        } else if (what == "key") {
            const Key key = key_of(action.at("key").get<std::string>());
            const bool used = masks.key_pressed(key.key, key.character);
            events.push_back(Json::array({"key", used}));
        } else if (what == "key_up") {
            const Key key = key_of(action.at("key").get<std::string>());
            masks.key_released(key.key, key.character);
        } else if (what == "unpeek") {
            masks.set_peek(false);
        } else if (what == "add") {
            masks.add_mask();
        } else if (what == "delete") {
            masks.delete_mask();
        } else if (what == "fill") {
            masks.fill_enclosed();
        } else if (what == "grow") {
            masks.grow();
        } else if (what == "shrink") {
            masks.shrink();
        } else if (what == "specks") {
            masks.remove_specks();
        } else if (what == "pick") {
            masks.pick_mask(action.at("row").get<int>());
        } else if (what == "names") {
            masks.set_mask_names(action.at("names").get<std::vector<std::string>>());
        } else if (what == "type") {
            masks.set_mask_name_text(action.at("text").get<std::string>());
        } else if (what == "choose") {
            masks.choose_mask_name(action.at("name").get<std::string>());
        } else if (what == "overlap") {
            masks.set_allow_overlap(action.at("on").get<bool>());
        } else if (what == "brush") {
            masks.set_brush(action.at("px").get<int>());
        } else if (what == "tolerance") {
            masks.set_tolerance(action.at("value").get<int>());
        } else if (what == "tool") {
            masks.set_tool(action.at("tool").get<std::string>());
        } else if (what == "section") {
            masks.set_section_shown(action.at("on").get<bool>());
        } else {
            FAIL("an action the test does not know: " << what);
        }
    }
};

// The fields of ``expected`` that ``actual`` does not match, written out.
std::string differences(const Json& actual, const Json& expected) {
    std::string out;
    for (const auto& [key, value] : expected.items()) {
        if (!actual.contains(key) || actual.at(key) != value) {
            out += "\n  " + key + ": got " +
                   (actual.contains(key) ? actual.at(key).dump() : "nothing") +
                   ", Python " + value.dump();
        }
    }
    return out;
}

}  // namespace

TEST_CASE("The Masks section does what the Python app's does, step by step",
          "[snippet_masks]") {
    const Json& sessions = masks_fixture().at("sessions");
    REQUIRE(sessions.size() >= 10);
    for (const Json& session : sessions) {
        Replay replay(session);
        Json expected = Json::object();
        size_t index = 0;
        for (const Json& step : session.at("steps")) {
            INFO("session " << session.at("name").get<std::string>() << ", step "
                            << index << ": " << step.at("do").dump());
            ++index;
            replay.events = Json::array();
            for (const Json& action : step.at("do")) replay.run(action);
            CHECK(replay.events == step.at("events"));
            for (const auto& [key, value] : step.at("state").items()) expected[key] = value;
            const std::string differ = differences(state_of(replay.masks), expected);
            CHECK(differ == "");
        }
        // Allow Overlap and the tolerance, left for the next session.
        Settings saved;
        replay.masks.save_settings(saved);
        INFO("session " << session.at("name").get<std::string>());
        CHECK(saved.flag(kOverlapKey, !session.at("saved").at("overlap").get<bool>()) ==
              session.at("saved").at("overlap").get<bool>());
        CHECK(saved.number(kWandToleranceKey, -1) ==
              session.at("saved").at("tolerance").get<double>());
    }
}

TEST_CASE("The brush outline is the Python app's, at every size", "[snippet_masks]") {
    const Json& footprints = masks_fixture().at("footprints");
    for (int brush = kBrushMinPx; brush <= kBrushMaxPx; ++brush) {
        INFO("brush " << brush);
        Json edges = Json::array();
        for (const auto& [x1, y1, x2, y2] : SnippetMasks::footprint_edges(brush)) {
            edges.push_back(Json::array({x1, y1, x2, y2}));
        }
        CHECK(edges == footprints.at(std::to_string(brush)));
    }
}

namespace {

// A plain snippet of ``width`` by ``height``, every pixel grey 60, a
// 10x6 block of 200 at (4, 4), readable and of known size.
MaskSnippet plain_snippet(LabelId id, int width, int height, Json masks = Json::array()) {
    MaskSnippet s;
    s.label_id = id;
    s.image_path = "C:/imagery/plain.tif";
    s.masks = std::move(masks);
    s.window = raster::Window{0, 0, width, height};
    s.image_size = std::array<int, 2>{width, height};
    RawWindow raw;
    raw.width = width;
    raw.height = height;
    raw.bands.assign(1, std::vector<double>(static_cast<size_t>(width) * height, 60.0));
    raster::RgbImage picture;
    picture.width = width;
    picture.height = height;
    picture.rgb.assign(static_cast<size_t>(width) * height * 3, 60);
    for (int y = 4; y < 10; ++y) {
        for (int x = 4; x < 14; ++x) {
            raw.bands[0][static_cast<size_t>(y) * width + x] = 200.0;
            for (int c = 0; c < 3; ++c) {
                picture.rgb[(static_cast<size_t>(y) * width + x) * 3 + c] = 200;
            }
        }
    }
    s.raw = std::move(raw);
    s.shown = std::move(picture);
    return s;
}

MaskPointer at(double x, double y, MaskButton button = MaskButton::Left) {
    MaskPointer p;
    p.x = x + 0.5;
    p.y = y + 0.5;
    p.scale = 4.0;
    p.button = button;
    return p;
}

size_t count(const Bitmap& bitmap) {
    return static_cast<size_t>(std::count(bitmap.bits.begin(), bitmap.bits.end(), 1));
}

}  // namespace

TEST_CASE("The overlay draws the masks in their colours, the one in hand brighter",
          "[snippet_masks]") {
    SnippetMasks m;
    CHECK(m.overlay_rgba().empty());            // no snippet
    const MaskSnippet snippet = plain_snippet(1, 20, 12);
    m.show(&snippet);
    m.set_mask_names({"hull", "shadow"});
    m.add_mask();
    m.set_brush(1);
    m.press(at(1, 1));
    m.release(at(1, 1));
    m.choose_mask_name("shadow");
    m.add_mask();
    m.press(at(3, 1));
    m.release(at(3, 1));
    REQUIRE(m.active() == std::optional<std::string>("shadow"));
    std::uint64_t revision = m.revision();
    std::vector<std::uint8_t> rgba = m.overlay_rgba();
    REQUIRE(rgba.size() == 20u * 12u * 4u);
    const auto pixel = [&rgba](int x, int y) {
        const size_t i = (static_cast<size_t>(y) * 20 + x) * 4;
        return std::array<int, 4>{rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]};
    };
    CHECK(pixel(1, 1) == std::array<int, 4>{230, 25, 75, kOtherMaskAlpha});
    CHECK(pixel(3, 1) == std::array<int, 4>{60, 180, 75, kActiveMaskAlpha});
    CHECK(pixel(5, 5) == std::array<int, 4>{0, 0, 0, 0});
    // H held, or the section off: nothing drawn, and the change counted.
    m.set_peek(true);
    CHECK(m.revision() != revision);
    rgba = m.overlay_rgba();
    CHECK(pixel(3, 1) == std::array<int, 4>{0, 0, 0, 0});
    m.set_peek(false);
    m.set_section_shown(false);
    rgba = m.overlay_rgba();
    CHECK(pixel(3, 1) == std::array<int, 4>{0, 0, 0, 0});
    m.set_section_shown(true);
    // The wand's preview, over the masks, in the colour of the mask in hand.
    m.set_tool(kMaskToolWand);
    revision = m.revision();
    m.press(at(6, 6));
    CHECK(m.revision() != revision);
    REQUIRE(m.preview());
    CHECK(count(*m.preview()) == 60u);
    rgba = m.overlay_rgba();
    CHECK(pixel(6, 6) == std::array<int, 4>{60, 180, 75, kPreviewAlpha});
    // Two layers over one pixel: the later drawn over the earlier.
    m.release(at(6, 6));
    m.set_allow_overlap(true);
    m.pick_mask(0);
    m.press(at(6, 6));
    rgba = m.overlay_rgba();
    const std::array<int, 4> both = pixel(6, 6);
    CHECK(both[3] > kPreviewAlpha);
    m.release(at(6, 6));
}

TEST_CASE("The polygon is filled in the mask's colour, or dark for a cut",
          "[snippet_masks]") {
    SnippetMasks m;
    const MaskSnippet snippet = plain_snippet(1, 20, 12);
    m.show(&snippet);
    m.set_mask_names({"hull", "deck"});
    m.add_mask();
    m.choose_mask_name("deck");
    m.add_mask();
    m.set_tool(kMaskToolPolygon);
    m.press(at(2, 2));
    CHECK(m.polygon_fill() == std::array<std::uint8_t, 4>{60, 180, 75, 80});
    m.polygon_key(SnippetKey::Escape);
    m.press(at(2, 2, MaskButton::Right));
    CHECK(m.polygon_erases());
    CHECK(m.polygon_fill() == std::array<std::uint8_t, 4>{0, 0, 0, 140});
}

TEST_CASE("The brush outline follows the pointer with the brush in hand",
          "[snippet_masks]") {
    SnippetMasks m;
    const MaskSnippet snippet = plain_snippet(1, 20, 12);
    m.show(&snippet);
    m.set_brush(3);
    m.move(at(5, 6));
    CHECK(m.brush_outline().empty());           // no mask in hand
    m.set_mask_names({"hull"});
    m.add_mask();
    const std::vector<MaskSegment> outline = m.brush_outline();
    const auto edges = SnippetMasks::footprint_edges(3);
    REQUIRE(outline.size() == edges.size());
    for (size_t i = 0; i < edges.size(); ++i) {
        CHECK(outline[i] == MaskSegment{5.0 + edges[i][0], 6.0 + edges[i][1],
                                        5.0 + edges[i][2], 6.0 + edges[i][3]});
    }
    // Still drawn under H and on an image that cannot be read; not with
    // another tool, the section off, while panning or off the canvas.
    m.set_peek(true);
    CHECK_FALSE(m.brush_outline().empty());
    m.set_peek(false);
    m.set_tool(kMaskToolWand);
    CHECK(m.brush_outline().empty());
    m.set_tool(kMaskToolPaint);
    m.set_section_shown(false);
    CHECK(m.brush_outline().empty());
    m.set_section_shown(true);
    MaskPointer pan = at(5, 6, MaskButton::Middle);
    m.press(pan);
    CHECK(m.panning());
    CHECK(m.brush_outline().empty());
    m.release(pan);
    CHECK_FALSE(m.brush_outline().empty());
    m.left();
    CHECK(m.brush_outline().empty());
    // One stamp paints exactly the outlined pixels.
    m.press(at(10, 6));
    m.release(at(10, 6));
    CHECK(count(*m.layer("hull")) == static_cast<size_t>(m.speck_limit()));
}

TEST_CASE("Add Mask with the name of a mask that will not decode puts it in hand",
          "[snippet_masks]") {
    // As Python does since 3.0.0 (the script's session of masks that will
    // not decode does it too); until then it added a second entry of that
    // name, stored the unreadable one twice, and failed on the next Delete.
    Json broken = Json::object({{"name", "hull"}, {"x0", 0}, {"y0", 0},
                                {"width", 20}, {"height", 12}, {"rle", "1,x"},
                                {"zz", Json::object({{"b", 1}, {"a", 2}})}});
    SnippetMasks m;
    std::vector<Json> stored;
    m.on_masks_changed = [&stored](LabelId, const Json& list) { stored.push_back(list); };
    const MaskSnippet snippet = plain_snippet(1, 20, 12, Json::array({broken}));
    m.set_mask_names({"deck", "hull"});
    m.show(&snippet);
    m.add_mask();                               // "deck"
    REQUIRE(m.order() == std::vector<std::string>{"hull", "deck"});
    m.choose_mask_name("hull");
    CHECK(m.active() == std::optional<std::string>("deck"));     // not pickable
    m.add_mask();
    CHECK(m.order() == std::vector<std::string>{"hull", "deck"});
    CHECK(m.active() == std::optional<std::string>("hull"));
    CHECK(m.current_row() == std::optional<int>(0));
    REQUIRE(stored.size() == 1u);
    // Kept as stored, its keys sorted all the way down as the Python
    // app's signal hands them on.
    CHECK(stored.back()[0].dump() ==
          R"({"height":12,"name":"hull","rle":"1,x","width":20,"x0":0,"y0":0,)"
          R"("zz":{"a":2,"b":1}})");
    // It cannot be painted, and it stays as stored.
    m.press(at(2, 2));
    m.release(at(2, 2));
    CHECK(stored.size() == 1u);
}

TEST_CASE("Add Mask puts up the new mask's readout", "[snippet_masks]") {
    // Until 3.0.0 the last mask's numbers stayed under the list.
    SnippetMasks m;
    const MaskSnippet snippet = plain_snippet(1, 20, 12);
    m.show(&snippet);
    m.set_mask_names({"hull", "deck"});
    m.add_mask();
    m.set_brush(3);
    m.press(at(6, 6));
    m.release(at(6, 6));
    CHECK(m.stats_text().rfind("'hull': ", 0) == 0);
    m.choose_mask_name("deck");
    m.add_mask();
    CHECK(m.stats_text() ==
          "Paint some pixels to compare the object's raw values with the background.");
}

TEST_CASE("Add Mask's and Delete's tooltips follow the snippet", "[snippet_masks]") {
    const std::string add = "Add a mask with the name above and start painting it.";
    const std::string read_only = SnippetMasks::read_only_tip();
    SnippetMasks m;
    MaskSnippet unreadable = plain_snippet(1, 20, 12);
    unreadable.readable = false;
    const MaskSnippet readable = plain_snippet(2, 20, 12);
    for (int round = 0; round < 2; ++round) {
        m.show(&unreadable);
        CHECK(m.add_tip() == read_only);
        CHECK(m.delete_tip() == read_only);
        m.show(&readable);
        CHECK(m.add_tip() == add);
        CHECK(m.delete_tip() == std::string());
    }
}

TEST_CASE("Another tool ends a brush stroke and gives up a wand press", "[snippet_masks]") {
    SnippetMasks m;
    std::vector<Json> stored;
    m.on_masks_changed = [&stored](LabelId, const Json& list) { stored.push_back(list); };
    const MaskSnippet snippet = plain_snippet(1, 20, 12);
    m.show(&snippet);
    m.set_mask_names({"hull"});
    m.add_mask();
    const size_t before = stored.size();
    m.set_brush(1);
    m.press(at(1, 1));
    m.move(at(3, 1));
    m.set_tool(kMaskToolPaint);                 // the same tool: it goes on
    CHECK(m.painting());
    m.move(at(5, 1));
    CHECK(stored.size() == before);
    // An Orientation line taken up mid-stroke: the stroke ends there, kept
    // and stored, and the drag goes on painting nothing.
    m.set_tool("orient");
    CHECK_FALSE(m.painting());
    CHECK(stored.size() == before + 1);
    CHECK(count(*m.layer("hull")) == 5u);
    m.move(at(9, 1));
    m.release(at(9, 1));
    m.set_tool(kMaskToolPaint);
    m.move(at(12, 1));
    CHECK(count(*m.layer("hull")) == 5u);
    CHECK(stored.size() == before + 1);
    // A patch the Wand found goes with its press.
    m.set_tool(kMaskToolWand);
    m.press(at(6, 6));
    REQUIRE(m.wand_pending());
    m.set_tool(kMaskToolPaint);
    CHECK_FALSE(m.wand_pending());
    CHECK_FALSE(m.wand_down());
    CHECK_FALSE(m.preview());
}

TEST_CASE("The raw values of a read window are handed over band by band",
          "[snippet_masks]") {
    raster::RawWindow raw;
    raw.frame = raster::Window{5, 6, 3, 2};
    raw.bands = 2;
    raw.values = {1, 2, 3, 4, 5, 6, 10, 20, 30, 40, 50, 60};
    const RawWindow out = raw_window_of(raw);
    CHECK(out.width == 3);
    CHECK(out.height == 2);
    REQUIRE(out.bands.size() == 2u);
    CHECK(out.bands[0] == std::vector<double>{1, 2, 3, 4, 5, 6});
    CHECK(out.bands[1] == std::vector<double>{10, 20, 30, 40, 50, 60});
}

TEST_CASE("A remembered tolerance is kept within a byte", "[snippet_masks]") {
    for (const auto& [given, kept] :
         std::vector<std::pair<double, int>>{{300.0, 255}, {-4.0, 0}, {37.9, 37}}) {
        Settings settings;
        settings.set_number(kWandToleranceKey, given);
        SnippetMasks m;
        m.restore_settings(settings);
        CHECK(m.tolerance() == kept);
    }
    Settings none;
    SnippetMasks m;
    m.restore_settings(none);
    CHECK(m.tolerance() == kToleranceDefault);
    CHECK_FALSE(m.allow_overlap());
}
