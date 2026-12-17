// Export > Sub-images against what the Python app wrote for the same
// images and labels (tests/oracle/make_subimage_export_fixtures.py). The
// images are written here from the fixture's recipes; every sub-image is
// compared by what it holds once read back.
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/canonical_path.h"
#include "core/paths.h"
#include "core/project.h"
#include "exactly.h"
#include "json_compare.h"
#include "raster/subimage_export.h"
#include "raster_fixture.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const Json& cases() {
    static const Json loaded =
        read_json(std::string(GEOLABELLER_FIXTURES) +
                  "/subimage_export/cases.json");
    return loaded;
}

std::string native(const std::string& text, bool doubled) {
    std::string out;
    for (const char c : text) {
        if (c == '/') {
            out += doubled ? "\\\\" : "\\";
        } else {
            out += c;
        }
    }
    return out;
}

struct World {
    std::string src;
    std::string out;
    Tokens put_in;      // a token to its folder
    Tokens taken_out;   // a folder, however it is written, to its token
};

const World& world() {
    static const World made = [] {
        World w;
        w.src = work_folder("subimage/src");
        w.out = work_folder("subimage/out");
        for (const Json& image : cases()["images"]) {
            write_image(image["recipe"], w.src);
        }
        std::ofstream junk(from_utf8(w.src + "/junk.tif"), std::ios::binary);
        junk << "not a TIFF at all";
        w.put_in = {{"{SRC}", w.src}, {"{OUT}", w.out}};
        for (const bool doubled : {true, false}) {
            for (const auto& [token, folder] : w.put_in) {
                w.taken_out.emplace_back(token, native(folder, doubled));
            }
        }
        for (const auto& pair : w.put_in) w.taken_out.push_back(pair);
        return w;
    }();
    return made;
}

std::string tokenised(const std::string& text) {
    return as_tokens(text, world().taken_out);
}

// The run's labels as a project: an image when its first label comes, in
// the order the labels are listed.
Project project_of(const Json& labels) {
    Project project;
    for (const Json& entry : labels) {
        const std::string path = canonical_path(
            with_tokens(entry["image"].get<std::string>(), world().put_in));
        ImageEntry& image = project.add_image(path, stem(path));
        Label label;
        label.id = entry["id"].get<LabelId>();
        label.class_name = entry["class_name"].get<std::string>();
        label.pixel_x = entry["pixel_x"].get<double>();
        label.pixel_y = entry["pixel_y"].get<double>();
        label.object_id = entry["object_id"].get<std::string>();
        label.review = entry["review"].get<std::string>();
        image.labels.push_back(label);
    }
    return project;
}

}  // namespace

TEST_CASE("The sub-image test images are the ones the oracle wrote",
          "[subimage_export][images]") {
    const World& w = world();
    for (const Json& image : cases()["images"]) {
        const std::string name = image["recipe"]["name"].get<std::string>();
        INFO(name);
        CHECK(differences(describe(w.src + "/" + name), image["describe"]) ==
              "");
    }
}

TEST_CASE("The sub-image export asks and says what the Python one does",
          "[subimage_export][text]") {
    const Json& texts = cases()["texts"];
    namespace text = raster::subimage_text;
    CHECK(texts["no_labels"]["title"] == text::kNoLabelsTitle);
    CHECK(texts["no_labels"]["text"] == text::kNoLabels);
    CHECK(texts["size"]["title"] == text::kSizeTitle);
    CHECK(texts["size"]["label"] == text::kSizeLabel);
    CHECK(texts["size"]["value"].get<double>() == text::kSizeDefault);
    CHECK(texts["size"]["min"].get<double>() == text::kSizeMin);
    CHECK(texts["size"]["max"].get<double>() == text::kSizeMax);
    CHECK(texts["size"]["decimals"].get<int>() == text::kSizeDecimals);
    CHECK(texts["folder_title"] == text::kFolderTitle);
    CHECK(texts["progress"][0] == text::kProgress);
    CHECK(texts["progress"][1] == text::kCancel);
    CHECK(raster::subimage_label_count(Project()) == 0);
}

TEST_CASE("A part of an image keeps the image's own transform",
          "[subimage_export][plan]") {
    const raster::Affine plain = {0.5, 0.0, 500000.0, 0.0, -0.5, 4650000.0};
    const raster::Affine moved = raster::window_transform(plain, 12.0, 30.0);
    CHECK(moved == raster::Affine{0.5, 0.0, 500006.0, 0.0, -0.5, 4649985.0});
    CHECK(raster::window_transform(plain, 0.0, 0.0) == plain);
}

TEST_CASE("Every label gets the sub-image the Python app cuts for it",
          "[subimage_export][export]") {
    WINDOWS_MESSAGES();
    const World& w = world();
    for (const Json& run : cases()["runs"]) {
        const std::string name = run["name"].get<std::string>();
        INFO(name);
        const std::string folder =
            w.out + "/" + run["folder"].get<std::string>();
        std::filesystem::create_directories(from_utf8(folder));
        const Project project = project_of(run["labels"]);
        const int cancel_at =
            run["cancel_at"].is_null() ? -1 : run["cancel_at"].get<int>();
        Json reported = Json::array();
        int total_told = -1;
        const raster::SubimageResult result = raster::export_subimages(
            project, run["size"].get<double>(), folder,
            [&](int index, int total) {
                total_told = total;
                if (cancel_at >= 0 && index >= cancel_at) return false;
                reported.push_back(index);
                return true;
            });
        // Python's progress window is told each label's place, then the
        // number of labels when it is over; a cancelled export closes it
        // instead (2.11.7).
        if (!result.cancelled) {
            reported.push_back(raster::subimage_label_count(project));
        }
        CHECK(differences(reported, run["progress"]) == "");
        CHECK(raster::subimage_label_count(project) ==
              run["progress_made"][3].get<int>());
        if (!run["labels"].empty()) {
            CHECK(total_told == raster::subimage_label_count(project));
        }
        CHECK(result.cancelled == (cancel_at >= 0));
        CHECK(tokenised(raster::subimage_summary_text(result, folder)) ==
              run["message"].get<std::string>());
        CHECK(raster::subimage_summary_is_warning(result) ==
              (run["kind"] == "warning"));
        CHECK(run["title"] == raster::subimage_summary_title(result));
        if (!run["note"].is_null()) {
            // With no errors the status bar says the same.
            CHECK(result.errors.empty());
            CHECK(run["note"] == run["message"]);
        }
        CHECK(files_under(folder) ==
              run["left"].get<std::vector<std::string>>());
        int described = 0;
        for (const auto& file : run["files"].items()) {
            INFO(file.key());
            const std::string path = folder + "/" + file.key();
            REQUIRE(std::filesystem::is_regular_file(from_utf8(path)));
            CHECK(differences(describe(path), file.value()) == "");
            ++described;
        }
        CHECK(result.exported == described);
    }
}

TEST_CASE("A label's sub-image is planned before a pixel is read",
          "[subimage_export][plan]") {
    // The plan alone, on the numbers of p100.tif: 400 x 400, one metre a
    // pixel, UTM 18N.
    const raster::Affine transform = {1.0, 0.0, 520000.0,
                                      0.0, -1.0, 4650000.0};
    CrsKey crs;
    crs.epsg = 32618;
    Label label;
    label.id = 7;
    label.class_name = "ship";
    label.object_id = "abc";
    label.pixel_x = 200.5;
    label.pixel_y = 200.5;
    const raster::SubimagePlan plan = raster::plan_subimage(
        "D:/in/p100.tif", label, 400, 400, transform, crs, 10.0, "C:/out");
    REQUIRE(plan.ok());
    CHECK(plan.full_width == 10);
    CHECK(plan.full_height == 10);
    CHECK(plan.window.x == 195);
    CHECK(plan.window.y == 195);
    CHECK(plan.window.width == 10);
    CHECK(plan.window.height == 10);
    CHECK(plan.transform ==
          raster::Affine{1.0, 0.0, 520195.0, 0.0, -1.0, 4649805.0});
    CHECK(plan.folder == "C:/out/ship");
    CHECK(plan.path == "C:/out/ship/abc_000007.tif");

    // A class with a path of its own goes where Python's Path() puts it.
    label.class_name = "D:/elsewhere";
    label.id = -3;
    const raster::SubimagePlan away = raster::plan_subimage(
        "D:/in/p100.tif", label, 400, 400, transform, crs, 10.0, "C:/out");
    CHECK(away.path == "D:/elsewhere/abc_-00003.tif");

    // No coordinate system to measure the ground in.
    const raster::SubimagePlan blind = raster::plan_subimage(
        "D:/in/p100.tif", label, 400, 400, transform, CrsKey(), 10.0,
        "C:/out");
    CHECK(blind.error == "Label -3: could not determine pixel resolution");
    const raster::GroundResolution none =
        raster::ground_res_per_pixel(transform, CrsKey(), 200, 200);
    CHECK(none.x == 0.0);
    CHECK(none.y == 0.0);
}
