// The Snippet Editor's Single view against the Python app's own canvas in
// its scroll area (tests/oracle/make_single_view_fixtures.py): the zoom
// and whether it is kept, the scroll bars, where the canvas sits, what is
// owed to the next snippet, and canvas points in snippet pixels - after
// every step of 40 random sessions. And brightness and contrast, the
// context frame, and the fitted scale.

#include <cmath>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "fixture_values.h"
#include "view/single_view.h"

using namespace geolabeller;
using namespace geolabeller::view;
using namespace geolabeller::testing;

namespace {

const Json& cases() {
    static const Json value = json_file(std::string(GEOLABELLER_FIXTURES) +
                                        "/single_view/cases.json");
    return value;
}

}  // namespace

TEST_CASE("The Single view zooms and scrolls as the Python canvas does",
          "[single_view]") {
    const Json& fixture = cases();
    const auto viewport = fixture.at("viewport").get<std::vector<int>>();
    size_t steps = 0;
    for (const Json& session : fixture.at("sessions")) {
        SingleView view;
        view.set_viewport(viewport[0], viewport[1]);
        int at = 0;
        for (const Json& step : session.at("steps")) {
            const std::string op = step.at("op").get<std::string>();
            INFO("seed " << session.at("seed").get<int>() << " step " << at
                         << " " << op);
            ++at;
            if (op == "snippet") {
                std::optional<std::pair<double, double>> focus;
                if (!step.at("focus").is_null()) {
                    focus = std::make_pair(step.at("focus")[0].get<double>(),
                                           step.at("focus")[1].get<double>());
                }
                view.set_snippet(step.at("w").get<int>(),
                                 step.at("h").get<int>(), focus);
            } else if (op == "wheel") {
                view.wheel(step.at("in").get<bool>(),
                           {step.at("x").get<int>(), step.at("y").get<int>()});
            } else if (op == "zoom") {
                view.set_zoom(step.at("scale").get<double>(), std::nullopt);
            } else if (op == "fit") {
                view.reset_zoom();
            } else if (op == "scroll") {
                view.scroll_to(step.at("x").get<int>(), step.at("y").get<int>());
            } else if (op == "pan") {
                view.pan(step.at("dx").get<int>(), step.at("dy").get<int>());
            } else if (op == "centre") {
                view.centre_on(step.at("x").get<double>(),
                               step.at("y").get<double>());
            } else if (op == "frame") {
                const Json& frame = step.at("frame");
                if (frame.is_null()) {
                    view.set_frame(std::nullopt);
                } else {
                    view.set_frame(raster::Window{
                        frame[0].get<int>(), frame[1].get<int>(),
                        frame[2].get<int>(), frame[3].get<int>()});
                }
            } else {
                FAIL("unknown step " << op);
            }
            const Json& want = step.at("state");
            CHECK(view.scale() == want.at("scale").get<double>());
            CHECK(view.zoom_kept() == want.at("kept").get<bool>());
            CHECK(view.scroll_x() == want.at("scroll")[0].get<int>());
            CHECK(view.scroll_y() == want.at("scroll")[1].get<int>());
            CHECK(view.scroll_max_x() == want.at("max")[0].get<int>());
            CHECK(view.scroll_max_y() == want.at("max")[1].get<int>());
            CHECK(view.canvas_width() == want.at("canvas")[0].get<int>());
            CHECK(view.canvas_height() == want.at("canvas")[1].get<int>());
            CHECK(view.canvas_x() == want.at("at")[0].get<int>());
            CHECK(view.canvas_y() == want.at("at")[1].get<int>());
            CHECK(view.owed()[0] ==
                  Catch::Approx(want.at("owed")[0].get<double>()).margin(1e-9));
            CHECK(view.owed()[1] ==
                  Catch::Approx(want.at("owed")[1].get<double>()).margin(1e-9));
            CHECK(view.arrow_half_px() ==
                  Catch::Approx(want.at("arrow").get<double>()).epsilon(1e-12));
            const Json& probes = step.at("probes");
            for (size_t i = 0; i < probes.size(); ++i) {
                const double x = probes[i][0].get<double>();
                const double y = probes[i][1].get<double>();
                const Json& point = want.at("points")[i];
                const auto [sx, sy] = view.to_snippet(x, y);
                CHECK(sx == point[0].get<double>());
                CHECK(sy == point[1].get<double>());
                const auto pixel = view.to_pixel(x, y);
                CHECK(pixel[0] == point[2].get<int>());
                CHECK(pixel[1] == point[3].get<int>());
                CHECK(view.in_frame(x, y) == point[4].get<bool>());
            }
            ++steps;
        }
    }
    CHECK(steps > 2000);
}

TEST_CASE("Brightness and contrast as the Python app works them",
          "[single_view]") {
    for (const Json& item : cases().at("adjust")) {
        raster::RgbImage picture;
        picture.width = item.at("w").get<int>();
        picture.height = item.at("h").get<int>();
        for (const Json& value : item.at("rgb")) {
            picture.rgb.push_back(value.get<std::uint8_t>());
        }
        const int brightness = item.at("brightness").get<int>();
        const int contrast = item.at("contrast").get<int>();
        INFO("brightness " << brightness << " contrast " << contrast);
        const raster::RgbImage out =
            apply_display_adjust(picture, brightness, contrast);
        std::vector<int> got(out.rgb.begin(), out.rgb.end());
        CHECK(got == item.at("out").get<std::vector<int>>());
        CHECK(out.width == picture.width);
        CHECK(out.height == picture.height);
    }
}

TEST_CASE("The snippet's frame in a context window, and the fitted scale",
          "[single_view]") {
    for (const Json& item : cases().at("frames")) {
        const auto window = item.at("window").get<std::vector<int>>();
        const auto image = item.at("image").get<std::vector<int>>();
        const raster::Window got = frame_in_window(
            item.at("px").get<double>(), item.at("py").get<double>(),
            item.at("size").get<int>(), image[0], image[1],
            raster::Window{window[0], window[1], window[2], window[3]});
        const auto want = item.at("frame").get<std::vector<int>>();
        INFO(item.dump());
        CHECK(got == raster::Window{want[0], want[1], want[2], want[3]});
    }
    for (const auto& [size, scale] : cases().at("scales").items()) {
        CHECK(display_scale(std::stoi(size)) == scale.get<int>());
    }
    CHECK(shown_size(224, 1) == 224);
    CHECK(shown_size(224, 3) == 672);
    CHECK(shown_size(1024, 3) == 2048);
    CHECK(context_room(1024));
    CHECK_FALSE(context_room(1025));
}
