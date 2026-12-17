// The session: every rule of the map window, driven without a window -
// images, labelling, the gestures that wait for a click, undo, the cycles
// and their stops, Waterfall, waypoints, the project file.

#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "core/canonical_path.h"
#include "core/geo.h"
#include "core/identity.h"
#include "core/paths.h"
#include "core/platform.h"
#include "core/project_io.h"
#include "core/settings.h"
#include "view/session.h"

#include "scratch.h"

using namespace geolabeller;
using namespace geolabeller::view;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;

namespace {

constexpr double kStep = 0.0001;        // degrees a pixel
constexpr int kSide = 1000;             // pixels a side

// A session over image files that exist only as headers.
struct Bench {
    Settings settings;
    std::map<std::string, FileHeader> files;
    Session session;

    Bench()
        : session(settings,
                  [this](const std::string& path) -> std::optional<FileHeader> {
                      const auto found = files.find(path);
                      if (found == files.end()) return std::nullopt;
                      return found->second;
                  }) {
        session.camera().resize(800, 600);
        session.tick(100.0);
    }

    static std::string path_of(const std::string& name,
                               const std::string& group) {
        return canonical_path("C:/imagery/" +
                              (group.empty() ? std::string() : group + "/") +
                              name + ".tif");
    }

    // An image in latitude and longitude, its top-left corner at (west,
    // north), a tenth of a degree a side.
    LayerId add(const std::string& name, const std::string& group, double west,
                double north, bool visible = true) {
        FileHeader header;
        header.width = kSide;
        header.height = kSide;
        header.affine = {kStep, 0.0, west, 0.0, -kStep, north};
        header.crs.epsg = 4326;
        const std::string path = path_of(name, group);
        files[path] = header;
        session.add_images({path}, group, visible);
        return session.scene().id_of(path);
    }

    LayerId add_plain(const std::string& name, const std::string& group,
                      bool visible = true) {
        FileHeader header;
        header.width = 640;
        header.height = 480;
        const std::string path = path_of(name, group);
        files[path] = header;
        session.add_images({path}, group, visible);
        return session.scene().id_of(path);
    }

    const Layer& layer(LayerId id) { return *session.scene().get(id); }
    const ImageEntry& image(LayerId id) {
        return *session.project().image(layer(id).path);
    }

    // Where a stored pixel of a layer is in the view.
    Point screen_of(LayerId id, double px, double py) {
        const auto world = layer(id).to_world(px, py);
        REQUIRE(world.has_value());
        return session.camera().to_screen(world->x, world->y);
    }
    Point screen_of_label(LabelId id) {
        const Marker* marker = session.marker_of(id);
        REQUIRE(marker != nullptr);
        return session.camera().to_screen(marker->at.x, marker->at.y);
    }

    void click_at(const Point& at, int button = MouseButtons::kLeft,
                  Modifiers mods = {}) {
        session.mouse_move(at.x, at.y, mods);
        session.mouse_press(button, at.x, at.y, mods);
        session.mouse_release(button, at.x, at.y, mods);
        session.end_turn();
    }
    void click(LayerId id, double px, double py) {
        click_at(screen_of(id, px, py));
    }
    void drag(const Point& from, const Point& to,
              int button = MouseButtons::kLeft, Modifiers mods = {}) {
        session.mouse_move(from.x, from.y, mods);
        session.mouse_press(button, from.x, from.y, mods);
        session.mouse_move((from.x + to.x) / 2, (from.y + to.y) / 2, mods);
        session.mouse_move(to.x, to.y, mods);
        session.mouse_release(button, to.x, to.y, mods);
        session.end_turn();
    }

    // A label placed on a layer by a click in Label mode; its id. A click
    // lands on the topmost image shown at the place, so for the click this
    // layer alone is shown; what was on and off is put back after.
    LabelId label(LayerId id, double px, double py) {
        const Mode was = session.mode();
        if (!is_labelling(was)) session.set_mode(Mode::Label);
        std::vector<LayerId> others;
        for (const LayerId other : session.scene().order()) {
            if (other != id && layer(other).visible) others.push_back(other);
        }
        const bool hidden = !layer(id).visible;
        session.set_layers_visible(others, false);
        if (hidden) session.set_layer_visible(id, true);
        session.zoom_to_layer(id);
        const LabelId next = session.project().next_id;
        click(id, px, py);
        const auto placed = session.project().find_label(next);
        REQUIRE(placed);
        REQUIRE(placed.image->path == layer(id).path);
        if (hidden) session.set_layer_visible(id, false);
        session.set_layers_visible(others, true);
        if (session.mode() != was) session.set_mode(was);
        return next;
    }

    void select_group(const std::string& group) {
        TreeNode* node = session.tree().ensure_group(group);
        REQUIRE(node != nullptr);
        session.tree().select_only(node);
    }

    std::string object_of(LabelId id) {
        return session.project().find_label(id).label->object_id;
    }
};

std::filesystem::path scratch_dir(const char* name) {
    const std::filesystem::path dir =
        testing::scratch_root() / name;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

}  // namespace

TEST_CASE("An image added is on the map, in the tree and in the project",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    REQUIRE(a != kNoLayer);
    const Layer& layer = b.layer(a);
    REQUIRE(layer.placeable);
    REQUIRE(layer.visible);
    REQUIRE(b.session.tree().node_of(a) != nullptr);
    const ImageEntry& image = b.image(a);
    REQUIRE(image.georeferenced());
    REQUIRE(image.crs_epsg == 4326);
    REQUIRE(image.original_width == kSide);
    REQUIRE(image.name == "a");
    REQUIRE(b.session.has_unsaved_changes());
    // The view goes to an image added shown.
    REQUIRE(b.session.camera().bounds().contains(layer.bounds));

    // The same file again is passed over, and said.
    b.session.add_images({layer.path}, "", true);
    REQUIRE(b.session.scene().size() == 1);
    REQUIRE(b.session.status() == "Skipped 1 already loaded image(s)");

    // A file that is no image is reported, not added.
    std::vector<std::string> errors;
    REQUIRE(b.session.add_images({"C:/imagery/none.tif"}, "", true, &errors) ==
            0);
    REQUIRE(errors.size() == 1);
    REQUIRE(b.session.scene().size() == 1);
}

TEST_CASE("A picture without georeferencing goes among the plain pictures",
          "[session]") {
    Bench b;
    const LayerId p = b.add_plain("scan", "");
    const Layer& layer = b.layer(p);
    REQUIRE_FALSE(layer.placeable);
    REQUIRE(in_pixel_zone(layer.bounds.west));
    REQUIRE(b.session.tree().under_nongeo(b.session.tree().node_of(p)));

    b.session.set_classes({"vessel"});
    b.session.set_mode(Mode::Label);
    b.click(p, 100.0, 50.0);
    REQUIRE(b.image(p).labels.size() == 1);
    const Label& label = b.image(p).labels.front();
    REQUIRE(label.pixel_x == Approx(100.0).margin(1e-6));
    REQUIRE(label.pixel_y == Approx(50.0).margin(1e-6));
    // No ground: the placeholder the Python app stores.
    REQUIRE(label.lon == 0.0);
    REQUIRE(label.lat == 0.0);
    REQUIRE(b.session.status() ==
            "Added label: vessel at pixel (100.0, 50.0) on scan");

    // Its labels are seen only while it is.
    REQUIRE(b.session.markers().size() == 1);
    b.session.set_layer_visible(p, false);
    REQUIRE(b.session.markers().empty());
}

TEST_CASE("A click in Label mode places a label where it lands", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    b.session.set_user("  ryan ");
    b.session.set_classes({"vessel", "buoy"});
    REQUIRE(b.session.current_class() == "vessel");
    b.session.set_mode(Mode::Label);

    b.click(a, 250.5, 700.25);
    REQUIRE(b.session.project().label_count() == 1);
    const Label& label = b.image(a).labels.front();
    REQUIRE(label.class_name == "vessel");
    REQUIRE(label.pixel_x == Approx(250.5).margin(1e-4));
    REQUIRE(label.pixel_y == Approx(700.25).margin(1e-4));
    REQUIRE(*label.lon == Approx(10.0 + 250.5 * kStep).margin(1e-8));
    REQUIRE(*label.lat == Approx(50.0 - 700.25 * kStep).margin(1e-8));
    REQUIRE(label.attribution["created"]["by"] == "ryan");
    REQUIRE_THAT(b.session.status(), StartsWith("Added label: vessel at ("));
    REQUIRE_THAT(b.session.status(), ContainsSubstring(") on a"));

    const auto& markers = b.session.markers();
    REQUIRE(markers.size() == 1);
    REQUIRE(markers.front().id == label.id);
    REQUIRE(markers.front().caption == "vessel");
    REQUIRE(markers.front().tooltip == "Labelled by ryan");
    REQUIRE(markers.front().colour == Colour{255, 50, 50});
    REQUIRE(b.session.label_at(b.screen_of(a, 250.5, 700.25).x,
                               b.screen_of(a, 250.5, 700.25).y) == label.id);

    // One step back and forward.
    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().label_count() == 0);
    REQUIRE(b.session.status() == "Undid: Place label");
    REQUIRE(b.session.markers().empty());
    REQUIRE(b.session.redo());
    REQUIRE(b.session.project().label_count() == 1);
    REQUIRE(b.session.status() == "Redid: Place label");

    // The class by its key, a description preset by its own.
    b.session.set_descriptions({"spring", "anchored"});
    REQUIRE(b.session.choose_class_number(2));
    REQUIRE(b.session.choose_description(2));
    REQUIRE(b.session.notice_text() == "Description: anchored");
    b.click(a, 400.0, 400.0);
    const Label& second = b.image(a).labels.back();
    REQUIRE(second.class_name == "buoy");
    REQUIRE(second.description == "anchored");
    // The same preset again switches itself off.
    REQUIRE(b.session.choose_description(2));
    REQUIRE(b.session.description_index() == 0);
    REQUIRE_FALSE(b.session.choose_description(7));
    REQUIRE_FALSE(b.session.choose_class_number(9));
}

TEST_CASE("A click that is on no image places nothing", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    b.session.set_mode(Mode::Label);
    // No class yet.
    b.click(a, 100.0, 100.0);
    REQUIRE(b.session.project().label_count() == 0);

    b.session.set_classes({"vessel"});
    // Off the image: a little way outside its corner.
    const Point corner = b.screen_of(a, 0.0, 0.0);
    b.click_at({corner.x - 20.0, corner.y - 20.0});
    REQUIRE(b.session.project().label_count() == 0);

    // In Pan mode a click is no label either.
    b.session.set_mode(Mode::Pan);
    b.click(a, 100.0, 100.0);
    REQUIRE(b.session.project().label_count() == 0);
}

TEST_CASE("Link with: the next label clicked joins the first", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    b.session.set_mode(Mode::Label);
    const LabelId one = b.label(a, 200.0, 200.0);
    const LabelId two = b.label(a, 600.0, 600.0);
    REQUIRE(b.object_of(one) != b.object_of(two));

    b.session.begin_link(one);
    REQUIRE(b.session.link_pending());
    REQUIRE(b.session.highlighted() == one);
    b.click_at(b.screen_of_label(two));
    REQUIRE_FALSE(b.session.link_pending());
    REQUIRE(b.object_of(one) == b.object_of(two));
    REQUIRE(b.session.status() == "Linked labels (object has 2 labels)");
    // No third label was placed by that click.
    REQUIRE(b.session.project().label_count() == 2);
    for (const Marker& marker : b.session.markers()) {
        REQUIRE(marker.ring.has_value());
    }

    b.session.unlink_label(two);
    REQUIRE(b.object_of(one) != b.object_of(two));
    for (const Marker& marker : b.session.markers()) {
        REQUIRE_FALSE(marker.ring.has_value());
    }
    REQUIRE(b.session.undo());
    REQUIRE(b.object_of(one) == b.object_of(two));

    // A click on nothing ends the link without one; a right click and
    // Escape give it up.
    b.session.unlink_label(two);
    b.session.begin_link(one);
    b.click(a, 900.0, 100.0);
    REQUIRE_FALSE(b.session.link_pending());
    REQUIRE(b.object_of(one) != b.object_of(two));
    REQUIRE(b.session.project().label_count() == 2);
    b.session.begin_link(one);
    REQUIRE(b.session.escape());
    REQUIRE_FALSE(b.session.link_pending());
}

TEST_CASE("Link by Box links everything in the box in one step", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId anchor = b.label(a, 100.0, 100.0);
    const LabelId two = b.label(a, 500.0, 500.0);
    const LabelId three = b.label(a, 600.0, 520.0);
    const LabelId far = b.label(a, 900.0, 900.0);
    b.session.set_mode(Mode::Label);
    b.session.zoom_to_layer(a);
    const size_t steps = b.session.history().size();

    b.session.begin_box_link(anchor);
    REQUIRE(b.session.box_link_pending());
    // A tiny box is a stray click: still armed.
    b.drag(b.screen_of(a, 450.0, 450.0), b.screen_of(a, 452.0, 452.0));
    REQUIRE(b.session.box_link_pending());

    b.drag(b.screen_of(a, 450.0, 450.0), b.screen_of(a, 650.0, 570.0));
    REQUIRE_FALSE(b.session.box_link_pending());
    REQUIRE(b.object_of(two) == b.object_of(anchor));
    REQUIRE(b.object_of(three) == b.object_of(anchor));
    REQUIRE(b.object_of(far) != b.object_of(anchor));
    REQUIRE(b.session.status() == "Box link: 2 labels linked to label #" +
                                      std::to_string(anchor));
    // No label was placed by the drag.
    REQUIRE(b.session.project().label_count() == 4);

    // The whole gesture is one step.
    REQUIRE(b.session.history().size() == steps + 1);
    REQUIRE(b.session.undo());
    REQUIRE(b.object_of(two) != b.object_of(anchor));
    REQUIRE(b.object_of(three) != b.object_of(anchor));

    b.session.begin_box_link(anchor);
    b.click_at(b.screen_of(a, 300.0, 300.0), MouseButtons::kRight);
    REQUIRE_FALSE(b.session.box_link_pending());
    REQUIRE(b.session.status() == "Box link cancelled");
}

TEST_CASE("The link chain links each label clicked to its anchor",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId one = b.label(a, 100.0, 100.0);
    const LabelId two = b.label(a, 500.0, 500.0);
    const LabelId three = b.label(a, 800.0, 300.0);
    b.session.set_mode(Mode::Label);
    b.session.zoom_to_layer(a);

    b.session.set_chain_link(true);
    b.click_at(b.screen_of_label(one));
    REQUIRE(b.session.chain_members().count(one) == 1);
    b.click_at(b.screen_of_label(two));
    // A miss places nothing while the chain is on.
    b.click(a, 950.0, 950.0);
    REQUIRE(b.session.project().label_count() == 3);
    REQUIRE(b.object_of(one) == b.object_of(two));
    REQUIRE(b.session.status() ==
            "Chain link: 2 labels in this chain - N = new chain, Esc = done");

    b.session.chain_new();
    b.click_at(b.screen_of_label(three));
    REQUIRE(b.object_of(three) != b.object_of(one));
    REQUIRE(b.session.escape());
    REQUIRE_FALSE(b.session.chain_link());

    // Leaving the labelling modes ends the chain.
    b.session.set_chain_link(true);
    b.session.set_mode(Mode::Pan);
    REQUIRE_FALSE(b.session.chain_link());
}

TEST_CASE("Move: on its own image at once, onto another after a question",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    const LayerId c = b.add("c", "", 10.2, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId id = b.label(a, 200.0, 200.0);
    b.session.set_mode(Mode::Label);
    b.session.zoom_to_world(b.layer(a).bounds.united(b.layer(c).bounds));

    b.session.begin_move(id);
    REQUIRE(b.session.move_pending());
    b.click(a, 300.0, 350.0);
    REQUIRE_FALSE(b.session.move_pending());
    REQUIRE_FALSE(b.session.take_move_question().has_value());
    {
        const auto found = b.session.project().find_label(id);
        REQUIRE(found.label->pixel_x == Approx(300.0).margin(1e-3));
        REQUIRE(found.label->pixel_y == Approx(350.0).margin(1e-3));
        REQUIRE(*found.label->lon == Approx(10.0 + 300.0 * kStep).margin(1e-7));
    }
    REQUIRE(b.session.status() == "Moved label #" + std::to_string(id));
    REQUIRE(b.session.project().label_count() == 1);

    // A click on no image leaves the move waiting.
    b.session.begin_move(id);
    const Point corner = b.screen_of(a, 0.0, 0.0);
    b.click_at({corner.x - 15.0, corner.y - 15.0});
    REQUIRE(b.session.move_pending());

    // Onto another image: asked first, and nothing moved until answered.
    b.click(c, 100.0, 120.0);
    REQUIRE_FALSE(b.session.move_pending());
    auto question = b.session.take_move_question();
    REQUIRE(question.has_value());
    REQUIRE(question->other_image);
    REQUIRE_THAT(question->question, ContainsSubstring("is on a."));
    REQUIRE_THAT(question->question, ContainsSubstring("Move it to c?"));
    REQUIRE(b.image(a).labels.size() == 1);
    REQUIRE_FALSE(b.session.take_move_question().has_value());

    b.session.apply_move(*question, false);
    REQUIRE(b.image(a).labels.empty());
    REQUIRE(b.image(c).labels.size() == 1);
    REQUIRE(b.image(c).labels.front().pixel_x == Approx(100.0).margin(1e-3));
    REQUIRE(b.session.status() == "Moved label #" + std::to_string(id) + " to c");
    // "Warn me" unticked in the question: the next goes at once.
    REQUIRE_FALSE(b.session.warn_before_cross_image_move());
    b.session.begin_move(id);
    b.click(a, 500.0, 500.0);
    REQUIRE_FALSE(b.session.take_move_question().has_value());
    REQUIRE(b.image(a).labels.size() == 1);

    // One undo step each.
    REQUIRE(b.session.undo());
    REQUIRE(b.image(c).labels.size() == 1);

    b.session.begin_move(id);
    REQUIRE(b.session.escape());
    REQUIRE(b.session.status() == "Move cancelled");
}

TEST_CASE("A right click asks for a menu; a right drag pans", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId id = b.label(a, 500.0, 500.0);
    b.session.set_mode(Mode::Label);
    b.session.zoom_to_layer(a);

    b.click_at(b.screen_of_label(id), MouseButtons::kRight);
    auto menu = b.session.take_menu();
    REQUIRE(menu.has_value());
    REQUIRE(menu->kind == MenuRequest::Kind::Label);
    REQUIRE(menu->label == id);
    REQUIRE(menu->layer == a);
    REQUIRE_FALSE(b.session.take_menu().has_value());

    // Away from any label the map's own menu, with the image under it.
    b.click_at(b.screen_of(a, 100.0, 100.0), MouseButtons::kRight);
    menu = b.session.take_menu();
    REQUIRE(menu.has_value());
    REQUIRE(menu->kind == MenuRequest::Kind::Map);
    REQUIRE(menu->layer == a);
    REQUIRE_FALSE(menu->in_pixel_zone);

    // A drag pans and asks for nothing.
    const Point before = b.session.camera().centre();
    b.drag({400.0, 300.0}, {460.0, 330.0}, MouseButtons::kRight);
    REQUIRE_FALSE(b.session.take_menu().has_value());
    REQUIRE(b.session.camera().centre().x < before.x);
    REQUIRE(b.session.camera().centre().y > before.y);

    // Pan mode: the left button drags the map.
    b.session.set_mode(Mode::Pan);
    const Point then = b.session.camera().centre();
    b.drag({400.0, 300.0}, {300.0, 300.0});
    REQUIRE(b.session.camera().centre().x > then.x);
    REQUIRE(b.session.project().label_count() == 1);

    // The wheel zooms about the pointer.
    const double scale = b.session.camera().scale();
    b.session.wheel(400.0, 300.0, 1.0);
    REQUIRE(b.session.camera().scale() < scale);
}

TEST_CASE("The ruler measures on the ground from any mode", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    b.session.set_mode(Mode::Label);
    const Point from = b.screen_of(a, 100.0, 500.0);
    const Point to = b.screen_of(a, 900.0, 500.0);
    Modifiers shift;
    shift.shift = true;
    b.drag(from, to, MouseButtons::kLeft, shift);
    // Shift+drag placed no label.
    REQUIRE(b.session.project().label_count() == 0);
    const Overlay& overlay = b.session.overlay();
    REQUIRE(overlay.ruler);
    const double expected = geodesic_distance(50.0 - 500 * kStep,
                                              10.0 + 100 * kStep,
                                              50.0 - 500 * kStep,
                                              10.0 + 900 * kStep);
    REQUIRE(expected > 1000.0);
    char text[64];
    std::snprintf(text, sizeof text, "%.3f km", expected / 1000.0);
    REQUIRE(overlay.ruler_text == text);
    REQUIRE(b.session.status() == std::string("Distance: ") + text);
    REQUIRE(b.session.escape());
    REQUIRE_FALSE(b.session.overlay().ruler);
    REQUIRE(b.session.status().empty());

    // On a plain picture there is no ground: pixels.
    const LayerId p = b.add_plain("scan", "");
    b.session.set_mode(Mode::Ruler);
    b.session.zoom_to_layer(p);
    b.drag(b.screen_of(p, 100.0, 100.0), b.screen_of(p, 400.0, 500.0));
    REQUIRE(b.session.overlay().ruler_text == "500.0 px");
}

TEST_CASE("Cycle steps through a group and keeps its place", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0, false);
    const LayerId m = b.add("m", "g", 10.2, 50.0, false);
    const LayerId z = b.add("z", "g", 10.4, 50.0, false);
    b.select_group("g");

    b.session.set_mode(Mode::Cycle);
    REQUIRE(b.session.cycle_position() == std::make_pair(1, 3));
    // From the bottom of the group in the tree.
    REQUIRE(b.session.cycle_shown() == z);
    REQUIRE(b.layer(z).visible);
    REQUIRE_FALSE(b.layer(a).visible);
    REQUIRE(b.session.active_image() == z);
    REQUIRE(b.session.group_label() == "Group: g");
    REQUIRE(b.session.status() ==
            "Cycle mode: Layer 1/3 - Space=next, Ctrl+Space=prev");
    REQUIRE(b.session.camera().bounds().contains(b.layer(z).bounds));
    // The neighbour is read ahead.
    REQUIRE(b.session.warm_layers() == std::vector<LayerId>{m});

    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == m);
    // An image the cycle switched on goes off as it steps on.
    REQUIRE_FALSE(b.layer(z).visible);
    REQUIRE(b.session.status() ==
            "Cycle mode: Layer 2/3 - Space=next, Ctrl+Space=prev");

    // The mode's key mid-run is a stray key.
    b.session.set_mode(Mode::Cycle);
    REQUIRE(b.session.cycle_position() == std::make_pair(2, 3));

    // A detour through another mode comes back to the same image.
    b.session.set_mode(Mode::Pan);
    REQUIRE(b.session.status().empty());
    REQUIRE_FALSE(b.session.cycle_position().has_value());
    REQUIRE(b.session.active_image() == kNoLayer);
    b.session.set_mode(Mode::Cycle);
    REQUIRE(b.session.cycle_shown() == m);
    REQUIRE(b.session.status() ==
            "Cycle resumed: Layer 2/3 - Space=next, Ctrl+Space=prev");

    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == a);
    b.session.cycle_next();
    // At the end it stays, and says so.
    REQUIRE(b.session.cycle_shown() == a);
    REQUIRE(b.session.notice_text() == "End of group \xE2\x80\x94 3 of 3");
    REQUIRE(b.session.status() ==
            "End of group: Layer 3/3 - Ctrl+Space=prev, C=start again");
    b.session.cycle_prev();
    REQUIRE(b.session.cycle_shown() == m);
    b.session.cycle_prev();
    b.session.cycle_prev();
    REQUIRE(b.session.cycle_shown() == z);
    REQUIRE(b.session.notice_text() == "Start of group \xE2\x80\x94 1 of 3");

    // At the end, the key starts the group over.
    b.session.cycle_next();
    b.session.cycle_next();
    b.session.cycle_next();
    b.session.set_mode(Mode::Cycle);
    REQUIRE(b.session.cycle_position() == std::make_pair(1, 3));
    REQUIRE(b.session.cycle_shown() == z);

    // An image the user had on is theirs to keep: the cycle hides only
    // what it switched on itself.
    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == m);
    REQUIRE_FALSE(b.layer(z).visible);
    b.session.set_mode(Mode::Pan);
    b.session.set_layer_visible(a, true);
    b.session.set_mode(Mode::Cycle);
    REQUIRE(b.session.cycle_shown() == m);
    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == a);
    REQUIRE_FALSE(b.layer(m).visible);
    b.session.cycle_prev();
    REQUIRE(b.session.cycle_shown() == m);
    REQUIRE(b.layer(a).visible);
}

TEST_CASE("A cycle without a group, or with nothing to show, says why",
          "[session]") {
    Bench b;
    b.add("a", "g", 10.0, 50.0, false);
    b.add("m", "g", 10.2, 50.0, false);
    b.session.tree().clear_selection();
    b.session.set_mode(Mode::Cycle);
    REQUIRE(b.session.status() == "No layers in selected group");
    b.session.cycle_next();
    REQUIRE(b.session.status() == "No layers to cycle through");
    b.session.set_mode(Mode::ViewCycle);
    REQUIRE_THAT(b.session.status(), StartsWith("View Cycle needs a group"));
    b.session.set_mode(Mode::LabeledCycle);
    REQUIRE_THAT(b.session.status(), StartsWith("Labeled Cycle needs a group"));
    b.select_group("g");
    b.session.set_mode(Mode::Pan);
    b.session.set_mode(Mode::LabeledCycle);
    REQUIRE(b.session.status() == "No labeled images in 'g' yet");
}

TEST_CASE("Labeled Cycle and View Cycle take their part of the group",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0, false);
    const LayerId m = b.add("m", "g", 10.2, 50.0, false);
    const LayerId z = b.add("z", "g", 30.0, 50.0, false);
    b.session.set_classes({"vessel"});
    b.label(m, 500.0, 500.0);
    b.select_group("g");

    b.session.set_mode(Mode::LabeledCycle);
    REQUIRE(b.session.cycle_position() == std::make_pair(1, 1));
    REQUIRE(b.session.cycle_shown() == m);
    REQUIRE(b.session.group_label() == "Labeled Cycle: g - 1 of 3 labeled");
    REQUIRE(b.session.status() ==
            "Labeled Cycle: Layer 1/1 - Space=next, Ctrl+Space=prev");

    // View Cycle: the images of the group the view touches, hidden or not.
    b.session.set_mode(Mode::Pan);
    b.session.zoom_to_world(b.layer(a).bounds.united(b.layer(m).bounds));
    b.session.set_mode(Mode::ViewCycle);
    REQUIRE(b.session.cycle_position() == std::make_pair(1, 2));
    REQUIRE(b.session.cycle_shown() == m);
    REQUIRE(b.session.group_label() == "View Cycle: g - 2 of 3 on screen");
    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == a);
    b.session.cycle_next();
    REQUIRE(b.session.notice_text() ==
            "End of view cycle \xE2\x80\x94 2 of 2 on screen");
    // V at the end with the view where it was: the same run again.
    b.session.set_mode(Mode::ViewCycle);
    REQUIRE(b.session.cycle_position() == std::make_pair(1, 2));

    // With the view elsewhere, the images there.
    b.session.set_mode(Mode::Pan);
    b.session.zoom_to_layer(z);
    b.session.set_mode(Mode::ViewCycle);
    REQUIRE(b.session.cycle_position() == std::make_pair(1, 1));
    REQUIRE(b.session.cycle_shown() == z);
}

TEST_CASE("A cycle stops at objects other images labelled", "[session]") {
    Bench b;
    // Three passes over the same ground.
    const LayerId a = b.add("a", "g", 10.0, 50.0, false);
    const LayerId m = b.add("m", "g", 10.0, 50.0, false);
    const LayerId z = b.add("z", "g", 10.0, 50.0, false);
    b.session.set_classes({"vessel", "buoy"});
    const LabelId on_a = b.label(a, 300.0, 400.0);
    const LabelId on_m = b.label(m, 300.0, 400.0);
    b.session.set_layers_visible({a, m, z}, false);
    b.session.link_labels(on_a, on_m);
    b.session.end_turn();
    b.session.choose_class("buoy");
    b.select_group("g");

    // Off until switched on: the whole image is framed.
    b.session.set_mode(Mode::Cycle);
    REQUIRE(b.session.status() ==
            "Cycle mode: Layer 1/3 - Space=next, Ctrl+Space=prev");
    REQUIRE(b.session.current_class() == "buoy");

    // Mid-run the image shown takes the switch at once.
    b.session.set_stops_enabled(true);
    REQUIRE(b.session.cycle_shown() == z);
    REQUIRE(b.session.status() ==
            "Cycle mode: Layer 1/3 - object 1/1: vessel, labelled on 2 other "
            "images - Space=next, Ctrl+Space=prev");
    // Zoomed to the object: 192 of the image's pixels across the view's
    // shorter side, the object in the middle.
    const double pixel = b.layer(z).bounds.width() / kSide;
    REQUIRE(b.session.camera().scale() == Approx(192.0 * pixel / 600.0));
    const auto place = b.layer(z).to_world(300.0, 400.0);
    REQUIRE(b.session.camera().centre().x == Approx(place->x).epsilon(1e-9));
    REQUIRE(b.session.camera().centre().y == Approx(place->y).epsilon(1e-9));
    // The Class box takes the object's class at its stop.
    REQUIRE(b.session.current_class() == "vessel");

    // A label placed there joins the object, in a step of its own.
    b.click(z, 300.0, 400.0);
    REQUIRE(b.image(z).labels.size() == 1);
    const LabelId on_z = b.image(z).labels.front().id;
    REQUIRE(b.object_of(on_z) == b.object_of(on_a));
    REQUIRE(b.session.status() ==
            "Added vessel and linked it to the object at this stop, now on 3 "
            "images (Ctrl+Z unlinks it)");
    REQUIRE(b.session.undo());
    REQUIRE(b.image(z).labels.size() == 1);
    REQUIRE(b.object_of(on_z) != b.object_of(on_a));
    REQUIRE(b.session.redo());

    // After the image's objects, the whole image; the box is the user's.
    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == z);
    REQUIRE(b.session.status() ==
            "Cycle mode: Layer 1/3 - the whole image, for anything the stops "
            "missed - Space=next, Ctrl+Space=prev");
    REQUIRE(b.session.current_class() == "buoy");
    REQUIRE(b.session.camera().bounds().contains(b.layer(z).bounds));

    // The object is labelled on the next image: no stop there.
    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == m);
    REQUIRE(b.session.status() ==
            "Cycle mode: Layer 2/3 - Space=next, Ctrl+Space=prev");

    // Back: an image with stops is entered at its whole-image look.
    b.session.unlink_label(on_z);
    b.session.remove_label(on_z);
    b.session.end_turn();
    b.session.cycle_prev();
    REQUIRE(b.session.cycle_shown() == z);
    REQUIRE_THAT(b.session.status(), ContainsSubstring("the whole image"));
    b.session.cycle_prev();
    REQUIRE_THAT(b.session.status(), ContainsSubstring("object 1/1"));

    // A label of another class placed at the stop is not linked.
    b.session.choose_class("buoy");
    b.click(z, 300.0, 400.0);
    REQUIRE(b.session.status() ==
            "Added buoy - not linked: the object at this stop is labelled "
            "vessel");
}

TEST_CASE("Object Cycle steps through the images one object is on",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0, false);
    const LayerId m = b.add("m", "g", 10.0, 50.0, false);
    const LayerId z = b.add("z", "h", 10.0, 50.0, false);
    b.session.set_classes({"vessel"});
    const LabelId on_a = b.label(a, 300.0, 400.0);
    const LabelId on_m = b.label(m, 310.0, 405.0);
    const LabelId alone = b.label(z, 700.0, 700.0);
    b.session.set_layers_visible({a, m, z}, false);

    b.session.start_object_cycle(alone);
    REQUIRE(b.session.mode() != Mode::ObjectCycle);
    REQUIRE(b.session.status() ==
            "Object Cycle: this label is not linked to a label on another "
            "image");

    b.session.link_labels(on_a, on_m);
    b.session.set_group_id(on_a, "convoy lead");
    b.session.end_turn();
    b.session.start_object_cycle(on_m);
    REQUIRE(b.session.mode() == Mode::ObjectCycle);
    // It opens on the image of the label it was started from.
    REQUIRE(b.session.cycle_shown() == m);
    REQUIRE(b.session.cycle_position() == std::make_pair(2, 2));
    REQUIRE(b.session.group_label() ==
            "Object Cycle: vessel 'convoy lead' - 2 images");
    b.session.cycle_prev();
    REQUIRE(b.session.cycle_shown() == a);
    REQUIRE(b.session.status() ==
            "Object Cycle: Layer 1/2 - Space=next, Ctrl+Space=prev");

    // With the stops on, an image covering the object without its label
    // joins the run.
    b.session.set_mode(Mode::Pan);
    b.session.set_stops_enabled(true);
    b.session.start_object_cycle(on_a);
    REQUIRE(b.session.cycle_shown() == a);
    REQUIRE(b.session.group_label() ==
            "Object Cycle: vessel 'convoy lead' - 3 images, 1 not labelled "
            "yet");
    b.session.cycle_next();
    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == z);
    REQUIRE_THAT(b.session.status(),
                 ContainsSubstring(" - not labelled on this image yet"));

    // Unlinked under the run, there is nothing left to step through.
    b.session.set_stops_enabled(false);
    b.session.unlink_label(on_m);
    b.session.end_turn();
    b.session.cycle_next();
    REQUIRE(b.session.status() ==
            "Object Cycle: this object is no longer on more than one image");
}

TEST_CASE("Waterfall shows a group's images as stored, one at a time",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0, true);
    const LayerId m = b.add("m", "g", 10.05, 50.0, false);
    const LayerId z = b.add("z", "g", 10.1, 50.0, false);
    b.session.set_classes({"vessel"});
    b.select_group("g");

    b.session.set_mode(Mode::Waterfall);
    REQUIRE(b.session.scene().stacked());
    REQUIRE(b.session.cycle_shown() == z);
    REQUIRE(b.layer(z).visible);
    // The image the user had on is off meanwhile.
    REQUIRE_FALSE(b.layer(a).visible);
    REQUIRE(b.layer(z).as_stored);
    REQUIRE(in_pixel_zone(b.layer(z).bounds.west));
    REQUIRE(b.session.waypoints_hidden());
    REQUIRE(b.session.status() ==
            "Waterfall: Layer 1/3 - Space=next, Ctrl+Space=prev");
    REQUIRE(b.session.camera().bounds().contains(b.layer(z).bounds));

    // A label placed there is where its pixel is on the ground.
    b.click(z, 120.0, 340.0);
    REQUIRE(b.image(z).labels.size() == 1);
    const Label& label = b.image(z).labels.front();
    REQUIRE(label.pixel_x == Approx(120.0).margin(1e-6));
    REQUIRE(label.pixel_y == Approx(340.0).margin(1e-6));
    REQUIRE(*label.lon == Approx(10.1 + 120.0 * kStep).margin(1e-8));
    REQUIRE(*label.lat == Approx(50.0 - 340.0 * kStep).margin(1e-8));

    // It is seen on the other image of the stack that holds its ground.
    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == m);
    REQUIRE_FALSE(b.layer(z).visible);
    int projected = 0;
    for (const Marker& marker : b.session.markers()) {
        if (!marker.projection) continue;
        ++projected;
        REQUIRE(marker.id == label.id);
        REQUIRE(marker.layer == m);
        const double px = (marker.at.x - b.layer(m).bounds.west) /
                          kPixelZoneScale;
        REQUIRE(px == Approx(120.0 + 0.05 / kStep).margin(1e-3));
    }
    REQUIRE(projected == 1);
    // ...and is hit there as the label it is.
    const Point there = b.screen_of(m, 120.0 + 0.05 / kStep, 340.0);
    REQUIRE(b.session.label_at(there.x, there.y) == label.id);

    // Left, the group is on the map again as it was found, the view on
    // the image the run was at.
    b.session.set_mode(Mode::Pan);
    REQUIRE_FALSE(b.session.scene().stacked());
    REQUIRE(b.layer(a).visible);
    REQUIRE_FALSE(b.layer(m).as_stored);
    REQUIRE(b.session.camera().bounds().intersects(b.layer(m).bounds));
    REQUIRE_FALSE(b.session.waypoints_hidden());
    // A cycle started next opens on that image.
    b.session.set_mode(Mode::Cycle);
    REQUIRE(b.session.cycle_shown() == m);
}

TEST_CASE("A label past 180 degrees has a longitude within the world",
          "[session]") {
    // Two files in latitude and longitude written past 180 degrees: a from
    // 179.95 to 180.05, m from 179.97 to 180.07.
    Bench b;
    const LayerId a = b.add("a", "p", 179.95, -16.0, true);
    const LayerId m = b.add("m", "p", 179.97, -16.0, false);
    b.session.set_classes({"vessel"});
    b.select_group("p");

    // On the map, on the far side of the meridian.
    b.session.set_mode(Mode::Label);
    b.click(a, 800.0, 340.0);
    REQUIRE(b.image(a).labels.size() == 1);
    {
        const Label& label = b.image(a).labels.front();
        REQUIRE(label.pixel_x == Approx(800.0).margin(1e-4));
        REQUIRE(label.pixel_y == Approx(340.0).margin(1e-4));
        REQUIRE(*label.lon == Approx(-179.97).margin(1e-7));
        REQUIRE(*label.lat == Approx(-16.034).margin(1e-7));
    }

    // As stored, in Waterfall: the same place by the file's own numbers.
    b.session.set_mode(Mode::Waterfall);
    REQUIRE(b.session.cycle_shown() == m);
    b.click(m, 700.0, 500.0);
    REQUIRE(b.image(m).labels.size() == 1);
    const Label& label = b.image(m).labels.front();
    REQUIRE(label.pixel_x == Approx(700.0).margin(1e-6));
    REQUIRE(*label.lon == Approx(-179.96).margin(1e-7));
    REQUIRE(*label.lat == Approx(-16.05).margin(1e-7));
    // The label of the other image is seen here, where its ground is...
    int projected = 0;
    for (const Marker& marker : b.session.markers()) {
        if (!marker.projection) continue;
        ++projected;
        REQUIRE(marker.layer == m);
        const double px =
            (marker.at.x - b.layer(m).bounds.west) / kPixelZoneScale;
        REQUIRE(px == Approx(600.0).margin(1e-3));
    }
    REQUIRE(projected == 1);
    // ...and this one on the other image.
    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == a);
    projected = 0;
    for (const Marker& marker : b.session.markers()) {
        if (!marker.projection) continue;
        ++projected;
        REQUIRE(marker.id == label.id);
        const double px =
            (marker.at.x - b.layer(a).bounds.west) / kPixelZoneScale;
        REQUIRE(px == Approx(900.0).margin(1e-3));
    }
    REQUIRE(projected == 1);
}

TEST_CASE("Zoom to Layer in Waterfall goes to the image, as Space would",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0, true);
    const LayerId m = b.add("m", "g", 10.05, 50.0, false);
    const LayerId z = b.add("z", "g", 10.1, 50.0, false);
    const LayerId outside = b.add("o", "h", 10.3, 50.0, false);
    b.select_group("g");
    b.session.set_mode(Mode::Waterfall);
    REQUIRE(b.session.cycle_shown() == z);

    // An image of the run: it is the one shown, the others are not, and
    // the view is on it.
    b.session.zoom_to_layer_asked(a, true);
    REQUIRE(b.session.cycle_shown() == a);
    REQUIRE(b.layer(a).visible);
    REQUIRE_FALSE(b.layer(z).visible);
    REQUIRE_FALSE(b.layer(m).visible);
    REQUIRE(b.session.camera().bounds().contains(b.layer(a).bounds));
    REQUIRE(b.session.status() ==
            "Waterfall: Layer 3/3 - Space=next, Ctrl+Space=prev");
    // The same image again changes nothing.
    b.session.zoom_to_layer_asked(a, true);
    REQUIRE(b.session.cycle_shown() == a);

    // An image that is not of the run is not gone to: the run stays.
    b.session.zoom_to_layer_asked(outside);
    REQUIRE(b.session.cycle_shown() == a);
    REQUIRE(b.layer(a).visible);

    // Out of Waterfall it is the plain zoom, the image turned on when
    // the panel asks for that.
    b.session.set_mode(Mode::Pan);
    b.session.zoom_to_layer_asked(outside, true);
    REQUIRE(b.layer(outside).visible);
    REQUIRE(b.session.camera().bounds().contains(b.layer(outside).bounds));
}

TEST_CASE("Waterfall needs a group with no groups under it", "[session]") {
    Bench b;
    b.add("a", "top/one", 10.0, 50.0, false);
    b.add("m", "top/two", 10.2, 50.0, false);
    b.select_group("top");
    b.session.set_mode(Mode::Waterfall);
    REQUIRE(b.session.mode() == Mode::Pan);
    REQUIRE_FALSE(b.session.scene().stacked());
    REQUIRE(b.session.status() ==
            "Waterfall needs a bottom-level group (no sub-groups) - select "
            "one and try again");
}

TEST_CASE("Removing images takes their labels and settles a cycle",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0, false);
    const LayerId m = b.add("m", "g", 10.2, 50.0, false);
    const LayerId z = b.add("z", "g", 10.4, 50.0, false);
    b.session.set_classes({"vessel"});
    b.label(m, 500.0, 500.0);
    b.label(m, 600.0, 500.0);
    const LabelId kept = b.label(a, 100.0, 100.0);
    b.session.set_layers_visible({a, m, z}, false);
    b.select_group("g");
    b.session.set_mode(Mode::Cycle);
    b.session.cycle_next();
    REQUIRE(b.session.cycle_shown() == m);

    TreeNode* node = b.session.tree().node_of(m);
    REQUIRE(b.session.removal_count({node}) == std::make_pair(1, 2));
    const std::string path = b.layer(m).path;
    b.session.remove_nodes({node});
    REQUIRE(b.session.scene().get(m) == nullptr);
    REQUIRE_FALSE(b.session.project().has_image(path));
    REQUIRE(b.session.project().label_count() == 1);
    REQUIRE(b.session.project().find_label(kept));
    // The run goes on with the images that remain.
    REQUIRE(b.session.cycle_position() == std::make_pair(2, 2));
    REQUIRE(b.session.cycle_shown() == a);
    // Not undoable: the labels do not come back.
    while (b.session.history().can_undo()) b.session.undo();
    REQUIRE_FALSE(b.session.project().has_image(path));

    // The whole group gone ends the run.
    b.session.remove_nodes({b.session.tree().ensure_group("g")});
    REQUIRE(b.session.scene().empty());
    REQUIRE(b.session.status() == "Removed 2 images");
    REQUIRE_FALSE(b.session.cycle_position().has_value());
}

TEST_CASE("One marker for each linked object", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0, true);
    const LayerId m = b.add("m", "", 10.0, 50.0, true);
    b.session.set_classes({"vessel"});
    const LabelId on_a = b.label(a, 300.0, 400.0);
    const LabelId on_m = b.label(m, 320.0, 400.0);
    const LabelId alone = b.label(m, 700.0, 700.0);
    b.session.link_labels(on_a, on_m);
    REQUIRE(b.session.markers().size() == 3);

    b.session.set_marker_mode(MarkerMode::One);
    {
        const auto& markers = b.session.markers();
        REQUIRE(markers.size() == 2);
        // The one on the topmost shown layer stands for the object.
        const Marker* object = b.session.marker_of(on_m);
        REQUIRE(object != nullptr);
        REQUIRE(object->views == 2);
        REQUIRE(object->caption == "vessel \xC3\x97" "2");
        REQUIRE(b.session.marker_of(on_a) == nullptr);
        REQUIRE(b.session.marker_of(alone)->views == 0);
    }
    // A label asked for is the one of its object drawn.
    b.session.reveal_label(on_a);
    REQUIRE(b.session.marker_of(on_a) != nullptr);
    REQUIRE(b.session.marker_of(on_m) == nullptr);

    b.session.set_marker_mode(MarkerMode::Dots);
    REQUIRE(b.session.markers().size() == 3);
    REQUIRE(b.session.marker_of(on_m)->dot);
    REQUIRE(b.session.marker_of(on_m)->caption.empty());
    REQUIRE_FALSE(b.session.marker_of(on_a)->dot);
    REQUIRE(b.session.settings().text("view/label_markers") == "dots");
}

TEST_CASE("Class edits: remove with its labels, rename, change one object's",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    b.session.set_classes({"vessel", "buoy", "wreck"});
    const LabelId one = b.label(a, 100.0, 100.0);
    b.session.choose_class("buoy");
    const LabelId two = b.label(a, 300.0, 300.0);
    const LabelId three = b.label(a, 500.0, 500.0);
    b.session.link_labels(two, three);
    b.session.end_turn();
    REQUIRE(b.session.marker_of(two)->colour == Colour{50, 255, 50});

    // The whole object takes the class, a new name becoming a class.
    b.session.set_label_class(two, "tanker");
    REQUIRE(b.session.project().find_label(three).label->class_name == "tanker");
    REQUIRE(b.session.project().classes.back() == "tanker");
    REQUIRE(b.session.status() ==
            "New class 'tanker'. Class changed to tanker on 2 labels of the "
            "object");
    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().find_label(three).label->class_name == "buoy");
    REQUIRE(b.session.project().classes.size() == 3);
    b.session.set_label_class(two, "hard_negative");
    REQUIRE(b.session.project().find_label(two).label->class_name == "buoy");

    REQUIRE(b.session.rename_class("buoy", "marker") == 2);
    REQUIRE(b.session.current_class() == "marker");
    REQUIRE(b.session.status() == "Renamed buoy to marker: 2 labels");
    // A name the project has already merges the two.
    REQUIRE(b.session.rename_class("marker", "vessel") == 2);
    REQUIRE(b.session.project().classes ==
            std::vector<std::string>{"vessel", "wreck"});
    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().find_label(two).label->class_name == "marker");

    REQUIRE(b.session.labels_of_classes({"marker"}) == 2);
    b.session.set_classes({"vessel", "wreck"});
    REQUIRE(b.session.project().label_count() == 1);
    REQUIRE(b.session.project().find_label(one));
    REQUIRE(b.session.current_class() == "vessel");
    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().label_count() == 3);

    b.session.clear_all_labels();
    REQUIRE(b.session.project().label_count() == 0);
    REQUIRE(b.session.markers().empty());
    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().label_count() == 3);
}

TEST_CASE("Descriptions and group names are set through the session",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId one = b.label(a, 100.0, 100.0);
    const LabelId two = b.label(a, 300.0, 300.0);
    b.session.link_labels(one, two);
    b.session.end_turn();

    b.session.set_description(one, "  bow to the north \n");
    REQUIRE(b.session.project().find_label(one).label->description ==
            "bow to the north");
    REQUIRE(b.session.project().find_label(two).label->description.empty());
    REQUIRE(b.session.status() == "Description saved");
    b.session.set_group_id(one, "convoy lead");
    REQUIRE(b.session.project().find_label(two).label->group_id ==
            "convoy lead");
    REQUIRE(b.session.status() == "Group ID set across 2 linked labels");
    REQUIRE(b.session.marker_of(one)->tooltip ==
            "Group: convoy lead\nbow to the north");
    b.session.set_description(one, "");
    REQUIRE(b.session.status() == "Description cleared");

    b.session.toggle_hard_negative(a);
    REQUIRE(b.image(a).hard_negative_source);
    REQUIRE(b.session.undo());
    REQUIRE_FALSE(b.image(a).hard_negative_source);
}

TEST_CASE("Waypoints and Go to Coordinates", "[session]") {
    Bench b;
    b.add("a", "", 10.0, 50.0);
    const std::int64_t id = b.session.add_waypoint(49.95, 10.05, "harbour");
    REQUIRE(b.session.project().waypoints.size() == 1);
    REQUIRE_THAT(b.session.status(), StartsWith("Added waypoint 'harbour' at "));
    const Point place = b.session.place_of(49.95, 10.05);
    const Point at = b.session.camera().to_screen(place.x, place.y);
    REQUIRE(b.session.waypoint_at(at.x, at.y) == id);
    REQUIRE(b.session.waypoint_at(at.x + 60.0, at.y) == 0);

    // A right click on it asks for its own menu.
    b.click_at(at, MouseButtons::kRight);
    const auto menu = b.session.take_menu();
    REQUIRE(menu.has_value());
    REQUIRE(menu->kind == MenuRequest::Kind::Waypoint);
    REQUIRE(menu->waypoint == id);

    b.session.rename_waypoint(id, " quay ");
    REQUIRE(b.session.project().waypoints.front().name == "quay");
    b.session.set_waypoints_shown(false);
    REQUIRE(b.session.waypoint_at(at.x, at.y) == 0);
    b.session.set_waypoints_shown(true);

    b.session.go_to(49.99, 10.01, 500.0);
    REQUIRE(b.session.overlay().crosshair.has_value());
    const Point centre = b.session.camera().centre();
    const Point target = b.session.place_of(49.99, 10.01);
    REQUIRE(centre.x == Approx(target.x).epsilon(1e-9));
    REQUIRE(centre.y == Approx(target.y).epsilon(1e-9));
    // Five hundred metres of ground across the view.
    const double across = b.session.camera().bounds().width() *
                          std::cos(49.99 * 3.14159265358979323846 / 180.0);
    REQUIRE(across == Approx(500.0).epsilon(0.35));
    REQUIRE(b.session.escape());
    REQUIRE_FALSE(b.session.overlay().crosshair.has_value());

    b.session.go_to_waypoint(id);
    REQUIRE_THAT(b.session.status(), StartsWith("Moved to waypoint 'quay' - "));
    b.session.remove_waypoint(id);
    REQUIRE(b.session.project().waypoints.empty());
    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().waypoints.size() == 1);
}

TEST_CASE("Waypoints of another file come in as one undo step", "[session]") {
    Bench b;
    b.add("a", "", 10.0, 50.0);
    b.session.add_waypoint(49.95, 10.05, "harbour");

    // What the file held; the one already here is not asked for again.
    const std::vector<FoundWaypoint> found = {
        {"harbour", 49.95, 10.05}, {"quay", 49.96, 10.06}, {"", 49.97, 10.07}};
    const WaypointImportPlan plan = plan_import(b.session.project(), found);
    REQUIRE(plan.already == 1);
    REQUIRE(plan.fresh.size() == 2);

    REQUIRE(b.session.import_waypoints(plan.fresh, "other.gpx") == 2);
    REQUIRE(b.session.project().waypoints.size() == 3);
    REQUIRE(b.session.status() == "Imported 2 waypoint(s) from other.gpx");
    REQUIRE(b.session.project().waypoints[1].name == "quay");

    // The same file again holds nothing new.
    REQUIRE(plan_import(b.session.project(), found).fresh.empty());
    REQUIRE(b.session.import_waypoints({}, "other.gpx") == 0);

    // One step takes all of them back, and one puts them back.
    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().waypoints.size() == 1);
    REQUIRE(b.session.project().waypoints.front().name == "harbour");
    REQUIRE(b.session.redo());
    REQUIRE(b.session.project().waypoints.size() == 3);
}

TEST_CASE("Ground truth comes in as one undo step, its close pairs decided "
          "after",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId here = b.label(a, 300.0, 300.0);
    b.session.end_turn();
    const std::string path = Bench::path_of("a", "g");

    // Another machine's file: one label on the object labelled here, one
    // somewhere else, and a class this project has not got.
    Project gt;
    gt.classes = {"vessel", "buoy"};
    gt.add_image(path, "a", "g", kSide, kSide);
    gt.add_label("vessel", 305.0, 300.0, std::nullopt, std::nullopt, "a", "g",
                 path);
    gt.add_label("buoy", 700.0, 700.0, std::nullopt, std::nullopt, "a", "g",
                 path);
    const ImportPlan plan =
        plan_import(b.session.project(), gt, b.session.header_reader());
    REQUIRE(plan.new_labels() == 2);

    SECTION("asked: both kept until the answer, which joins the step") {
        DuplicateOptions options;
        options.policy = kAskDuplicates;
        const Session::GroundTruthImported done =
            b.session.import_ground_truth(plan, "gt.json", options);
        REQUIRE(done.outcome.result.labels_added == 2);
        REQUIRE(done.asked.size() == 1);
        REQUIRE(done.asked[0].old_id == here);
        REQUIRE(b.session.project().label_count() == 3);
        b.session.end_turn();

        // The answer comes turns later, from a window.
        std::vector<Overlap> answers = done.asked;
        answers[0].keep = kKeepOld;
        const SettledDuplicates settled =
            b.session.settle_imported(answers, done.step);
        REQUIRE(settled.removed_old.empty());
        REQUIRE(settled.removed_new == std::vector<LabelId>{answers[0].new_id});
        REQUIRE_FALSE(settled.clause.empty());
        REQUIRE(b.session.project().label_count() == 2);
        REQUIRE(b.session.project().find_label(here));
        REQUIRE(b.session.project().classes ==
                std::vector<std::string>{"vessel", "buoy"});
        b.session.end_turn();

        // One step takes the whole import back, and one puts it back.
        REQUIRE(b.session.undo());
        REQUIRE(b.session.project().label_count() == 1);
        REQUIRE(b.session.project().find_label(here));
        REQUIRE(b.session.project().classes ==
                std::vector<std::string>{"vessel"});
        REQUIRE(b.session.redo());
        REQUIRE(b.session.project().label_count() == 2);
        REQUIRE(b.session.project().find_label(here));
        REQUIRE_FALSE(b.session.project().find_label(answers[0].new_id));
        // The step before it is the label placed by hand.
        REQUIRE(b.session.undo());
        REQUIRE(b.session.undo());
        REQUIRE(b.session.project().label_count() == 0);
    }

    SECTION("a standing answer: nothing to ask") {
        DuplicateOptions options;
        options.policy = kKeepNew;
        const Session::GroundTruthImported done =
            b.session.import_ground_truth(plan, "gt.json", options);
        REQUIRE(done.asked.empty());
        REQUIRE(done.outcome.duplicates.removed_old ==
                std::vector<LabelId>{here});
        REQUIRE(b.session.project().label_count() == 2);
        REQUIRE_FALSE(b.session.project().find_label(here));
        b.session.end_turn();
        REQUIRE(b.session.undo());
        REQUIRE(b.session.project().label_count() == 1);
        REQUIRE(b.session.project().find_label(here));
    }
}

TEST_CASE("The readout says where the pointer is", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    const Point over = b.screen_of(a, 500.0, 500.0);
    b.session.mouse_move(over.x, over.y, {});
    const Readout& readout = b.session.readout();
    REQUIRE(readout.valid);
    REQUIRE(readout.layer == a);
    REQUIRE(readout.x == Approx(10.05).margin(1e-6));
    REQUIRE(readout.y == Approx(49.95).margin(1e-6));
    REQUIRE(readout.on_layer->x == Approx(500.0).margin(1e-3));
    REQUIRE(readout.text() ==
            "Lon: 10.050000\xC2\xB0  Lat: 49.950000\xC2\xB0  |  Image: g/a");

    const Point corner = b.screen_of(a, 0.0, 0.0);
    b.session.mouse_move(corner.x - 30.0, corner.y - 30.0, {});
    REQUIRE(b.session.readout().layer == kNoLayer);
    REQUIRE_THAT(b.session.readout().text(),
                 ContainsSubstring("  |  Nearest: g/a"));
    b.session.mouse_leave();
    REQUIRE_FALSE(b.session.readout().valid);
}

TEST_CASE("A group's display settings reach its images", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g/sub", 10.0, 50.0);
    const LayerId other = b.add("m", "h", 10.2, 50.0);
    const int version = b.layer(a).pixels_version;
    const int untouched = b.layer(other).pixels_version;

    DisplaySettings settings;
    settings.mode = DisplaySettings::Mode::Single;
    settings.band = 2;
    b.session.set_group_display("g", settings);
    REQUIRE(b.session.display_of(b.layer(a)).mode ==
            DisplaySettings::Mode::Single);
    // Other bands are other pixels: read again.
    REQUIRE(b.layer(a).pixels_version > version);
    REQUIRE(b.layer(other).pixels_version == untouched);
    REQUIRE(b.session.display_of(b.layer(other)).is_default());

    // Brightness alone is a lookup table: the pixels stay.
    const int now = b.layer(a).pixels_version;
    settings.channels[0].brightness = 20;
    b.session.set_group_display("g", settings);
    REQUIRE(b.layer(a).pixels_version == now);

    b.session.set_group_display("g", std::nullopt);
    REQUIRE(b.session.display_of(b.layer(a)).is_default());
}

TEST_CASE("Settings a group would inherit anyway are not kept as its own",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g/sub", 10.0, 50.0);
    const DisplayByGroup& kept = b.session.project().display_settings;

    // The default, on a group with nothing above it.
    b.session.set_group_display("g", DisplaySettings{});
    REQUIRE(kept.empty());

    DisplaySettings bright;
    bright.channels[0].brightness = 30;
    b.session.set_group_display("g", bright);
    REQUIRE(kept.count("g") == 1);
    // The sub-group given what its group has: still no entry of its own.
    b.session.set_group_display("g/sub", bright);
    REQUIRE(kept.count("g/sub") == 0);
    REQUIRE(b.session.display_of(b.layer(a)) == bright);
    // The default under a group with settings is said outright.
    b.session.set_group_display("g/sub", DisplaySettings{});
    REQUIRE(kept.count("g/sub") == 1);
    REQUIRE(b.session.display_of(b.layer(a)).is_default());
    // Back to the group's: the entry goes again.
    b.session.set_group_display("g/sub", bright);
    REQUIRE(kept.count("g/sub") == 0);

    // A window's Cancel puts back exactly what was there.
    b.session.set_group_display("g/sub", bright, true);
    REQUIRE(kept.count("g/sub") == 1);

    // What is there already is no edit: the window opened and OK pressed
    // leaves the project as saved as it was.
    const std::uint64_t serial = b.session.edit_serial();
    b.session.set_group_display("g", bright);
    b.session.set_group_display("g/sub", bright, true);
    b.session.set_group_display("elsewhere", DisplaySettings{});
    b.session.set_group_display("elsewhere", std::nullopt);
    REQUIRE(b.session.edit_serial() == serial);
    b.session.set_group_display("g/sub", std::nullopt);
    REQUIRE(b.session.edit_serial() != serial);
}

TEST_CASE("Display Settings reads one of the group's images that is there",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g/sub", 10.0, 50.0);
    b.add("m", "g", 10.1, 50.0);
    b.add("z", "h", 10.2, 50.0);
    REQUIRE(b.session.group_reference("g/sub") == b.layer(a).path);
    REQUIRE_FALSE(b.session.group_reference("g").empty());
    REQUIRE(b.session.group_reference("h") != b.session.group_reference("g"));
    // Not a group whose name only begins the same, and not one with nothing.
    REQUIRE(b.session.group_reference("g/su").empty());
    REQUIRE(b.session.group_reference("nowhere").empty());
}

TEST_CASE("A removed group takes its display settings with it", "[session]") {
    Bench b;
    b.add("a", "g/sub", 10.0, 50.0);
    b.add("m", "g", 10.1, 50.0);
    b.add("z", "h", 10.2, 50.0);
    DisplaySettings bright;
    bright.channels[0].brightness = 30;
    DisplaySettings dark;
    dark.channels[0].brightness = -30;
    b.session.set_group_display("g", bright);
    b.session.set_group_display("g/sub", dark);
    b.session.set_group_display("h", dark);
    const DisplayByGroup& kept = b.session.project().display_settings;
    REQUIRE(kept.size() == 3);

    // The sub-group goes: its entry with it, its parent's stays.
    b.session.remove_nodes({b.session.tree().ensure_group("g/sub")});
    REQUIRE(kept.count("g/sub") == 0);
    REQUIRE(kept.count("g") == 1);
    REQUIRE(kept.count("h") == 1);

    // An image removed alone leaves its group's settings be.
    b.session.remove_nodes({b.session.tree().node_of(
        b.session.scene().by_path(b.session.project().images().back()->path)->id)});
    REQUIRE(kept.count("h") == 1);

    b.session.remove_nodes({b.session.tree().ensure_group("g")});
    REQUIRE(kept.count("g") == 0);
    REQUIRE(kept.count("h") == 1);
}

TEST_CASE("Moving an image to another group follows through to the project",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    b.add("m", "h", 10.2, 50.0);
    TreeNode* target = b.session.tree().ensure_group("h");
    b.session.move_node(b.session.tree().node_of(a), target);
    REQUIRE(b.layer(a).group == "h");
    REQUIRE(b.image(a).group == "h");
    b.select_group("h");
    REQUIRE(b.session.tree().layers_in_selected_group().size() == 2);
}

TEST_CASE("A project saved is opened as it was left", "[session]") {
    const std::filesystem::path dir = scratch_dir("session_save");
    const std::filesystem::path file = dir / "survey.geolabel";
    std::string labelled_path;
    {
        Bench b;
        const LayerId a = b.add("a", "g", 10.0, 50.0);
        b.add("m", "g", 10.2, 50.0, false);
        b.session.set_classes({"vessel", "buoy"});
        b.label(a, 250.0, 700.0);
        b.session.add_waypoint(49.95, 10.05, "harbour");
        labelled_path = b.layer(a).path;
        REQUIRE(b.session.title() == "Untitled*");

        std::string error;
        REQUIRE_FALSE(b.session.save(&error));
        REQUIRE(b.session.save_as(file, &error));
        REQUIRE_FALSE(b.session.has_unsaved_changes());
        REQUIRE(b.session.title() == "survey.geolabel");
        REQUIRE(recent_projects(b.settings).front() == to_utf8(file));

        // An edit and its undo leave the project as saved.
        b.label(a, 400.0, 400.0);
        REQUIRE(b.session.title() == "survey.geolabel*");
        REQUIRE(b.session.undo());
        REQUIRE_FALSE(b.session.has_unsaved_changes());
        REQUIRE(b.session.redo());
        REQUIRE(b.session.has_unsaved_changes());
        REQUIRE(b.session.save(&error));
        REQUIRE_FALSE(b.session.has_unsaved_changes());
    }
    Bench b;
    std::string error;
    REQUIRE_FALSE(b.session.open_project(dir / "none.geolabel", &error));
    REQUIRE_FALSE(error.empty());
    REQUIRE(b.session.open_project(file, &error));
    REQUIRE(b.session.project_file() == file);
    REQUIRE_FALSE(b.session.has_unsaved_changes());
    REQUIRE(b.session.scene().size() == 2);
    REQUIRE(b.session.project().label_count() == 2);
    REQUIRE(b.session.project().waypoints.size() == 1);
    REQUIRE(b.session.current_class() == "vessel");
    REQUIRE(b.session.status() == "Opened survey.geolabel: 2 images, 2 labels");
    // The layers come from the records: placed, in the tree, switched off.
    const Layer* layer = b.session.scene().by_path(labelled_path);
    REQUIRE(layer != nullptr);
    REQUIRE(layer->placeable);
    REQUIRE_FALSE(layer->visible);
    REQUIRE(layer->group == "g");
    REQUIRE(b.session.tree().node_of(layer->id) != nullptr);
    // On the map a label is drawn whether its image is shown or not.
    REQUIRE(b.session.markers().size() == 2);
    // The files are not on this machine, and that is found out.
    REQUIRE(b.session.missing_images().size() == 2);
    REQUIRE(layer->missing);
    b.session.reveal_label(b.session.markers().front().id);
    REQUIRE_THAT(b.session.status(), StartsWith("Image not found: "));

    b.session.new_project();
    REQUIRE(b.session.scene().empty());
    REQUIRE(b.session.project().label_count() == 0);
    REQUIRE(b.session.project_file().empty());
    REQUIRE_FALSE(b.session.has_unsaved_changes());
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST_CASE("A project opens on its first image", "[session]") {
    // The Python app's canvas fits the view to the first layer it is
    // given, shown or not, and to no other: a project opens on its first
    // image, not on everything it holds - which, with a plain picture in
    // it, is most of the world.
    const std::filesystem::path dir = scratch_dir("session_first_image");
    const std::filesystem::path file = dir / "survey.geolabel";
    const auto on = [](Bench& b, const Layer& layer) {
        const Camera& camera = b.session.camera();
        const Point centre = layer.bounds.centre();
        REQUIRE(camera.centre().x == Approx(centre.x));
        REQUIRE(camera.centre().y == Approx(centre.y));
        REQUIRE(camera.scale() ==
                Approx(std::max(layer.bounds.width() / camera.width(),
                                layer.bounds.height() / camera.height())));
    };
    std::string first_path;
    {
        Bench b;
        // The first on an empty map, though it comes in switched off.
        const LayerId a = b.add("a", "g", 10.0, 50.0, false);
        on(b, b.layer(a));
        // No other moves the view.
        b.add("m", "g", 30.0, 20.0, false);
        b.add_plain("p", "g", false);
        on(b, b.layer(a));
        first_path = b.layer(a).path;
        std::string error;
        REQUIRE(b.session.save_as(file, &error));
    }
    Bench b;
    std::string error;
    REQUIRE(b.session.open_project(file, &error));
    REQUIRE(b.session.scene().size() == 3);
    const Layer* first = b.session.scene().by_path(first_path);
    REQUIRE(first != nullptr);
    REQUIRE(b.session.scene().order().front() == first->id);
    on(b, *first);

    // A second project, the same: the map was emptied for it.
    b.session.zoom_to_point(20.0, 5.0, 100.0);
    REQUIRE(b.session.open_project(file, &error));
    on(b, *b.session.scene().by_path(first_path));
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST_CASE("A project file saved from elsewhere is noticed before it is "
          "replaced",
          "[session]") {
    const std::filesystem::path dir = scratch_dir("session_changed_on_disk");
    const std::filesystem::path file = dir / "survey.geolabel";
    const std::filesystem::path other = dir / "other.geolabel";
    const auto saved_elsewhere = [&] {
        // Another window's save: the same project with one more class.
        Project theirs = load_project(file);
        theirs.classes.push_back("added elsewhere");
        save_project(theirs, file);
        std::filesystem::last_write_time(
            file,
            std::filesystem::last_write_time(file) + std::chrono::seconds(5));
    };
    std::string error;
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    b.label(a, 250.0, 700.0);

    // Nothing remembered yet: a new project has no file to compare with.
    REQUIRE_FALSE(b.session.changed_on_disk(file));
    REQUIRE(b.session.save_as(file, &error));
    REQUIRE_FALSE(b.session.changed_on_disk(file));

    saved_elsewhere();
    REQUIRE(b.session.changed_on_disk(file));
    // Only the project's own file is asked about.
    REQUIRE_FALSE(b.session.changed_on_disk(other));
    // Replaced: the file is this session's again.
    REQUIRE(b.session.save_as(file, &error));
    REQUIRE_FALSE(b.session.changed_on_disk(file));

    // A file the app wrote itself over the project's (an export, the
    // output of Combine) is not somebody else's save.
    saved_elsewhere();
    b.session.wrote_file(file);
    REQUIRE_FALSE(b.session.changed_on_disk(file));

    // Opened: what was read is what is remembered.
    Bench c;
    REQUIRE(c.session.open_project(file, &error));
    REQUIRE_FALSE(c.session.changed_on_disk(file));
    saved_elsewhere();
    REQUIRE(c.session.changed_on_disk(file));
    // A new project forgets it.
    c.session.new_project();
    REQUIRE_FALSE(c.session.changed_on_disk(file));
}

TEST_CASE("Unsaved work is kept in a recovery copy", "[session]") {
    const std::filesystem::path dir = scratch_dir("session_recovery");
    std::string error;
    {
        Settings settings(dir / "settings.json");
        Session session(settings, {});
        REQUIRE_FALSE(session.autosave());      // nothing to keep yet
        session.set_classes({"vessel"});
        session.add_waypoint(49.95, 10.05, "harbour");
        REQUIRE(session.autosave());
        REQUIRE_FALSE(session.autosave());      // it holds this already
        REQUIRE(session.recovery_waiting().has_value());
    }
    {
        Settings settings(dir / "settings.json");
        Session session(settings, {});
        const auto waiting = session.recovery_waiting();
        REQUIRE(waiting.has_value());
        REQUIRE(session.open_recovery(*waiting, &error));
        REQUIRE(session.project().waypoints.size() == 1);
        REQUIRE(session.project().classes == std::vector<std::string>{"vessel"});
        // Not what is on disk until it is saved.
        REQUIRE(session.has_unsaved_changes());
        REQUIRE(session.save_as(dir / "kept.geolabel", &error));
        REQUIRE_FALSE(session.has_unsaved_changes());
        // Saved, the copy has done its work.
        REQUIRE_FALSE(session.recovery_waiting().has_value());
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST_CASE("A recovery copy that cannot be written is said once", "[session]") {
    const std::filesystem::path dir = scratch_dir("session_no_recovery");
    // A file where the settings folder should be: nothing can be made in it.
    { std::ofstream(dir / "blocked") << "x"; }
    Settings settings(dir / "blocked" / "settings.json");
    Session session(settings, {});
    session.set_classes({"vessel"});
    REQUIRE_FALSE(session.autosave());
    REQUIRE(session.status().find("crash recovery is NOT active") !=
            std::string::npos);
    REQUIRE(session.status().find("Save your project manually") !=
            std::string::npos);
    // The next failure does not say it again over whatever is said since.
    session.add_waypoint(49.95, 10.05, "harbour");
    session.say("something else");
    REQUIRE_FALSE(session.autosave());
    REQUIRE(session.status() == "something else");
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST_CASE("A folder's images are added under groups named as its folders",
          "[session]") {
    const std::filesystem::path dir = scratch_dir("session_folder");
    std::filesystem::create_directories(dir / "pass1");
    std::filesystem::create_directories(dir / "pass2" / "north");
    const auto touch = [](const std::filesystem::path& file) {
        FILE* out = open_file(file, "wb");
        REQUIRE(out != nullptr);
        std::fclose(out);
    };
    touch(dir / "pass1" / "a.tif");
    touch(dir / "pass1" / "b.TIFF");
    touch(dir / "pass1" / "notes.txt");
    touch(dir / "pass2" / "north" / "c.tif");
    touch(dir / "bad.tif");

    Settings settings;
    Session session(settings, [](const std::string& path)
                                  -> std::optional<FileHeader> {
        if (stem(path) == "bad") return std::nullopt;
        FileHeader header;
        header.width = kSide;
        header.height = kSide;
        header.affine = {kStep, 0.0, 10.0, 0.0, -kStep, 50.0};
        header.crs.epsg = 4326;
        return header;
    });
    REQUIRE(session.add_directory(dir) == 4);
    REQUIRE(session.scene().size() == 3);
    REQUIRE(session.status() == "Loaded 3 of 4 image files");
    const std::string root = to_utf8(dir.filename());
    std::map<std::string, std::string> groups;
    for (const LayerId id : session.scene().order()) {
        const Layer* layer = session.scene().get(id);
        groups[layer->name] = layer->group;
        // A folder's images come in switched off.
        REQUIRE_FALSE(layer->visible);
    }
    REQUIRE(groups["a"] == root + "/pass1");
    REQUIRE(groups["b"] == root + "/pass1");
    REQUIRE(groups["c"] == root + "/pass2/north");
    // The map was empty: the view is on the first of them.
    {
        const Layer* first =
            session.scene().get(session.scene().order().front());
        const Point centre = first->bounds.centre();
        REQUIRE(session.camera().centre().x == Approx(centre.x));
        REQUIRE(session.camera().centre().y == Approx(centre.y));
    }

    Settings empty_settings;
    Session empty(empty_settings, {});
    REQUIRE(empty.add_directory(dir / "pass1" / "none") == 0);
    REQUIRE(empty.status() == "No supported image files found in directory");
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST_CASE("Missing images are taken out as one undo step", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    const LayerId m = b.add("m", "g", 10.2, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId on_a = b.label(a, 300.0, 400.0);
    b.label(a, 500.0, 500.0);
    const std::string path_a = b.layer(a).path;
    const std::string path_m = b.layer(m).path;

    // None of the bench's files is on this machine.
    REQUIRE(b.session.look_for_missing().size() == 2);
    REQUIRE(b.layer(a).missing);
    REQUIRE(b.session.missing_images().size() == 2);

    REQUIRE(b.session.remove_missing_images({path_a}) == std::make_pair(1, 2));
    REQUIRE_FALSE(b.session.project().has_image(path_a));
    REQUIRE(b.session.scene().by_path(path_a) == nullptr);
    REQUIRE(b.session.scene().by_path(path_m) != nullptr);
    REQUIRE(b.session.project().label_count() == 0);
    REQUIRE(b.session.markers().empty());
    REQUIRE(b.session.status() ==
            "Removed 1 missing image(s) and 2 label(s) from the project - "
            "Ctrl+Z brings them back");

    // Missing is not the same as gone: the image, its row and its labels
    // come back, the image where it was in the project.
    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().images().front()->path == path_a);
    const Layer* back = b.session.scene().by_path(path_a);
    REQUIRE(back != nullptr);
    REQUIRE(back->missing);
    REQUIRE(b.session.tree().node_of(back->id) != nullptr);
    REQUIRE(b.session.project().find_label(on_a));
    REQUIRE(b.session.markers().size() == 2);
    REQUIRE(b.session.redo());
    REQUIRE_FALSE(b.session.project().has_image(path_a));

    // A path the project does not have is passed over.
    REQUIRE(b.session.remove_missing_images({"C:/imagery/none.tif"}) ==
            std::make_pair(0, 0));
}

TEST_CASE("Images found elsewhere take their new paths", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId on_a = b.label(a, 300.0, 400.0);
    const std::string old_path = b.layer(a).path;
    // A place that is a full path on this system: relocating settles a
    // path against the current folder when it is not one.
#ifdef _WIN32
    const std::string elsewhere = "D:/elsewhere";
#else
    const std::string elsewhere = "/elsewhere";
#endif
    const std::string new_path = canonical_path(elsewhere + "/g/a.tif");
    b.files[new_path] = b.files[old_path];
    REQUIRE(b.session.history().can_undo());

    Resolution found;
    found.old_path = old_path;
    found.status = ResolutionStatus::Found;
    found.new_path = elsewhere + "/g/a.tif";
    Resolution unknown;
    unknown.old_path = "C:/imagery/none.tif";
    unknown.status = ResolutionStatus::Found;
    unknown.new_path = elsewhere + "/none.tif";
    REQUIRE(b.session.relocate_images({found, unknown}) ==
            std::make_pair(1, 1));
    REQUIRE(b.session.status() ==
            "Relocated 1 image(s) (1 could not be applied) - save the project "
            "to keep the new paths");

    // The same layer and the same labels, under the new path.
    REQUIRE(b.session.project().has_image(new_path));
    REQUIRE_FALSE(b.session.project().has_image(old_path));
    REQUIRE(b.session.scene().id_of(new_path) == a);
    REQUIRE_FALSE(b.layer(a).missing);
    REQUIRE(b.session.project().find_label(on_a).image->path == new_path);
    REQUIRE(b.session.marker_of(on_a) != nullptr);
    // The steps named the image by its old path: the history starts again.
    REQUIRE_FALSE(b.session.history().can_undo());
    REQUIRE(b.session.has_unsaved_changes());

    // Nothing found is nothing said.
    b.session.clear_status();
    REQUIRE(b.session.relocate_images({}) == std::make_pair(0, 0));
    REQUIRE(b.session.status().empty());
}

TEST_CASE("Labels are re-seated on an image cropped since it was labelled",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    const LayerId m = b.add("m", "g", 10.2, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId kept = b.label(a, 300.0, 400.0);
    const LabelId cut = b.label(a, 50.0, 400.0);
    const std::string path = b.layer(a).path;
    const std::string other = b.layer(m).path;
    const LatLon ground =
        *b.image(a).ground_of(*b.session.project().find_label(kept).label);
    const Point marker = b.session.marker_of(kept)->at;

    // Nothing has changed yet.
    b.session.check_sizes(true);
    REQUIRE(b.session.take_sizes_checked()->paths.empty());

    // 100 columns cut from the left and 20 rows from the top, the
    // georeferencing brought up to date with the cut.
    FileHeader& header = b.files[path];
    header.width = kSide - 100;
    header.height = kSide - 20;
    header.affine = {kStep, 0.0, 10.0 + 100 * kStep,
                     0.0,   -kStep, 50.0 - 20 * kStep};

    // The look after a project opens finds it, once.
    b.session.check_sizes(true);
    const auto checked = b.session.take_sizes_checked();
    REQUIRE(checked.has_value());
    REQUIRE(checked->paths == std::vector<std::string>{path});
    REQUIRE(checked->labelled_only);
    REQUIRE_FALSE(b.session.take_sizes_checked().has_value());

    const std::vector<ReseatPlan> plans =
        b.session.plan_reseat_of(b.session.images_with_recorded_size());
    REQUIRE(plans.size() == 2);
    REQUIRE(plans[0].kind == ReseatKind::Shift);
    REQUIRE(plans[0].dx == 100);
    REQUIRE(plans[0].dy == 20);
    REQUIRE(plans[0].dropped == std::vector<LabelId>{cut});
    REQUIRE(plans[1].kind == ReseatKind::Same);

    // The same plans, with the headers read off the thread.
    std::vector<ReseatPlan> later;
    b.session.plan_reseat_later({path, other},
                                [&](std::vector<ReseatPlan> made) {
                                    later = std::move(made);
                                });
    REQUIRE(later.size() == 2);
    REQUIRE(later[0].kind == ReseatKind::Shift);
    REQUIRE(later[0].dx == 100);

    b.session.apply_reseat_plans(plans);
    REQUIRE(b.session.status() == reseat_summary(plans));
    REQUIRE_FALSE(b.session.project().find_label(cut));
    {
        const auto moved = b.session.project().find_label(kept);
        REQUIRE(moved.label->pixel_x == Approx(200.0).margin(1e-6));
        REQUIRE(moved.label->pixel_y == Approx(380.0).margin(1e-6));
        // On the ground, and on the map, it is where it was.
        const LatLon after = *b.image(a).ground_of(*moved.label);
        REQUIRE(after.lat == Approx(ground.lat).margin(1e-9));
        REQUIRE(after.lon == Approx(ground.lon).margin(1e-9));
        const Point now = b.session.marker_of(kept)->at;
        REQUIRE(now.x == Approx(marker.x).margin(1e-3));
        REQUIRE(now.y == Approx(marker.y).margin(1e-3));
    }
    // The record and the layer are the file's.
    REQUIRE(b.image(a).original_width == kSide - 100);
    REQUIRE(b.layer(a).width == kSide - 100);
    REQUIRE(b.layer(a).height == kSide - 20);

    // One undo step: labels, record and layer as they were.
    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().find_label(cut));
    REQUIRE(b.session.project().find_label(kept).label->pixel_x ==
            Approx(300.0).margin(1e-6));
    REQUIRE(b.image(a).original_width == kSide);
    REQUIRE(b.layer(a).width == kSide);
    REQUIRE(b.session.redo());
    REQUIRE(b.layer(a).width == kSide - 100);
    REQUIRE_FALSE(b.session.project().find_label(cut));

    // An image without labels: its record follows its file, and that is
    // not a step for undo to take.
    FileHeader& plain = b.files[other];
    plain.width = kSide - 40;
    plain.affine = {kStep, 0.0, 10.2 + 40 * kStep, 0.0, -kStep, 50.0};
    b.session.check_sizes(true);
    REQUIRE(b.session.take_sizes_checked()->paths.empty());
    b.session.check_sizes(false);
    REQUIRE(b.session.take_sizes_checked()->paths ==
            std::vector<std::string>{other});
    const size_t steps = b.session.history().size();
    b.session.apply_reseat_plans(b.session.plan_reseat_of({other}));
    REQUIRE(b.image(m).original_width == kSide - 40);
    REQUIRE(b.layer(m).width == kSide - 40);
    REQUIRE(b.session.history().size() == steps);
}

TEST_CASE("Rename Class and a re-seat carry the old review memory, and undo "
          "puts it back",
          "[session][review]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    b.session.set_classes({"vessel", "buoy"});
    const LabelId one = b.label(a, 300.0, 400.0);
    b.session.end_turn();
    const std::string path = b.layer(a).path;
    // The memory a project of formats 5.0 to 5.2 brings: one chip on this
    // image, one on another.
    Verdict here;
    here.image = "A.tif";
    here.pixel_x = 300.0;
    here.pixel_y = 400.0;
    here.predicted = "vessel";
    here.score = 0.5;
    here.became = "vessel";
    here.label_id = one;
    Verdict elsewhere = here;
    elsewhere.image = "b.tif";
    elsewhere.label_id.reset();
    b.session.project().model_review = {here, elsewhere};
    const auto memory = [&]() -> const std::vector<Verdict>& {
        return b.session.project().model_review;
    };

    // Python's main window: the step names the classes and the memory.
    REQUIRE(b.session.rename_class("vessel", "ship") == 1);
    REQUIRE(memory()[0].became == "ship");
    REQUIRE(memory()[1].became == "ship");
    REQUIRE(b.session.undo());
    CHECK(memory()[0].became == "vessel");
    CHECK(memory()[1].became == "vessel");
    REQUIRE(b.session.redo());
    CHECK(memory()[0].became == "ship");

    // 100 columns cut from the left and 20 rows from the top.
    FileHeader& header = b.files[path];
    header.width = kSide - 100;
    header.height = kSide - 20;
    header.affine = {kStep, 0.0, 10.0 + 100 * kStep,
                     0.0,   -kStep, 50.0 - 20 * kStep};
    std::vector<ReseatPlan> plans = b.session.plan_reseat_of({path});
    REQUIRE(plans.size() == 1);
    REQUIRE(plans[0].kind == ReseatKind::Shift);
    b.session.apply_reseat_plans(plans);
    // The count is the plan's, for the report.
    CHECK(plans[0].memory_moved == 1);
    CHECK_THAT(reseat_report(plans),
               ContainsSubstring("; 1 review memory entry moved."));
    CHECK(memory()[0].pixel_x == 200.0);
    CHECK(memory()[0].pixel_y == 380.0);
    CHECK(memory()[1].pixel_x == 300.0);        // another image's
    // One undo step: the labels and the memory as they were.
    REQUIRE(b.session.undo());
    CHECK(memory()[0].pixel_x == 300.0);
    CHECK(memory()[0].pixel_y == 400.0);
    CHECK(memory()[0].became == "ship");
    REQUIRE(b.session.redo());
    CHECK(memory()[0].pixel_x == 200.0);
}

TEST_CASE("Close labels are removed as one undo step", "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId one = b.label(a, 300.0, 400.0);
    const LabelId two = b.label(a, 360.0, 400.0);
    const LabelId apart = b.label(a, 600.0, 600.0);
    b.session.end_turn();

    // Both of a pair at once; an id given twice, or one the project does
    // not have, is passed over.
    REQUIRE(b.session.remove_close_labels({one, two, one, 9999}) == 2);
    REQUIRE(b.session.status() == "Removed 2 close labels");
    REQUIRE_FALSE(b.session.project().find_label(one));
    REQUIRE_FALSE(b.session.project().find_label(two));
    REQUIRE(b.session.project().find_label(apart));
    REQUIRE(b.session.markers().size() == 1);
    REQUIRE(b.session.history().undo_name() == "Remove close labels");
    b.session.end_turn();

    REQUIRE(b.session.undo());
    REQUIRE(b.session.project().find_label(one));
    REQUIRE(b.session.project().find_label(two));
    REQUIRE(b.session.markers().size() == 3);
    b.session.end_turn();

    REQUIRE(b.session.remove_close_labels({two}) == 1);
    REQUIRE(b.session.status() == "Removed 1 close label");
    REQUIRE(b.session.project().find_label(one));
    b.session.end_turn();

    // Nothing to remove is no step.
    const size_t steps = b.session.history().size();
    REQUIRE(b.session.remove_close_labels({two, 9999}) == 0);
    REQUIRE(b.session.remove_close_labels({}) == 0);
    REQUIRE(b.session.history().size() == steps);
}

TEST_CASE("An unlabelled image's record follows its file when it is first read",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    const LayerId m = b.add("m", "g", 10.2, 50.0);
    const LayerId same = b.add("s", "g", 10.4, 50.0);
    b.session.set_classes({"vessel"});
    b.label(a, 300.0, 400.0);
    // Both files cropped since the project recorded them.
    for (const LayerId id : {a, m}) {
        FileHeader& header = b.files[b.layer(id).path];
        header.width = kSide - 100;
        (*header.affine)[2] += 100 * kStep;
    }

    // The unlabelled one is found out when its picture is first read...
    b.session.layer_read(m);
    REQUIRE(b.session.take_records_behind() ==
            std::vector<std::string>{b.layer(m).path});
    REQUIRE(b.session.take_records_behind().empty());
    // ...once: a closer picture of it is not another look.
    b.session.layer_read(m);
    REQUIRE(b.session.take_records_behind().empty());
    // A labelled image is the offer's after opening: its labels are not
    // moved without a question. An image that matches is left alone.
    b.session.layer_read(a);
    b.session.layer_read(same);
    REQUIRE(b.session.take_records_behind().empty());

    // What the window does with the path: the record brought up to date.
    b.session.apply_reseat_plans(b.session.plan_reseat_of({b.layer(m).path}));
    REQUIRE(b.image(m).original_width == kSide - 100);
    REQUIRE(b.layer(m).width == kSide - 100);
}

TEST_CASE("An image is drawn as its file is, whatever the project recorded",
          "[session]") {
    Bench b;
    const LayerId a = b.add("a", "g", 10.0, 50.0);
    const LayerId m = b.add("m", "g", 10.2, 50.0);
    b.session.set_classes({"vessel"});
    const LabelId on_a = b.label(a, 300.0, 400.0);
    const std::string path = b.layer(a).path;
    const Point marker = b.session.marker_of(on_a)->at;
    const Rect was = b.layer(a).bounds;
    // Both files cropped since: 100 columns gone from the left.
    for (const LayerId id : {a, m}) {
        FileHeader& header = b.files[b.layer(id).path];
        header.width = kSide - 100;
        (*header.affine)[2] += 100 * kStep;
    }

    // A layer is made from the record, and reads laid out by the record
    // miss a file of another shape. Once the file has been read from -
    // and a read past its edge fails - the layer is the file's.
    b.session.layer_read(m);
    REQUIRE(b.layer(m).width == kSide - 100);
    REQUIRE(b.image(m).original_width == kSide);    // until the window acts
    b.session.take_records_behind();

    // A labelled image too. Its record waits for the answer to the offer,
    // and its label is where it was on the ground.
    b.session.layer_read(a);
    REQUIRE(b.layer(a).width == kSide - 100);
    REQUIRE(b.layer(a).bounds.west > was.west);
    REQUIRE(b.layer(a).bounds.east == Approx(was.east).margin(1e-6));
    REQUIRE(b.image(a).original_width == kSide);
    REQUIRE(b.session.take_records_behind().empty());
    REQUIRE(b.session.marker_of(on_a)->at.x == Approx(marker.x).margin(1e-3));
    REQUIRE(b.session.marker_of(on_a)->at.y == Approx(marker.y).margin(1e-3));

    // Re-seated, the record is the file's; taken back, the record is the
    // old one again and the picture is still the file's.
    b.session.apply_reseat_plans(b.session.plan_reseat_of({path}));
    REQUIRE(b.image(a).original_width == kSide - 100);
    REQUIRE(b.layer(a).width == kSide - 100);
    REQUIRE(b.session.undo());
    REQUIRE(b.image(a).original_width == kSide);
    REQUIRE(b.layer(a).width == kSide - 100);
    REQUIRE(b.session.marker_of(on_a)->at.x == Approx(marker.x).margin(1e-3));
    REQUIRE(b.session.redo());
    REQUIRE(b.layer(a).width == kSide - 100);

    // A file that was not there when it was read from is looked at again
    // when it is.
    const LayerId late = b.add("late", "g", 10.4, 50.0);
    const std::string late_path = b.layer(late).path;
    FileHeader cropped = b.files[late_path];
    cropped.width = kSide - 60;
    (*cropped.affine)[2] += 60 * kStep;
    b.files.erase(late_path);
    b.session.layer_read(late);
    REQUIRE(b.layer(late).width == kSide);
    b.files[late_path] = cropped;
    b.session.layer_read(late);
    REQUIRE(b.layer(late).width == kSide - 60);
}

TEST_CASE("A georeferenced image dragged among the plain pictures stays on "
          "the map",
          "[session]") {
    // Nothing refuses the drag in the Python app either: the tree is where
    // an image is listed, and its own georeferencing is where it is drawn.
    Bench b;
    const LayerId a = b.add("a", "survey", 10.0, 50.0);
    const LayerId other = b.add("b", "survey", 10.2, 50.0);
    const LayerId scan = b.add_plain("scan", "");
    TreeNode* plain = b.session.tree().node_of(scan)->parent;
    REQUIRE(plain != nullptr);
    REQUIRE(plain->nongeo_root);
    const double west = b.layer(a).bounds.west;

    b.session.move_node(b.session.tree().node_of(a), plain, std::nullopt);
    REQUIRE(b.session.tree().under_nongeo(b.session.tree().node_of(a)));
    // Still an image of the map, where it was, and labelled by its ground.
    REQUIRE(b.layer(a).placeable);
    REQUIRE(b.layer(a).bounds.west == Approx(west));
    REQUIRE_FALSE(in_pixel_zone(b.layer(a).bounds.west));
    // The root names no group: the image is in none now, in the project
    // as in the tree. The other image of its folder is left alone.
    REQUIRE(b.layer(a).group.empty());
    REQUIRE(b.image(a).group.empty());
    REQUIRE(b.image(other).group == "survey");
    REQUIRE_FALSE(b.session.tree().under_nongeo(b.session.tree().node_of(other)));

    b.session.set_classes({"vessel"});
    b.session.set_mode(Mode::Label);
    b.click(a, 200.0, 300.0);
    REQUIRE(b.image(a).labels.size() == 1);
    REQUIRE(*b.image(a).labels.front().lon ==
            Approx(10.0 + 200.0 * kStep).margin(1e-8));
}

TEST_CASE("A file that has come back is found when its label is asked for",
          "[session]") {
    // The Python app asks the disk each time a label is to be shown; a
    // drive connected since the project opened needs no Locate.
    const std::filesystem::path dir = scratch_dir("back_again");
    Bench b;
    FileHeader header;
    header.width = kSide;
    header.height = kSide;
    header.crs.epsg = 4326;
    std::vector<LayerId> layers;
    for (const char* name : {"a", "m"}) {
        header.affine = {kStep, 0.0, 10.0, 0.0, -kStep, 50.0};
        const std::string path =
            canonical_path(to_utf8(dir / (std::string(name) + ".tif")));
        b.files[path] = header;
        b.session.add_images({path}, "g", false);
        layers.push_back(b.session.scene().id_of(path));
    }
    const LayerId a = layers[0];
    const LayerId m = layers[1];
    b.session.set_classes({"vessel"});
    const LabelId on_a = b.label(a, 300.0, 400.0);
    const LabelId on_m = b.label(m, 310.0, 405.0);
    b.session.link_labels(on_a, on_m);
    b.session.end_turn();
    b.session.set_layers_visible({a, m}, false);

    // Neither file is on the disk.
    REQUIRE(b.session.look_for_missing().size() == 2);
    b.session.reveal_label(on_a);
    REQUIRE_THAT(b.session.status(), StartsWith("Image not found: "));
    REQUIRE(b.layer(a).missing);
    b.session.start_object_cycle(on_a);
    REQUIRE_THAT(b.session.status(),
                 StartsWith("Object Cycle: none of this object's images is "
                            "on this machine"));
    b.session.set_mode(Mode::Pan);

    // One of them comes back: its label is shown, nothing asked.
    { std::ofstream file(from_utf8(b.layer(a).path)); }
    const int version = b.layer(a).pixels_version;
    b.session.reveal_label(on_a);
    REQUIRE_FALSE(b.layer(a).missing);
    REQUIRE(b.layer(a).visible);
    REQUIRE(b.layer(a).pixels_version != version);
    REQUIRE(b.layer(m).missing);
    REQUIRE(b.session.missing_images().size() == 1);

    // Object Cycle counts the one still away, and takes it in at the step
    // after it is back.
    b.session.start_object_cycle(on_a);
    REQUIRE(b.session.mode() == Mode::ObjectCycle);
    REQUIRE(b.session.group_label() ==
            "Object Cycle: vessel - 1 images, 1 not found");
    { std::ofstream file(from_utf8(b.layer(m).path)); }
    b.session.cycle_next();
    REQUIRE_FALSE(b.layer(m).missing);
    REQUIRE(b.session.group_label() == "Object Cycle: vessel - 2 images");
}
