// Re-seating labels on imagery whose files changed size, against the
// Python app's app/reseat.py (tests/oracle/make_reseat_fixtures.py made the
// fixtures).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "core/file_header.h"
#include "core/json.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "core/reseat.h"
#include "json_compare.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using Catch::Matchers::WithinAbs;

namespace {

const std::string kFixtures = std::string(GEOLABELLER_FIXTURES) + "/reseat/";

// A label placed by its latitude and longitude goes through PROJ, and the
// Python app's build of PROJ is not this one: the two agree to about a
// billionth of a pixel. Everything else - which tier, the offset, what a
// shift moves and drops, every sentence - is compared exactly; the oracle
// keeps every placed label a thousandth of a pixel clear of any edge that
// would turn an answer.
constexpr double kPlacedTolerancePx = 1e-6;

const Json& fixture() {
    static const Json data = read_json(kFixtures + "cases.json");
    return data;
}

std::optional<std::array<double, 6>> six(const Json& value) {
    if (value.is_null()) return std::nullopt;
    std::array<double, 6> out{};
    for (size_t i = 0; i < 6; ++i) out[i] = value[i].get<double>();
    return out;
}

CrsKey crs_of(const Json& value) {
    CrsKey key;
    if (value.is_null()) return key;
    if (value.contains("epsg")) {
        key.epsg = value["epsg"].get<int>();
    } else {
        key.wkt = value["wkt"].get<std::string>();
    }
    return key;
}

// The header as the file holds it: what a HeaderReader returns.
std::optional<FileHeader> as_read(const Json& header) {
    if (header.is_null()) return std::nullopt;
    FileHeader out;
    out.width = header["width"].get<int>();
    out.height = header["height"].get<int>();
    out.affine = six(header["affine"]);
    out.crs = crs_of(header["crs"]);
    return out;
}

// And as a plan takes it: an identity transform is no georeferencing.
std::optional<FileHeader> header_for(const Json& header) {
    const std::optional<FileHeader> read = as_read(header);
    if (!read) return std::nullopt;
    return header_of(read->width, read->height, read->affine, read->crs);
}

using Projects = std::map<std::string, Project>;

Projects load_projects() {
    Projects projects;
    for (const Json& name : fixture()["projects"]) {
        const std::string text = name.get<std::string>();
        projects.emplace(text, load_project(from_utf8(
                                   kFixtures + "projects/" + text +
                                   ".geolabel")));
    }
    return projects;
}

const ImageEntry& image_of(const Projects& projects, const Json& one) {
    const Project& project = projects.at(one["project"].get<std::string>());
    const ImageEntry* image = project.image(one["image"].get<std::string>());
    REQUIRE(image != nullptr);
    return *image;
}

// Every case's plan, by the case's name.
std::map<std::string, ReseatPlan> plan_all(const Projects& projects) {
    std::map<std::string, ReseatPlan> plans;
    for (const Json& one : fixture()["cases"]) {
        plans.emplace(one["name"].get<std::string>(),
                      plan_reseat(image_of(projects, one),
                                  header_for(one["header"])));
    }
    return plans;
}

std::vector<ReseatPlan> chosen(const std::map<std::string, ReseatPlan>& plans,
                               const Json& set) {
    std::vector<ReseatPlan> out;
    for (const Json& name : set["cases"]) {
        out.push_back(plans.at(name.get<std::string>()));
        for (const Json& declined : set["declined"]) {
            if (declined == name) out.back().decline();
        }
    }
    return out;
}

Project one_image_project() {
    Project project;
    ImageEntry& image =
        project.add_image("D:/reseat/a.tif", "a", "reseat", 200, 120);
    image.affine = std::array<double, 6>{0.5, 0.0, 500000.0,
                                         0.0, -0.5, 4650000.0};
    image.crs_epsg = 32618;
    for (const auto& [x, y] : {std::pair{100.0, 60.0}, std::pair{20.0, 30.0}}) {
        const auto place = image.pixel_to_latlon(x, y);
        REQUIRE(place);
        project.add_label("vessel", x, y, place->lon, place->lat, "a",
                          "reseat", "D:/reseat/a.tif");
    }
    return project;
}

FileHeader utm_header(int width, int height, std::array<double, 6> affine) {
    FileHeader header;
    header.width = width;
    header.height = height;
    header.affine = affine;
    header.crs.epsg = 32618;
    return header;
}

}  // namespace

TEST_CASE("Each file gets the plan the Python app makes for it", "[reseat]") {
    const Projects projects = load_projects();
    const Json& cases = fixture()["cases"];
    REQUIRE(cases.size() >= 250);
    std::map<std::string, int> kinds;
    double furthest = 0.0;
    for (const Json& one : cases) {
        const std::string name = one["name"].get<std::string>();
        CAPTURE(name);
        const ImageEntry& image = image_of(projects, one);
        const std::optional<FileHeader> header = header_for(one["header"]);
        const ReseatPlan plan = plan_reseat(image, header);
        const Json& expected = one["plan"];

        const std::string kind = expected["kind"].get<std::string>();
        ++kinds[kind];
        REQUIRE(reseat_kind_name(plan.kind) == kind);
        CHECK(plan.path == image.path);
        CHECK(plan.name == image.name);
        CHECK(plan.header.has_value() == !one["header"].is_null());
        CHECK(plan.old_width == expected["old_width"].get<int>());
        CHECK(plan.old_height == expected["old_height"].get<int>());
        CHECK(plan.old_pixel_size == expected["old_pixel_size"].get<double>());
        CHECK(plan.dx == expected["dx"].get<std::int64_t>());
        CHECK(plan.dy == expected["dy"].get<std::int64_t>());
        CHECK(plan.masks_moved == expected["masks_moved"].get<int>());
        CHECK(plan.masks_lost == expected["masks_lost"].get<int>());
        CHECK(plan.reason == expected["reason"].get<std::string>());
        CHECK(plan.changes() == expected["changes"].get<bool>());
        CHECK(plan.describe() == expected["describe"].get<std::string>());
        CHECK(plan.dropped == expected["dropped"].get<std::vector<LabelId>>());

        const Json& moves = expected["moves"];
        REQUIRE(plan.moves.size() == moves.size());
        for (size_t i = 0; i < moves.size(); ++i) {
            const ReseatMove& move = plan.moves[i];
            const double x = moves[i][1].get<double>();
            const double y = moves[i][2].get<double>();
            CHECK(move.id == moves[i][0].get<LabelId>());
            if (plan.kind == ReseatKind::Shift) {
                CHECK(move.x == x);
                CHECK(move.y == y);
            } else {
                CHECK_THAT(move.x, WithinAbs(x, kPlacedTolerancePx));
                CHECK_THAT(move.y, WithinAbs(y, kPlacedTolerancePx));
                furthest = std::max({furthest, std::fabs(move.x - x),
                                     std::fabs(move.y - y)});
            }
        }

        if (!header) continue;
        CHECK(matches_record(image, *header) ==
              one["matches_record"].get<bool>());
        CHECK(pixel_size(*header) == one["pixel_size"].get<double>());
        // A file as it is opened, and as a plan takes it: the same answer.
        CHECK(is_cropped_version(image, *as_read(one["header"])) ==
              one["is_cropped_version"].get<bool>());
        CHECK(is_cropped_version(image, *header) ==
              one["is_cropped_version"].get<bool>());
    }
    CHECK(kinds["shift"] >= 100);
    CHECK(kinds["regrid"] >= 40);
    CHECK(kinds["same"] >= 25);
    CHECK(kinds["unknown"] >= 25);
    // How far the two builds of PROJ really are apart, for whoever reads
    // a failure here one day.
    INFO("furthest a placed label lies from the Python app's: " << furthest
                                                                 << " px");
    CHECK(furthest < kPlacedTolerancePx);
}

TEST_CASE("Each plan is put in the Python app's words", "[reseat]") {
    const Projects projects = load_projects();
    int declined = 0;
    for (const Json& one : fixture()["cases"]) {
        const std::string name = one["name"].get<std::string>();
        CAPTURE(name);
        ReseatPlan plan = plan_reseat(image_of(projects, one),
                                      header_for(one["header"]));
        const std::vector<ReseatPlan> alone{plan};
        const size_t labelled = one["labels"].get<int>() > 0 ? 1 : 0;
        CHECK(reseat_offer_question(1, labelled, alone) ==
              one["offer"].get<std::string>());
        CHECK(reseat_regrid_question(alone) ==
              one["regrid_question"].get<std::string>());
        CHECK(reseat_summary(alone) == one["summary"].get<std::string>());
        CHECK(reseat_report(alone) == one["report"].get<std::string>());
        if (!one["decline"].get<bool>()) continue;
        const Json& expected = one["declined"];
        plan.decline();
        CHECK(reseat_kind_name(plan.kind) ==
              expected["kind"].get<std::string>());
        CHECK(plan.changes() == expected["changes"].get<bool>());
        CHECK(plan.describe() == expected["describe"].get<std::string>());
        CHECK(reseat_summary({plan}) == expected["summary"].get<std::string>());
        if (plan.kind == ReseatKind::Declined) ++declined;
    }
    CHECK(declined >= 5);
}

TEST_CASE("The questions, the report and the summary for many plans",
          "[reseat]") {
    const Projects projects = load_projects();
    const auto plans = plan_all(projects);
    const Json& sets = fixture()["texts"];
    REQUIRE(sets.size() >= 40);
    for (const Json& set : sets) {
        const std::string name = set["name"].get<std::string>();
        CAPTURE(name);
        const std::vector<ReseatPlan> these = chosen(plans, set);
        for (const Json& offer : set["offers"]) {
            const size_t count = offer["count"].get<size_t>();
            const size_t labelled = offer["labelled"].get<size_t>();
            CAPTURE(count, labelled);
            CHECK(reseat_offer_question(count, labelled, these) ==
                  offer["with_plans"].get<std::string>());
            CHECK(reseat_offer_question(count, labelled) ==
                  offer["without_plans"].get<std::string>());
        }
        CHECK(reseat_regrid_question(these) ==
              set["regrid_question"].get<std::string>());
        CHECK(reseat_report(these) == set["report"].get<std::string>());
        CHECK(reseat_summary(these) == set["summary"].get<std::string>());
    }
}

TEST_CASE("Applying the plans leaves the project the Python app saves",
          "[reseat]") {
    Projects projects = load_projects();
    std::map<std::string, std::string> regridded;    // image path -> case
    int applied = 0;
    for (const Json& one : fixture()["cases"]) {
        Project& project = projects.at(one["project"].get<std::string>());
        ReseatPlan plan = plan_reseat(image_of(projects, one),
                                      header_for(one["header"]));
        if (one["decline"].get<bool>()) plan.decline();
        if (!one["apply"].get<bool>()) continue;
        if (plan.kind == ReseatKind::Regrid) {
            regridded[plan.path] = one["name"].get<std::string>();
        }
        apply_reseat(project, plan);
        if (plan.changes()) ++applied;
    }
    CHECK(applied >= 150);
    CHECK(regridded.size() >= 20);

    for (const auto& [name, project] : projects) {
        CAPTURE(name);
        const std::string file =
            kFixtures + "projects/" + name + ".after.geolabel";
        Json mine = project_to_json(project);
        const Json theirs = read_json(file);
        REQUIRE(mine["images"].size() == theirs["images"].size());
        // Labels placed by latitude and longitude: the Python app's
        // position stands in where this one is within the tolerance (the
        // file stores a position as a fraction of the image's size).
        for (size_t i = 0; i < mine["images"].size(); ++i) {
            Json& image = mine["images"][i];
            const Json& other = theirs["images"][i];
            if (!regridded.count(image["path"].get<std::string>())) continue;
            REQUIRE(image["labels"].size() == other["labels"].size());
            const double sizes[] = {image["original_width"].get<double>(),
                                    image["original_height"].get<double>()};
            for (size_t j = 0; j < image["labels"].size(); ++j) {
                const char* const keys[] = {"pixel_x", "pixel_y"};
                for (size_t k = 0; k < 2; ++k) {
                    Json& value = image["labels"][j][keys[k]];
                    const Json& expected = other["labels"][j][keys[k]];
                    if (std::fabs(value.get<double>() -
                                  expected.get<double>()) * sizes[k] <=
                        kPlacedTolerancePx) {
                        value = expected;
                    }
                }
            }
        }
        std::vector<std::string> differences;
        compare(mine, theirs, CompareOptions{}, differences);
        INFO(joined(differences));
        REQUIRE(differences.empty());
        // Every value the same, then (the numbers each program derives
        // for itself were taken from the Python file where they agreed).
        // Not compared as text: of the thousands of numbers here, a few
        // are spelled by core/json.h with one digit more than Python
        // gives them - 40.715747839567634 for 40.71574783956763, the
        // same number.
        CHECK(mine == theirs);
    }
}

TEST_CASE("The look at a project's files lists what the Python app lists",
          "[reseat]") {
    const Projects projects = load_projects();
    std::map<std::string, const Json*> headers;     // image path -> header
    for (const Json& one : fixture()["cases"]) {
        headers[one["image"].get<std::string>()] = &one["header"];
    }
    int asked_for = 0;
    const HeaderReader reader = [&](const std::string& path) {
        ++asked_for;
        return as_read(*headers.at(path));
    };
    for (const Json& look : fixture()["mismatched"]) {
        const std::string name = look["project"].get<std::string>();
        CAPTURE(name);
        const Project& project = projects.at(name);
        const auto all = look["all"].get<std::vector<std::string>>();
        const auto labelled =
            look["labelled_only"].get<std::vector<std::string>>();
        CHECK(all.size() >= 50);
        CHECK(labelled.size() >= 30);
        CHECK(labelled.size() < all.size());
        CHECK(mismatched_paths(project, reader) == all);
        CHECK(mismatched_paths(project, reader, {}, true) == labelled);
        for (const Json& stopped : look["stopped"]) {
            const int after = stopped["after"].get<int>();
            const bool labelled_only = stopped["labelled_only"].get<bool>();
            CAPTURE(after, labelled_only);
            int asked = 0;
            const auto stop = [&] { return ++asked > after; };
            CHECK(mismatched_paths(project, reader, stop, labelled_only) ==
                  stopped["paths"].get<std::vector<std::string>>());
        }
        // Stopped before the first image: no file is read.
        asked_for = 0;
        CHECK(mismatched_paths(project, reader, [] { return true; }).empty());
        CHECK(asked_for == 0);
        // Without a reader there is nothing to compare with.
        CHECK(mismatched_paths(project, HeaderReader{}).empty());
    }
}

TEST_CASE("A pixel's size is the one Python's hypot gives, to the last bit",
          "[reseat]") {
    const Json& sizes = fixture()["pixel_sizes"];
    REQUIRE(sizes.size() >= 2000);
    int wrong = 0;
    for (const Json& one : sizes) {
        FileHeader header;
        header.affine = std::array<double, 6>{
            one[0].get<double>(), 0.25, 5.0, one[1].get<double>(), -0.75, 7.0};
        const double expected = one[2].get<double>();
        const double mine = pixel_size(header);
        if (mine != expected) {
            ++wrong;
            CAPTURE(one.dump(), mine);
            CHECK(mine == expected);
        }
    }
    CHECK(wrong == 0);
    CHECK(pixel_size(FileHeader{}) == 0.0);
    // Too large to hold: infinity, as Python has it (JSON has no word for
    // it, so the fixture has none of these).
    FileHeader huge;
    huge.affine = std::array<double, 6>{1.7976931348623157e308, 0.0, 0.0,
                                        1.7976931348623157e308, 0.0, 0.0};
    CHECK(std::isinf(pixel_size(huge)));
}

TEST_CASE("A transform that is the identity is no georeferencing",
          "[reseat]") {
    const Json& cases = fixture()["identity"];
    REQUIRE(cases.size() >= 50);
    int none = 0;
    CrsKey crs;
    crs.epsg = 32618;
    for (const Json& one : cases) {
        CAPTURE(one.dump());
        const FileHeader header = header_of(7, 5, six(one["transform"]), crs);
        CHECK(header.width == 7);
        CHECK(header.height == 5);
        CHECK(header.crs == crs);
        CHECK(header.affine.has_value() == one["georeferenced"].get<bool>());
        if (header.affine) CHECK(header.affine == six(one["transform"]));
        if (!header.affine) ++none;
    }
    CHECK(none >= 10);
}

TEST_CASE("Only a shift or a regrid changes the project", "[reseat]") {
    Project project = one_image_project();
    const ImageEntry& image = *project.image("D:/reseat/a.tif");
    const Json before = project_to_json(project);
    const std::array<double, 6> cut{0.5, 0.0, 500015.0, 0.0, -0.5, 4650000.0};
    const std::array<double, 6> coarse{1.0, 0.0, 500000.0,
                                       0.0, -1.0, 4650000.0};

    // The same, unreadable, and a regrid the user would not have.
    apply_reseat(project, plan_reseat(image, utm_header(200, 120,
                                                        *image.affine)));
    apply_reseat(project, plan_reseat(image, std::nullopt));
    ReseatPlan declined = plan_reseat(image, utm_header(100, 60, coarse));
    REQUIRE(declined.kind == ReseatKind::Regrid);
    declined.decline();
    CHECK(declined.kind == ReseatKind::Declined);
    CHECK_FALSE(declined.changes());
    apply_reseat(project, declined);
    CHECK(project_to_json(project) == before);

    // Declining is for a regrid alone.
    ReseatPlan shift = plan_reseat(image, utm_header(120, 120, cut));
    REQUIRE(shift.kind == ReseatKind::Shift);
    shift.decline();
    CHECK(shift.kind == ReseatKind::Shift);

    // A plan for an image that has left the project since.
    ReseatPlan stale = shift;
    stale.path = "D:/reseat/gone.tif";
    apply_reseat(project, stale);
    CHECK(project_to_json(project) == before);

    apply_reseat(project, shift);
    CHECK(image.original_width == 120);
    CHECK(image.affine == cut);
    REQUIRE(image.labels.size() == 1);
    CHECK(image.labels[0].pixel_x == 70.0);
    CHECK(project.label_count() == 1);
    CHECK_FALSE(project.find_label(2));

    CHECK(std::string(reseat_kind_name(ReseatKind::Same)) == "same");
    CHECK(std::string(reseat_kind_name(ReseatKind::Shift)) == "shift");
    CHECK(std::string(reseat_kind_name(ReseatKind::Regrid)) == "regrid");
    CHECK(std::string(reseat_kind_name(ReseatKind::Unknown)) == "unknown");
    CHECK(std::string(reseat_kind_name(ReseatKind::Declined)) == "declined");
}

TEST_CASE("A transform that cannot be turned round is answered, not raised",
          "[reseat]") {
    // The Python app raises on these (the affine library will not invert
    // a transform that flattens the image); here each has an answer.
    const std::array<double, 6> flat{0.5, 0.0, 500000.0, 0.0, 0.0, 4650000.0};
    const std::array<double, 6> good{0.5, 0.0, 500015.0, 0.0, -0.5, 4650000.0};

    SECTION("in the file") {
        Project project = one_image_project();
        const ImageEntry& image = *project.image("D:/reseat/a.tif");
        const FileHeader header = utm_header(120, 120, flat);
        CHECK_FALSE(matches_record(image, header));
        CHECK_FALSE(is_cropped_version(image, header));
        const ReseatPlan plan = plan_reseat(image, header);
        // Nothing can be placed on such a file: the labels are not
        // dropped for it.
        CHECK(plan.kind == ReseatKind::Unknown);
        CHECK(plan.reason == "the file has no georeferencing to go by");
        CHECK(plan.dropped.empty());
    }
    SECTION("in the file, for an image without labels") {
        Project project;
        ImageEntry& image =
            project.add_image("D:/reseat/b.tif", "b", "reseat", 200, 120);
        image.affine = good;
        image.crs_epsg = 32618;
        const ReseatPlan plan =
            plan_reseat(image, utm_header(120, 120, flat));
        CHECK(plan.kind == ReseatKind::Regrid);
        CHECK(plan.moves.empty());
    }
    SECTION("in the record") {
        Project project = one_image_project();
        ImageEntry& image = *project.image("D:/reseat/a.tif");
        image.affine = flat;
        // The same size and the same flat grid: nothing to measure an
        // offset in, so the size decides (as the Python app has it).
        CHECK(matches_record(image, utm_header(200, 120, flat)));
        CHECK_FALSE(is_cropped_version(image, utm_header(120, 120, flat)));
        // Another size: the labels are placed by latitude and longitude.
        const ReseatPlan plan = plan_reseat(image, utm_header(120, 120, good));
        CHECK(plan.kind == ReseatKind::Regrid);
        CHECK(plan.moves.size() + plan.dropped.size() == 2);
    }
    SECTION("an offset no count of pixels holds") {
        Project project = one_image_project();
        const ImageEntry& image = *project.image("D:/reseat/a.tif");
        const std::array<double, 6> far{0.5, 0.0, 1e300, 0.0, -0.5, 4650000.0};
        CHECK_FALSE(is_cropped_version(image, utm_header(120, 120, far)));
        const ReseatPlan plan = plan_reseat(image, utm_header(120, 120, far));
        CHECK(plan.kind == ReseatKind::Regrid);
        CHECK(plan.moves.empty());
        CHECK(plan.dropped.size() == 2);
    }
}

TEST_CASE("A mask that cannot be read stays as it is when its label shifts",
          "[reseat]") {
    // The Python app raises part-way through applying; here the label
    // moves and the mask it cannot read is kept for a person to look at.
    Project project = one_image_project();
    ImageEntry& image = *project.image("D:/reseat/a.tif");
    Json broken = Json::object();
    broken["name"] = "hull";
    broken["x0"] = 0;
    broken["y0"] = 0;
    broken["width"] = 200;
    broken["height"] = 120;
    broken["rle"] = "1,2,3";
    Json whole = broken;
    whole["rle"] = "12090,10,11900";
    image.labels[0].masks = Json::array({broken, whole});

    const ReseatPlan plan = plan_reseat(
        image, utm_header(120, 120,
                          {0.5, 0.0, 500015.0, 0.0, -0.5, 4650000.0}));
    REQUIRE(plan.kind == ReseatKind::Shift);
    CHECK(plan.masks_moved == 2);
    apply_reseat(project, plan);
    REQUIRE(image.labels.size() == 1);
    const Json& masks = image.labels[0].masks;
    REQUIRE(masks.size() == 2);
    CHECK(masks[0] == broken);
    CHECK(masks[1]["width"] == 120);
    CHECK(masks[1]["rle"] == "7260,10,7130");
}
