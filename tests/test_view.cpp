// The map as a model: the camera, where images lie, and their tiles.

#include <cmath>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/project.h"
#include "view/camera.h"
#include "view/layer.h"
#include "view/pyramid.h"
#include "view/scene.h"

using namespace geolabeller;
using namespace geolabeller::view;
using Catch::Approx;

namespace {

// North-up, 0.5 m pixels, in UTM zone 18 north.
FileHeader utm_header(int width = 4000, int height = 3000) {
    FileHeader header;
    header.width = width;
    header.height = height;
    header.affine = {0.5, 0.0, 583000.0, 0.0, -0.5, 4507000.0};
    header.crs.epsg = 32618;
    return header;
}

// Turned about 30 degrees.
FileHeader rotated_header() {
    FileHeader header;
    header.width = 2000;
    header.height = 1000;
    const double c = std::cos(0.5236) * 0.3;
    const double s = std::sin(0.5236) * 0.3;
    header.affine = {c, s, 583000.0, s, -c, 4507000.0};
    header.crs.epsg = 32618;
    return header;
}

// Latitude and longitude, across 180 degrees.
FileHeader dateline_header() {
    FileHeader header;
    header.width = 2000;
    header.height = 1000;
    header.affine = {0.001, 0.0, 179.0, 0.0, -0.001, -16.0};
    header.crs.epsg = 4326;
    return header;
}

FileHeader plain_header(int width = 800, int height = 600) {
    FileHeader header;
    header.width = width;
    header.height = height;
    return header;
}

}  // namespace

TEST_CASE("The camera maps the screen to the map and back", "[view]") {
    Camera camera;
    camera.resize(1000, 600);
    camera.centre_on(500000.0, 4000000.0);
    camera.set_scale(2.0);

    const Point middle = camera.to_world(500, 300);
    CHECK(middle.x == Approx(500000.0));
    CHECK(middle.y == Approx(4000000.0));
    // Screen y runs down, the map's north is up.
    const Point top_left = camera.to_world(0, 0);
    CHECK(top_left.x == Approx(499000.0));
    CHECK(top_left.y == Approx(4000600.0));
    const Point back = camera.to_screen(top_left.x, top_left.y);
    CHECK(back.x == Approx(0.0).margin(1e-9));
    CHECK(back.y == Approx(0.0).margin(1e-9));

    const Rect bounds = camera.bounds();
    CHECK(bounds.west == Approx(499000.0));
    CHECK(bounds.east == Approx(501000.0));
    CHECK(bounds.south == Approx(3999400.0));
    CHECK(bounds.north == Approx(4000600.0));
}

TEST_CASE("The wheel zooms about the pointer", "[view]") {
    Camera camera;
    camera.resize(1000, 600);
    camera.centre_on(0.0, 0.0);
    camera.set_scale(10.0);
    const Point under = camera.to_world(200, 450);
    REQUIRE(camera.wheel(200, 450, 1.0));
    CHECK(camera.scale() == Approx(10.0 / 1.15));
    const Point after = camera.to_world(200, 450);
    CHECK(after.x == Approx(under.x).margin(1e-9));
    CHECK(after.y == Approx(under.y).margin(1e-9));
    // A fine wheel reports a part of a notch, and zooms that part.
    const double before = camera.scale();
    REQUIRE(camera.wheel(200, 450, -0.25));
    CHECK(camera.scale() == Approx(before * std::pow(1.15, 0.25)));
    // No movement, no zoom: a sideways wheel does nothing.
    CHECK_FALSE(camera.wheel(200, 450, 0.0));
}

TEST_CASE("The zoom stops at a view half a unit across", "[view]") {
    Camera camera;
    camera.resize(1000, 500);
    camera.set_scale(0.0012);       // 0.6 units down the view
    const double before = camera.scale();
    // One more notch would take the view below the minimum: nothing moves.
    CHECK_FALSE(camera.wheel(10, 10, 2.0));
    CHECK(camera.scale() == before);
    CHECK(camera.wheel(10, 10, -1.0));
}

TEST_CASE("A fit shows the whole rectangle and keeps its shape", "[view]") {
    Camera camera;
    camera.resize(1000, 500);
    camera.fit({100.0, 200.0, 300.0, 600.0});       // 200 wide, 400 tall
    CHECK(camera.centre().x == Approx(200.0));
    CHECK(camera.centre().y == Approx(400.0));
    CHECK(camera.scale() == Approx(400.0 / 500.0));
    CHECK(camera.bounds().contains(Rect{100.0, 200.0, 300.0, 600.0}));
}

TEST_CASE("A georeferenced image lies where its pixels are on the ground",
          "[view]") {
    Scene scene;
    Layer& layer = scene.add("D:/survey/a.tif", "a", "survey", utm_header(),
                             true);
    REQUIRE(layer.placeable);
    REQUIRE(layer.geo());
    CHECK_FALSE(layer.wraps);

    // The same answer as the project gives a label there.
    ImageEntry entry;
    entry.affine = utm_header().affine;
    entry.crs_epsg = 32618;
    for (const Point pixel :
         {Point{0, 0}, Point{4000, 3000}, Point{1234.5, 987.25}}) {
        const auto ground = entry.pixel_to_latlon(pixel.x, pixel.y);
        REQUIRE(ground);
        double x = 0.0, y = 0.0;
        lonlat_to_mercator(ground->lon, ground->lat, x, y);
        const auto place = layer.to_world(pixel.x, pixel.y);
        REQUIRE(place);
        CHECK(place->x == Approx(x).margin(1e-6));
        CHECK(place->y == Approx(y).margin(1e-6));
        const auto back = layer.to_pixel(place->x, place->y);
        REQUIRE(back);
        CHECK(back->x == Approx(pixel.x).margin(1e-5));
        CHECK(back->y == Approx(pixel.y).margin(1e-5));
        CHECK(layer.bounds.grown(1e-6).contains(place->x, place->y));
    }
    // Half a metre on the ground is more than that on the map at 40
    // degrees north: the Mercator stretches by 1 / cos(latitude).
    CHECK(layer.native == Approx(0.5 / std::cos(40.7 * 3.14159265 / 180.0))
                              .epsilon(0.01));
}

TEST_CASE("A turned image's box holds all four of its corners", "[view]") {
    Scene scene;
    Layer& layer = scene.add("D:/survey/r.tif", "r", "survey",
                             rotated_header(), true);
    REQUIRE(layer.placeable);
    for (const Point pixel : {Point{0, 0}, Point{2000, 0}, Point{2000, 1000},
                              Point{0, 1000}}) {
        const auto place = layer.to_world(pixel.x, pixel.y);
        REQUIRE(place);
        CHECK(layer.bounds.grown(1e-6).contains(place->x, place->y));
    }
    // The box is larger than the image: its own corners are outside it.
    const auto corner = layer.to_pixel(layer.bounds.west, layer.bounds.north);
    REQUIRE(corner);
    CHECK_FALSE(layer.holds_pixel(corner->x, corner->y));
    // A pixel is 0.3 m whichever way the image is turned.
    CHECK(layer.native == Approx(0.3 / std::cos(40.7 * 3.14159265 / 180.0))
                              .epsilon(0.01));
}

TEST_CASE("An image across 180 degrees is drawn past the east edge",
          "[view]") {
    Scene scene;
    Layer& layer = scene.add("D:/pacific/d.tif", "d", "pacific",
                             dateline_header(), true);
    REQUIRE(layer.placeable);
    CHECK(layer.wraps);
    // In one piece: about two degrees wide, not the width of the world.
    CHECK(layer.bounds.width() < 300000.0);
    CHECK(layer.bounds.west < kWorldEdge);
    CHECK(layer.bounds.east > kWorldEdge);
    // A pixel on the far side (longitude -179.5) is past the edge, and
    // comes back to the same pixel.
    const auto place = layer.to_world(1500, 500);
    REQUIRE(place);
    CHECK(place->x > kWorldEdge);
    const auto back = layer.to_pixel(place->x, place->y);
    REQUIRE(back);
    CHECK(back->x == Approx(1500.0).margin(1e-5));
    CHECK(back->y == Approx(500.0).margin(1e-5));
    // Where a place on the map is drawn for this layer.
    CHECK(layer.x_on(-kWorldEdge + 10.0) == Approx(kWorldEdge + 10.0));
    CHECK(layer.x_on(1000.0) == 1000.0);
}

TEST_CASE("A projected image across 180 degrees is in one piece too",
          "[view]") {
    // UTM zone 60 north: 180 degrees is about 334 km east of its middle.
    FileHeader header;
    header.width = 3000;
    header.height = 2000;
    header.affine = {10.0, 0.0, 820000.0, 0.0, -10.0, 20000.0};
    header.crs.epsg = 32660;
    Scene scene;
    Layer& layer = scene.add("D:/fiji/u.tif", "u", "fiji", header, true);
    REQUIRE(layer.placeable);
    CHECK(layer.wraps);
    CHECK(layer.bounds.width() < 40000.0);
    CHECK(layer.bounds.west < kWorldEdge);
    CHECK(layer.bounds.east > kWorldEdge);
    for (const Point pixel : {Point{10, 10}, Point{2990, 1990}}) {
        const auto place = layer.to_world(pixel.x, pixel.y);
        REQUIRE(place);
        CHECK(layer.bounds.contains(place->x, place->y));
        const auto back = layer.to_pixel(place->x, place->y);
        REQUIRE(back);
        CHECK(back->x == Approx(pixel.x).margin(1e-4));
        CHECK(back->y == Approx(pixel.y).margin(1e-4));
    }
    // Its ground on the far side is a negative longitude.
    const auto ground = layer.pixel_to_latlon(2990, 1000);
    REQUIRE(ground);
    CHECK(ground->lon < -179.0);
    double x = 0.0, y = 0.0;
    lonlat_to_mercator(ground->lon, ground->lat, x, y);
    const auto place = layer.to_world(2990, 1000);
    REQUIRE(place);
    CHECK(layer.x_on(x) == Approx(place->x).margin(1e-6));
}

TEST_CASE("An image of the whole world is not taken to cross 180 degrees",
          "[view]") {
    FileHeader header;
    header.width = 3600;
    header.height = 1800;
    header.affine = {0.1, 0.0, -180.0, 0.0, -0.1, 90.0};
    header.crs.epsg = 4326;
    Scene scene;
    Layer& layer = scene.add("D:/world.tif", "world", "", header, true);
    REQUIRE(layer.placeable);
    CHECK_FALSE(layer.wraps);
    CHECK(layer.bounds.west == Approx(-kWorldEdge).margin(1.0));
    CHECK(layer.bounds.east == Approx(kWorldEdge).margin(1.0));
}

TEST_CASE("Plain pictures are laid out in the pixel zone, a column a group",
          "[view]") {
    Scene scene;
    Layer& a = scene.add("D:/p/a.png.tif", "a", "one", plain_header(800, 600),
                         true);
    Layer& b = scene.add("D:/p/b.tif", "b", "one", plain_header(400, 300),
                         true);
    Layer& c = scene.add("D:/p/c.tif", "c", "two", plain_header(100, 100),
                         true);
    CHECK_FALSE(a.placeable);
    CHECK(a.bounds == Rect{kPixelZoneOriginX, -600 * kPixelZoneScale,
                           kPixelZoneOriginX + 800 * kPixelZoneScale, 0.0});
    // The same group: the same place.
    CHECK(b.bounds.west == a.bounds.west);
    CHECK(b.bounds.north == 0.0);
    // Another group: past the first column and the gap.
    CHECK(c.bounds.west ==
          kPixelZoneOriginX + 800 * kPixelZoneScale + kPixelZoneGroupGap);
    CHECK(in_pixel_zone(c.bounds.west));

    const auto place = a.to_world(10, 20);
    REQUIRE(place);
    CHECK(place->x == kPixelZoneOriginX + 10 * kPixelZoneScale);
    CHECK(place->y == -20 * kPixelZoneScale);
    const auto back = a.to_pixel(place->x, place->y);
    REQUIRE(back);
    CHECK(back->x == Approx(10.0));
    CHECK(back->y == Approx(20.0));
    CHECK(a.native == kPixelZoneScale);
    // No georeferencing: a pixel has no place on the ground.
    CHECK_FALSE(a.pixel_to_latlon(10, 20));
}

TEST_CASE("A CRS with no path to the map makes a plain picture", "[view]") {
    FileHeader header = utm_header();
    header.crs.epsg.reset();
    header.crs.wkt = "LOCAL_CS[\"site grid\",UNIT[\"metre\",1]]";
    Scene scene;
    Layer& layer = scene.add("D:/site/x.tif", "x", "site", header, true);
    CHECK_FALSE(layer.placeable);
    CHECK(in_pixel_zone(layer.bounds.west));
}

TEST_CASE("Waterfall stacks a group as stored and puts it back", "[view]") {
    Scene scene;
    Layer& a = scene.add("D:/s/a.tif", "a", "s", utm_header(4000, 3000), true);
    Layer& b = scene.add("D:/s/b.tif", "b", "s", utm_header(2000, 1000), true);
    Layer& c = scene.add("D:/s/c.tif", "c", "s", plain_header(100, 100), true);
    const Rect a_ground = a.bounds;
    const Rect c_zone = c.bounds;
    const int a_version = a.placement_version;

    const double height = scene.stack_as_stored({a.id, b.id, c.id});
    CHECK(scene.stacked());
    CHECK(scene.in_stack(b.id));
    CHECK_FALSE(a.geo());
    CHECK(a.placeable);     // its georeferencing is kept, for the labels
    CHECK(a.placement_version != a_version);
    CHECK(a.bounds == Rect{kPixelZoneOriginX, -3000 * kPixelZoneScale,
                           kPixelZoneOriginX + 4000 * kPixelZoneScale, 0.0});
    const double b_top = -3000 * kPixelZoneScale - kWaterfallGap;
    CHECK(b.bounds.north == b_top);
    CHECK(b.bounds.west == kPixelZoneOriginX);
    CHECK(c.bounds.north == b_top - 1000 * kPixelZoneScale - kWaterfallGap);
    CHECK(height == Approx(-(c.bounds.south - kWaterfallGap)));

    // Row 0 at the top, as on disk; and a pixel still has its ground.
    const auto place = a.to_world(0, 0);
    REQUIRE(place);
    CHECK(place->x == kPixelZoneOriginX);
    CHECK(place->y == 0.0);
    CHECK(a.pixel_to_latlon(100, 100));
    CHECK(a.native == kPixelZoneScale);

    scene.unstack();
    CHECK_FALSE(scene.stacked());
    CHECK(a.geo());
    CHECK(a.bounds == a_ground);
    CHECK(c.bounds == c_zone);
}

TEST_CASE("A click lands on the highest layer that has the place", "[view]") {
    Scene scene;
    Layer& low = scene.add("D:/s/low.tif", "low", "s", utm_header(), true);
    Layer& high = scene.add("D:/s/high.tif", "high", "s", rotated_header(),
                            true);
    const auto inside_both = high.to_world(100, 100);
    REQUIRE(inside_both);
    CHECK(scene.topmost_at(inside_both->x, inside_both->y) == high.id);

    // In the turned image's box but outside its pixels: the one below.
    const Point margin{high.bounds.west + 1.0, high.bounds.north - 1.0};
    const auto on_low = low.to_pixel(margin.x, margin.y);
    REQUIRE(on_low);
    if (low.holds_pixel(on_low->x, on_low->y)) {
        CHECK(scene.topmost_at(margin.x, margin.y) == low.id);
    } else {
        // On no image's pixels: the highest by box.
        CHECK(scene.topmost_at(margin.x, margin.y) == high.id);
    }

    // Where the top layer's picture shows no data, the click goes through.
    const auto holes = [&](const Layer& layer, double, double)
        -> std::optional<bool> {
        if (layer.id == high.id) return false;
        return std::nullopt;
    };
    CHECK(scene.topmost_at(inside_both->x, inside_both->y, holes) == low.id);

    // A hidden layer is not clicked on.
    scene.set_visible(high.id, false);
    CHECK(scene.topmost_at(inside_both->x, inside_both->y) == low.id);
    scene.set_visible(low.id, false);
    CHECK(scene.topmost_at(inside_both->x, inside_both->y) == kNoLayer);
    // ...but is still found by the view it lies in.
    const auto found = scene.in_view(low.bounds);
    CHECK(found.size() == 2);
}

TEST_CASE("An image has levels down to a picture a few dozen pixels across",
          "[view]") {
    CHECK(level_count(20, 30) == 1);
    CHECK(level_count(32, 32) == 1);
    CHECK(level_count(33, 10) == 2);
    CHECK(level_count(4000, 3000) == 8);        // 4000 / 128 = 31.25
    CHECK(whole_level(4000, 3000) == 3);        // 500 x 375
    CHECK(whole_level(512, 512) == 0);
    CHECK(whole_level(513, 100) == 1);

    const TileCount count = tile_count(4000, 3000, 0);
    CHECK(count.across == 8);
    CHECK(count.down == 6);
    CHECK(tile_count(4000, 3000, 3).across == 1);

    // An edge tile is the pixels that are left, read at the level's scale.
    const TileSpan edge = tile_span(4000, 3000, 0, 7, 5);
    CHECK(edge == TileSpan{3584, 2560, 416, 440, 416, 440});
    const TileSpan coarse = tile_span(4000, 3000, 2, 1, 1);
    CHECK(coarse == TileSpan{2048, 2048, 1952, 952, 488, 238});
    const TileSpan whole = tile_span(4001, 3000, 3, 0, 0);
    CHECK(whole == TileSpan{0, 0, 4001, 3000, 501, 375});
    CHECK(tile_span(4000, 3000, 0, 8, 0).width == 0);
}

TEST_CASE("The zoom picks the coarsest level no coarser than the screen",
          "[view]") {
    // 0.5 units a stored pixel.
    CHECK(level_for(0.1, 0.5, 8) == 0);     // zoomed in past full resolution
    CHECK(level_for(0.5, 0.5, 8) == 0);
    CHECK(level_for(0.99, 0.5, 8) == 0);
    CHECK(level_for(1.0, 0.5, 8) == 1);
    CHECK(level_for(3.9, 0.5, 8) == 2);
    CHECK(level_for(4.0, 0.5, 8) == 3);
    CHECK(level_for(1e9, 0.5, 8) == 7);     // no deeper than there are
    CHECK(level_for(4.0, 0.0, 8) == 0);
}

TEST_CASE("Only the tiles the view shows are asked for", "[view]") {
    Scene scene;
    Layer& layer = scene.add("D:/s/a.tif", "a", "s", utm_header(), true);

    // The whole image in view: every tile.
    const TileRange all = tiles_in_view(layer, layer.bounds.grown(10.0), 0);
    CHECK(all.count() == 48);

    // A view round one pixel: the one tile holding it.
    const auto place = layer.to_world(1300, 700);
    REQUIRE(place);
    const Rect small{place->x - 2, place->y - 2, place->x + 2, place->y + 2};
    const TileRange one = tiles_in_view(layer, small, 0);
    CHECK(one.count() == 1);
    CHECK(one.tx0 == 2);
    CHECK(one.ty0 == 1);
    CHECK(tile_holding(layer, 0, 1300, 700) == TileKey{layer.id, 0, 2, 1});
    CHECK(tiles_in_view(layer, small, 2).count() == 1);

    // Somewhere else altogether: none.
    const Rect away{0, 0, 10, 10};
    CHECK(tiles_in_view(layer, away, 0).empty());
}

TEST_CASE("A tile's mesh puts its corners where the layer puts the pixels",
          "[view]") {
    Scene scene;
    Layer& layer = scene.add("D:/s/r.tif", "r", "s", rotated_header(), true);
    const TileMesh mesh = tile_mesh(layer, 0, 1, 1);
    REQUIRE_FALSE(mesh.empty());
    const int side = kMeshCells + 1;
    REQUIRE(mesh.vertices.size() == static_cast<size_t>(side) * side * 4);
    CHECK(mesh.indices.size() == static_cast<size_t>(kMeshCells) * kMeshCells * 6);

    const TileSpan span = tile_span(layer.width, layer.height, 0, 1, 1);
    const auto first = layer.to_world(span.x, span.y);
    REQUIRE(first);
    CHECK(mesh.anchor == *first);
    // The last point: the tile's far corner, at the far corner of its
    // picture.
    const size_t last = mesh.vertices.size() - 4;
    const auto far = layer.to_world(span.x + span.width, span.y + span.height);
    REQUIRE(far);
    CHECK(mesh.anchor.x + mesh.vertices[last] == Approx(far->x).margin(1e-3));
    CHECK(mesh.anchor.y + mesh.vertices[last + 1] ==
          Approx(far->y).margin(1e-3));
    CHECK(mesh.vertices[last + 2] == 1.0f);
    CHECK(mesh.vertices[last + 3] == 1.0f);

    // A plain picture is one rectangle.
    Layer& plain = scene.add("D:/p/p.tif", "p", "p", plain_header(), true);
    const TileMesh quad = tile_mesh(plain, 0, 0, 0);
    CHECK(quad.vertices.size() == 16);
    CHECK(quad.indices.size() == 6);
}

TEST_CASE("A layer is framed by its data once a picture has shown it",
          "[view]") {
    Scene scene;
    Layer& layer = scene.add("D:/s/a.tif", "a", "s", utm_header(), true);
    CHECK(layer.frame_bounds() == layer.bounds);
    layer.data_fraction = Fraction{0.25, 0.0, 0.75, 0.5};
    const Rect frame = layer.frame_bounds();
    CHECK(layer.bounds.contains(frame));
    CHECK(frame.width() == Approx(layer.bounds.width() / 2).epsilon(0.01));
    CHECK(frame.height() == Approx(layer.bounds.height() / 2).epsilon(0.01));
    CHECK(frame.north == Approx(layer.bounds.north).margin(1.0));

    // As stored, the fractions are of the stack's rectangle.
    scene.stack_as_stored({layer.id});
    const Rect stored = layer.frame_bounds();
    CHECK(stored.west == kPixelZoneOriginX + 1000 * kPixelZoneScale);
    CHECK(stored.east == kPixelZoneOriginX + 3000 * kPixelZoneScale);
    CHECK(stored.north == 0.0);
    CHECK(stored.south == -1500 * kPixelZoneScale);
}
