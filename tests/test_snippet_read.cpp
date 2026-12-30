// Snippets and hover snippets against the pictures the Python app reads
// from the same images (tests/oracle/make_snippet_read_fixtures.py). The
// images are written here from the fixture's recipes; a picture is told by
// its shape, the SHA-256 of its bytes and a few of its pixels.
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include "core/display_settings.h"
#include "core/paths.h"
#include "core/sha256.h"
#include "json_compare.h"
#include "raster/affine.h"
#include "raster/hover_snippet.h"
#include "raster/snippet_read.h"
#include "raster/source.h"
#include "raster_fixture.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using raster::ReadResult;
using raster::RgbImage;
using raster::Source;
using raster::Window;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/snippet_read";

const Json& cases() {
    static const Json loaded = read_json(kFixtures + "/cases.json");
    return loaded;
}

// The bytes of the warped hover snippets, one after another.
const std::string& expected_bytes() {
    static const std::string bytes = [] {
        std::ifstream in(from_utf8(kFixtures + "/expected.bin"),
                         std::ios::binary);
        std::ostringstream buffer;
        buffer << in.rdbuf();
        return buffer.str();
    }();
    return bytes;
}

const std::string& folder() {
    static const std::string made = [] {
        const std::string src = work_folder("snippet/src");
        for (const Json& image : cases()["images"]) {
            write_image(image["recipe"], src);
        }
        std::ofstream junk(from_utf8(src + "/junk.tif"), std::ios::binary);
        junk << "not a TIFF at all";
        return src;
    }();
    return made;
}

std::string path_of(const std::string& name) { return folder() + "/" + name; }

// The images of one test, each opened once and closed when the test ends.
class Sources {
public:
    // Null for a file that is no image.
    Source* get(const std::string& name) {
        auto found = open_.find(name);
        if (found == open_.end()) {
            found = open_.emplace(name, Source::open(path_of(name))).first;
        }
        return found->second.get();
    }

private:
    std::map<std::string, std::unique_ptr<Source>> open_;
};

std::string digest_of(const RgbImage& picture) {
    return sha256_hex(std::string_view(
        reinterpret_cast<const char*>(picture.rgb.data()),
        picture.rgb.size()));
}

// What is wrong with a picture, "" when it is the one Python read.
std::string wrong_with(ReadResult result, const RgbImage& picture,
                       const Json& expected) {
    if (expected["shape"].is_null()) {
        return result == ReadResult::Drawn ? "a picture where Python has none"
                                           : "";
    }
    const int height = expected["shape"][0].get<int>();
    const int width = expected["shape"][1].get<int>();
    if (height == 0 || width == 0) {
        // Python's picture without a pixel is no picture here.
        return result == ReadResult::Empty ? "" : "not Empty";
    }
    if (result != ReadResult::Drawn) return "no picture";
    if (picture.width != width || picture.height != height) {
        return "is " + std::to_string(picture.width) + " x " +
               std::to_string(picture.height) + ", not " +
               std::to_string(width) + " x " + std::to_string(height);
    }
    if (picture.rgb.size() != static_cast<size_t>(width) * height * 3) {
        return "holds the wrong number of bytes";
    }
    const std::pair<int, int> spots[] = {
        {0, 0},
        {height / 2, width / 2},
        {height - 1, width - 1},
        {height / 3, (2 * width) / 3}};
    for (size_t i = 0; i < 4 && i < expected["samples"].size(); ++i) {
        const std::uint8_t* pixel =
            picture.at(spots[i].second, spots[i].first);
        const Json mine = {pixel[0], pixel[1], pixel[2]};
        if (mine != expected["samples"][i]) {
            return "pixel at row " + std::to_string(spots[i].first) +
                   ", column " + std::to_string(spots[i].second) + " is " +
                   mine.dump() + ", not " + expected["samples"][i].dump();
        }
    }
    if (digest_of(picture) != expected["sha256"].get<std::string>()) {
        return "pixels differ";
    }
    return "";
}

std::string title(const Json& entry) {
    Json shown = entry;
    for (const char* key : {"sha256", "samples", "pixels", "offset",
                            "length"}) {
        shown.erase(key);
    }
    return shown.dump();
}

double number_of(const Json& value) {
    if (value.is_string()) {
        const std::string text = value.get<std::string>();
        if (text == "nan") return std::numeric_limits<double>::quiet_NaN();
        return text == "inf" ? std::numeric_limits<double>::infinity()
                             : -std::numeric_limits<double>::infinity();
    }
    return value.get<double>();
}

bool same_number(double mine, double theirs) {
    return (std::isnan(mine) && std::isnan(theirs)) || mine == theirs;
}

// What is wrong with a bilinear hover snippet, "" when it is the image
// turned onto the map: every pixel worked out here from its place in the
// file, not by GDAL's warp.
//
// The Python app's pictures cannot tell for an image that lies at an angle.
// Its GDAL (3.12) takes the turn for a shrinking, by the upright box around
// the turned square, and averages over more pixels than it should; 3.13
// does not, and its picture is the sharper one.
//
// The warp may place a pixel an eighth of a pixel off (kWarpTolerance in
// raster/hover_snippet.cpp), so a value is right when it lies between those
// found that far around its place, give or take one for the rounding.
std::string wrong_turn(Source& source, const std::string& path,
                       const Json& entry, const RgbImage& picture) {
    const raster::MapOrientedPlan plan = raster::plan_map_oriented_snippet(
        source, entry["x"].get<double>(), entry["y"].get<double>(),
        entry["size"].get<int>());
    if (plan.as_it_lies) return "is not turned";
    if (picture.width != plan.size || picture.height != plan.size) {
        return "has not the planned size";
    }
    RgbImage part;
    if (raster::read_display_window(
            source, plan.window, DisplaySettings::from_json(entry["settings"]),
            part) != ReadResult::Drawn) {
        return "its part of the file cannot be read";
    }
    GDALDatasetUniquePtr file(
        GDALDataset::Open(path.c_str(), GDAL_OF_RASTER));
    if (!file || file->GetSpatialRef() == nullptr) return "no system";
    OGRSpatialReference own(*file->GetSpatialRef());
    OGRSpatialReference map;
    if (map.importFromEPSG(3857) != OGRERR_NONE) return "no map system";
    own.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    map.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    const std::unique_ptr<OGRCoordinateTransformation> to_file(
        OGRCreateCoordinateTransformation(&map, &own));
    const auto to_part = raster::affine_inverse(plan.source_transform);
    if (!to_file || !to_part) return "no way back to the file";
    // Where a place in the picture is in the part, in pixels counted from
    // the middle of the first one.
    const auto place = [&](double column, double row, double& x, double& y) {
        double east = 0.0;
        double north = 0.0;
        raster::affine_apply(plan.output_transform, column, row, east, north);
        if (!to_file->Transform(1, &east, &north)) return false;
        // A file may be written across 180 degrees, on either side of it.
        if (own.IsGeographic()) {
            east += 360.0 *
                    std::round((plan.source_transform[2] - east) / 360.0);
        }
        raster::affine_apply(*to_part, east, north, x, y);
        x -= 0.5;
        y -= 0.5;
        return true;
    };
    // Pixels that are longer one way than the other are shrunk that way:
    // from two to one on, the read averages over what goes into a pixel.
    double at[3][2];
    const double middle = plan.size / 2.0;
    if (!place(middle, middle, at[0][0], at[0][1]) ||
        !place(middle + 1.0, middle, at[1][0], at[1][1]) ||
        !place(middle, middle + 1.0, at[2][0], at[2][1])) {
        return "its middle has no place in the file";
    }
    double across = std::hypot(at[1][0] - at[0][0], at[1][1] - at[0][1]);
    double down = std::hypot(at[2][0] - at[0][0], at[2][1] - at[0][1]);
    if (across < 2.0 && down < 2.0) across = down = 1.0;
    across = std::max(1.0, across);
    down = std::max(1.0, down);
    // How wide it averages GDAL measures all over the picture, not in the
    // middle alone: one more for that.
    const double slack = across > 1.0 || down > 1.0 ? 2.0 : 1.0;
    const auto value = [&](double x, double y, int band) {
        double sum = 0.0;
        double weights = 0.0;
        const int last_row = std::min(
            part.height - 1, static_cast<int>(std::floor(y + down)));
        const int last_column = std::min(
            part.width - 1, static_cast<int>(std::floor(x + across)));
        for (int r = std::max(0, static_cast<int>(std::ceil(y - down)));
             r <= last_row; ++r) {
            for (int c = std::max(0, static_cast<int>(std::ceil(x - across)));
                 c <= last_column; ++c) {
                const double weight = (1.0 - std::abs(c - x) / across) *
                                      (1.0 - std::abs(r - y) / down);
                sum += weight * part.at(c, r)[band];
                weights += weight;
            }
        }
        return weights > 0.0 ? sum / weights : 0.0;
    };
    constexpr double kOff = 0.125;
    // The places to look at one way: as far off as may be, and the middle of
    // a pixel in between, where the values have their peaks.
    const auto around = [](double where) {
        return std::array<double, 3>{
            where - kOff, where + kOff,
            std::clamp(std::round(where), where - kOff, where + kOff)};
    };
    int looked_at = 0;
    for (int row = 0; row < plan.size; ++row) {
        for (int column = 0; column < plan.size; ++column) {
            double x = 0.0;
            double y = 0.0;
            if (!place(column + 0.5, row + 0.5, x, y)) continue;
            const std::uint8_t* pixel = picture.at(column, row);
            const bool beyond = x < -1.0 || y < -1.0 || x > part.width ||
                                y > part.height;
            // On the edge itself it is GDAL's to say what is inside.
            if (!beyond && (x < kOff || y < kOff ||
                            x > part.width - 1 - kOff ||
                            y > part.height - 1 - kOff)) {
                continue;
            }
            ++looked_at;
            for (int band = 0; band < 3; ++band) {
                double low = beyond ? 0.0 : 255.0;
                double high = 0.0;
                if (!beyond) {
                    for (const double near_x : around(x)) {
                        for (const double near_y : around(y)) {
                            const double found = value(near_x, near_y, band);
                            low = std::min(low, found);
                            high = std::max(high, found);
                        }
                    }
                }
                if (pixel[band] < low - slack || pixel[band] > high + slack) {
                    return "row " + std::to_string(row) + ", column " +
                           std::to_string(column) + ", band " +
                           std::to_string(band) + " is " +
                           std::to_string(pixel[band]) + ", not " +
                           std::to_string(low) + " to " +
                           std::to_string(high);
                }
            }
        }
    }
    return looked_at > 0 ? "" : "nothing of it could be looked at";
}

// GDAL's name for numpy's.
std::string gdal_name(const std::string& dtype) {
    static const std::map<std::string, std::string> names = {
        {"uint8", "Byte"},     {"uint16", "UInt16"},   {"int16", "Int16"},
        {"float32", "Float32"}, {"float64", "Float64"}};
    return names.at(dtype);
}

}  // namespace

TEST_CASE("The snippet test images are the ones the oracle wrote",
          "[snippet_read][images]") {
    for (const Json& image : cases()["images"]) {
        const std::string name = image["recipe"]["name"].get<std::string>();
        INFO(name);
        CHECK(differences(describe(path_of(name)), image["describe"]) == "");
    }
}

TEST_CASE("A label's snippet is the picture the Python app reads",
          "[snippet_read][snippet]") {
    Sources sources;
    int drawn = 0;
    int none = 0;
    for (const Json& entry : cases()["snippets"]) {
        INFO(title(entry));
        const DisplaySettings settings =
            DisplaySettings::from_json(entry["settings"]);
        Source* source = sources.get(entry["image"].get<std::string>());
        RgbImage picture;
        ReadResult result = ReadResult::Failed;
        if (source != nullptr) {
            result = raster::read_label_snippet(
                *source, entry["x"].get<double>(), entry["y"].get<double>(),
                entry["size"].get<int>(), settings, picture);
        }
        CHECK(wrong_with(result, picture, entry) == "");
        if (result != ReadResult::Drawn) CHECK(picture.rgb.empty());
        (result == ReadResult::Drawn ? drawn : none) += 1;
    }
    CHECK(drawn > 50);
    CHECK(none > 10);
}

TEST_CASE("A window of an image is the picture the Python app reads",
          "[snippet_read][window]") {
    Sources sources;
    for (const Json& entry : cases()["windows"]) {
        INFO(title(entry));
        const DisplaySettings settings =
            DisplaySettings::from_json(entry["settings"]);
        const Json& w = entry["window"];
        const Window window = {w[0].get<int>(), w[1].get<int>(),
                               w[2].get<int>(), w[3].get<int>()};
        Source* source = sources.get(entry["image"].get<std::string>());
        RgbImage picture;
        ReadResult result = ReadResult::Failed;
        std::string error;
        if (source != nullptr) {
            result = raster::read_display_window(*source, window, settings,
                                                 picture, &error);
        }
        CHECK(wrong_with(result, picture, entry) == "");
        if (source != nullptr && result == ReadResult::Failed) {
            CHECK(error != "");
        }
    }
}

TEST_CASE("Why there is no snippet: nothing there, or nothing read",
          "[snippet_read][snippet]") {
    Sources sources;
    RgbImage picture;
    std::string error;
    // Every pixel no data: by a nodata value, by a mask, by a colour
    // table's nodata.
    CHECK(raster::read_label_snippet(*sources.get("holes8.tif"), 25.0, 20.0,
                                     32, DisplaySettings(), picture,
                                     &error) == ReadResult::Empty);
    CHECK(error == "");
    CHECK(raster::read_label_snippet(*sources.get("mask8.tif"), 40.0, 20.0,
                                     32, DisplaySettings(), picture) ==
          ReadResult::Empty);
    CHECK(raster::read_label_snippet(*sources.get("palette.tif"), 12.0, 10.0,
                                     16, DisplaySettings(), picture) ==
          ReadResult::Empty);
    // No size, and a window with none of the image in it.
    CHECK(raster::read_label_snippet(*sources.get("rgb8.tif"), 60.0, 50.0, 0,
                                     DisplaySettings(), picture, &error) ==
          ReadResult::Empty);
    CHECK(raster::read_label_snippet(*sources.get("rgb8.tif"), 60.0, 50.0,
                                     -8, DisplaySettings(), picture) ==
          ReadResult::Empty);
    CHECK(raster::read_display_window(*sources.get("rgb8.tif"),
                                      {120, 0, 10, 10}, DisplaySettings(),
                                      picture) == ReadResult::Empty);
    CHECK(raster::read_display_window(*sources.get("rgb8.tif"),
                                      {-30, -30, 20, 20}, DisplaySettings(),
                                      picture) == ReadResult::Empty);
    CHECK(error == "");
    CHECK(picture.rgb.empty());
    // A window that leaves the image is cut to the part inside it.
    CHECK(raster::read_display_window(*sources.get("rgb8.tif"),
                                      {100, 90, 40, 40}, DisplaySettings(),
                                      picture) == ReadResult::Drawn);
    CHECK(picture.width == 20);
    CHECK(picture.height == 10);
}

TEST_CASE("The reads by path use the thread's own handle on the file",
          "[snippet_read][snippet]") {
    const DisplaySettings settings;
    for (const Json& entry : cases()["snippets"]) {
        const std::string name = entry["image"].get<std::string>();
        if (name != "missing.tif" && name != "junk.tif" &&
            name != "u16.tif") {
            continue;
        }
        if (!DisplaySettings::from_json(entry["settings"]).is_default()) {
            continue;
        }
        INFO(title(entry));
        RgbImage picture;
        std::string error;
        const ReadResult result = raster::read_label_snippet(
            path_of(name), entry["x"].get<double>(), entry["y"].get<double>(),
            entry["size"].get<int>(), settings, picture, &error);
        CHECK(wrong_with(result, picture, entry) == "");
        if (name != "u16.tif") {
            CHECK(result == ReadResult::Failed);
            CHECK(error != "");
        }
    }
    RgbImage picture;
    CHECK(raster::read_display_window(path_of("missing.tif"), {0, 0, 10, 10},
                                      settings, picture) ==
          ReadResult::Failed);
    CHECK(!raster::read_label_window_raw(path_of("junk.tif"), 10.0, 10.0, 32));
    CHECK(!raster::read_image_overview(path_of("missing.tif"), settings));
    CHECK(raster::read_map_oriented_snippet(path_of("missing.tif"), 10.0,
                                            10.0, 40, settings, picture) ==
          ReadResult::Failed);
    CHECK(raster::read_hover_snippet(path_of("junk.tif"), 10.0, 10.0, 40,
                                     settings, true, picture) ==
          ReadResult::Failed);

    const Json& first = cases()["overviews"][0];
    const auto overview = raster::read_image_overview(
        path_of(first["image"].get<std::string>()),
        DisplaySettings::from_json(first["settings"]));
    REQUIRE(overview);
    CHECK(wrong_with(ReadResult::Drawn, overview->picture, first) == "");

    const Json& hover = cases()["hover"][0];
    CHECK(raster::read_hover_snippet(
              path_of(hover["image"].get<std::string>()),
              hover["x"].get<double>(), hover["y"].get<double>(),
              hover["size"].get<int>(),
              DisplaySettings::from_json(hover["settings"]), true,
              picture) == ReadResult::Drawn);
    Sources sources;
    RgbImage by_source;
    CHECK(raster::read_hover_snippet(
              *sources.get(hover["image"].get<std::string>()),
              hover["x"].get<double>(), hover["y"].get<double>(),
              hover["size"].get<int>(),
              DisplaySettings::from_json(hover["settings"]), true,
              by_source) == ReadResult::Drawn);
    CHECK(picture.width == by_source.width);
    CHECK(picture.height == by_source.height);
    CHECK(picture.rgb == by_source.rgb);

    // The handles go before the images do.
    raster::release_thread_sources();
    raster::thread_source(path_of("missing.tif"));
}

TEST_CASE("A snippet's raw values are the file's own",
          "[snippet_read][raw]") {
    Sources sources;
    for (const Json& entry : cases()["raw"]) {
        INFO(title(entry));
        Source* source = sources.get(entry["image"].get<std::string>());
        std::optional<raster::RawWindow> raw;
        if (source != nullptr) {
            raw = raster::read_label_window_raw(
                *source, entry["x"].get<double>(), entry["y"].get<double>(),
                entry["size"].get<int>());
        }
        if (entry["frame"].is_null() || entry["frame"][2] == 0 ||
            entry["frame"][3] == 0) {
            // Python's values of a window without a pixel are none here.
            CHECK(!raw);
            continue;
        }
        REQUIRE(raw);
        const Json frame = {raw->frame.x, raw->frame.y, raw->frame.width,
                            raw->frame.height};
        CHECK(frame == entry["frame"]);
        CHECK(raw->bands == entry["bands"].get<int>());
        CHECK(raw->dtype == gdal_name(entry["dtype"].get<std::string>()));
        if (entry["nodata"].is_null()) {
            CHECK(!raw->nodata);
        } else {
            REQUIRE(raw->nodata);
            CHECK(same_number(*raw->nodata, number_of(entry["nodata"])));
        }
        const size_t count =
            static_cast<size_t>(raw->frame.width) * raw->frame.height;
        REQUIRE(raw->values.size() == count * raw->bands);
        const std::pair<int, int> spots[] = {
            {0, 0},
            {raw->frame.height / 2, raw->frame.width / 2},
            {raw->frame.height - 1, raw->frame.width - 1},
            {raw->frame.height / 3, (2 * raw->frame.width) / 3}};
        for (int band = 1; band <= raw->bands; ++band) {
            INFO("band " << band);
            CHECK(digest(raw->band(band), count, "float64") ==
                  entry["pixels"][band - 1].get<std::string>());
            for (size_t i = 0; i < 4; ++i) {
                const double mine =
                    raw->band(band)[static_cast<size_t>(spots[i].first) *
                                        raw->frame.width +
                                    spots[i].second];
                CHECK(same_number(
                    mine, number_of(entry["samples"][i][band - 1])));
            }
        }
    }
}

TEST_CASE("The picture of a whole image is the one the Python app reads",
          "[snippet_read][overview]") {
    Sources sources;
    for (const Json& entry : cases()["overviews"]) {
        INFO(title(entry));
        const auto overview = raster::read_image_overview(
            *sources.get(entry["image"].get<std::string>()),
            DisplaySettings::from_json(entry["settings"]),
            entry["max_side"].get<int>());
        REQUIRE(overview);
        CHECK(overview->factor == entry["factor"].get<double>());
        CHECK(wrong_with(ReadResult::Drawn, overview->picture, entry) == "");
    }
    CHECK(raster::kOverviewSide ==
          cases()["constants"]["overview_side"].get<int>());
    std::string error;
    CHECK(!raster::read_image_overview(*sources.get("rgb8.tif"),
                                       DisplaySettings(), 0, &error));
    CHECK(error != "");
}

TEST_CASE("The hover snippet is planned as the Python app plans it",
          "[snippet_read][hover]") {
    WINDOWS_MATHS();
    Sources sources;
    int planned = 0;
    for (const Json& entry : cases()["hover"]) {
        INFO(title(entry));
        Source* source = sources.get(entry["image"].get<std::string>());
        if (source == nullptr) {
            CHECK(entry["shape"].is_null());
            continue;
        }
        const raster::MapOrientedPlan plan = raster::plan_map_oriented_snippet(
            *source, entry["x"].get<double>(), entry["y"].get<double>(),
            entry["size"].get<int>());
        CHECK(plan.as_it_lies == entry["as_it_lies"].get<bool>());
        if (plan.as_it_lies || entry["read"].is_null()) continue;
        ++planned;
        const Json window = {plan.window.x, plan.window.y, plan.window.width,
                             plan.window.height};
        CHECK(window == entry["read"]);
        if (entry["source_transform"].is_null()) continue;
        // Nothing but whole numbers of pixels goes into the file's side.
        for (size_t i = 0; i < 6; ++i) {
            CHECK(plan.source_transform[i] ==
                  entry["source_transform"][i].get<double>());
        }
        // The map's side comes out of PROJ, in each program its own build.
        for (size_t i = 0; i < 6; ++i) {
            const double theirs = entry["output_transform"][i].get<double>();
            INFO("output transform " << i << ": " << plan.output_transform[i]
                                     << " and " << theirs);
            CHECK(plan.output_transform[i] == theirs);
        }
        CHECK(plan.size == entry["shape"][0].get<int>());
    }
    CHECK(planned > 30);
}

TEST_CASE("The hover snippet is the Python app's, or the exact turn",
          "[snippet_read][hover]") {
    Sources sources;
    int warped = 0;
    int same = 0;
    for (const Json& entry : cases()["hover"]) {
        INFO(title(entry));
        const DisplaySettings settings =
            DisplaySettings::from_json(entry["settings"]);
        Source* source = sources.get(entry["image"].get<std::string>());
        RgbImage picture;
        ReadResult result = ReadResult::Failed;
        if (source != nullptr) {
            result = raster::read_map_oriented_snippet(
                *source, entry["x"].get<double>(), entry["y"].get<double>(),
                entry["size"].get<int>(), settings, picture);
        }
        const std::string wrong = wrong_with(result, picture, entry);
        const bool bilinear =
            !entry["resampling"].is_null() && entry["resampling"] == "bilinear";
        same += wrong.empty();
        if (!wrong.empty() && bilinear && result == ReadResult::Drawn) {
            INFO("Python's: " << wrong);
            CHECK(wrong_turn(*source,
                             path_of(entry["image"].get<std::string>()),
                             entry, picture) == "");
        } else if (wrong == "pixels differ" && entry.contains("offset")) {
            // How far apart, for the reader of a failure.
            const std::string_view theirs =
                std::string_view(expected_bytes())
                    .substr(entry["offset"].get<size_t>(),
                            entry["length"].get<size_t>());
            size_t differing = 0;
            int furthest = 0;
            for (size_t i = 0; i < theirs.size(); ++i) {
                const int apart =
                    std::abs(static_cast<int>(picture.rgb[i]) -
                             static_cast<int>(
                                 static_cast<std::uint8_t>(theirs[i])));
                differing += apart != 0;
                furthest = std::max(furthest, apart);
            }
            INFO(differing << " of " << theirs.size()
                           << " bytes differ, by up to " << furthest);
            CHECK(wrong == "");
        } else {
            CHECK(wrong == "");
        }
        if (!entry["resampling"].is_null()) {
            ++warped;
            CHECK((raster::paletted_band(settings, *source).has_value()
                       ? "nearest"
                       : "bilinear") == entry["resampling"]);
        }
    }
    CHECK(warped > 30);
    // Most are the Python app's to the byte: what is not turned.
    CHECK(same > 25);

    // The check is a sharp one: the Python app's own picture of a turned
    // image, averaged over too much, does not pass it.
    const Json& turned = cases()["hover"][0];
    RgbImage theirs;
    theirs.width = turned["shape"][1].get<int>();
    theirs.height = turned["shape"][0].get<int>();
    const std::string bytes = expected_bytes().substr(
        turned["offset"].get<size_t>(), turned["length"].get<size_t>());
    theirs.rgb.assign(bytes.begin(), bytes.end());
    const std::string name = turned["image"].get<std::string>();
    CHECK(wrong_turn(*sources.get(name), path_of(name), turned, theirs) != "");
}

TEST_CASE("The hover window is put beside the cursor, on the screen",
          "[snippet_read][hover]") {
    for (const Json& entry : cases()["places"]) {
        INFO(entry.dump());
        std::optional<raster::ScreenArea> screen;
        if (!entry["screen"].is_null()) {
            const Json& s = entry["screen"];
            screen = raster::ScreenArea{s[0].get<int>(), s[1].get<int>(),
                                        s[2].get<int>(), s[3].get<int>()};
        }
        const std::array<int, 2> place = raster::hover_place(
            entry["cursor"][0].get<int>(), entry["cursor"][1].get<int>(),
            entry["size"][0].get<int>(), entry["size"][1].get<int>(),
            screen);
        CHECK(Json(place) == entry["place"]);
    }
    CHECK(cases()["places"].size() > 10);
}

TEST_CASE("The hover snippet follows the switch and Waterfall",
          "[snippet_read][hover]") {
    Sources sources;
    Source& source = *sources.get("turned.tif");
    const Json& constants = cases()["constants"];
    CHECK(Json(raster::kHoverSizes) == constants["sizes"]);
    CHECK(raster::kDefaultHoverPx == constants["default"].get<int>());
    CHECK(raster::kHoverOffsetPx == constants["offset"].get<int>());
    CHECK(constants["size_key"] == raster::kHoverSizeKey);
    CHECK(constants["north_up_key"] == raster::kHoverNorthUpKey);
    int turned = 0;
    for (const Json& look : cases()["looks"]) {
        INFO(title(look));
        const bool oriented = raster::hover_oriented(
            look["north_up"].get<bool>(), look["raw_display"].get<bool>());
        CHECK(oriented == look["oriented"].get<bool>());
        CHECK(oriented == look["warped"].get<bool>());
        RgbImage picture;
        const ReadResult result = raster::read_hover_snippet(
            source, 70.0, 60.0, 40, DisplaySettings(), oriented, picture);
        if (oriented) {
            // The turned picture itself is looked at in the test above.
            RgbImage map_oriented;
            CHECK(result == ReadResult::Drawn);
            CHECK(raster::read_map_oriented_snippet(
                      source, 70.0, 60.0, 40, DisplaySettings(),
                      map_oriented) == ReadResult::Drawn);
            CHECK(picture.width == look["shape"][1].get<int>());
            CHECK(picture.height == look["shape"][0].get<int>());
            CHECK(picture.rgb == map_oriented.rgb);
        } else {
            CHECK(wrong_with(result, picture, look) == "");
        }
        turned += oriented;
    }
    CHECK(turned == 1);
}
