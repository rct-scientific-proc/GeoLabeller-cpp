// Keeping Find Objects' training set up to date (view/detection_update.h)
// against the Python app's app/detection/update.py (tests/oracle/
// make_detection_update_fixtures.py): numpy's uniform draws, image marks
// and their JSON text, the facts of a project the Python app saved and the
// signature of them, the keep-away rules, background places and plans from
// seeds - all exactly - and two updates of a training set on GeoTIFFs with
// the real trunk: the rows written (places, kinds, ids, splits) exactly,
// their descriptions within 1e-4 of Python's.
//
// Also the raster::ResampledReader that lets the describing read a
// raster::Resampled: through it, read_places on a GeoTIFF gives what it
// gives on the same resampled pixels held in memory.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/network.h"
#include "core/paths.h"
#include "core/project_io.h"
#include "core/python_random.h"
#include "core/sha256.h"
#include "fixture_values.h"
#include "learn/places.h"
#include "learn/trunk.h"
#include "raster/resampled.h"
#include "raster/training_set.h"
#include "raster_fixture.h"
#include "scratch.h"
#include "test_pictures.h"
#include "view/detection_update.h"

using namespace geolabeller;
using namespace geolabeller::testing;
namespace ts = geolabeller::raster::trainingset;
namespace du = geolabeller::view::detection;

namespace {

constexpr float kSameNetwork = 1e-4f;

std::string dir() {
    return std::string(GEOLABELLER_FIXTURES) + "/detection_update/";
}

const Json& cases() {
    static const Json loaded = json_file(dir() + "cases.json");
    return loaded;
}

// "{SRC}" in a fixture's path is ``src``.
std::string untoken(const std::string& text, const std::string& src) {
    return with_tokens(text, {{"{SRC}", src}});
}

std::string token(const std::string& text, const std::string& src) {
    return as_tokens(text, {{"{SRC}", src}});
}

std::vector<du::Place> places_of(const Json& list) {
    std::vector<du::Place> out;
    for (const Json& p : list) out.push_back({p[0].get<double>(), p[1].get<double>()});
    return out;
}

Json places_json(const std::vector<du::Place>& places) {
    Json out = Json::array();
    for (const du::Place& p : places) out.push_back(Json::array({p.x, p.y}));
    return out;
}

du::ImageFacts facts_of(const Json& f, const std::string& src = "") {
    du::ImageFacts out;
    out.path = untoken(f["path"].get<std::string>(), src);
    out.name = f["name"].get<std::string>();
    out.group = f["group"].get<std::string>();
    out.width = f["width"].get<int>();
    out.height = f["height"].get<int>();
    out.scale = {f["scale"][0].get<double>(), f["scale"][1].get<double>()};
    out.display = DisplaySettings::from_json(f["display"]);
    out.mark = f["mark"].get<std::string>();
    out.complete = f["complete"].get<bool>();
    for (const Json& l : f["labels"]) {
        out.labels.push_back({l[0].get<LabelId>(), l[1].get<std::string>(),
                              l[2].get<double>(), l[3].get<double>(),
                              l[4].get<std::string>()});
    }
    out.others = places_of(f["others"]);
    out.ignored = places_of(f["ignored"]);
    return out;
}

du::Facts all_facts_of(const Json& list, const std::string& src = "") {
    du::Facts out;
    for (const Json& f : list) out.images.push_back(facts_of(f, src));
    return out;
}

Json facts_json(const du::ImageFacts& f, const std::string& src = "") {
    Json labels = Json::array();
    for (const du::FactLabel& l : f.labels) {
        labels.push_back(Json::array({l.id, l.object_id, l.x, l.y, l.class_name}));
    }
    Json out = Json::object();
    out["path"] = src.empty() ? f.path : token(f.path, src);
    out["name"] = f.name;
    out["group"] = f.group;
    out["width"] = f.width;
    out["height"] = f.height;
    out["scale"] = Json::array({f.scale.x, f.scale.y});
    out["display"] = f.display.to_json();
    out["mark"] = f.mark;
    out["complete"] = f.complete;
    out["labels"] = labels;
    out["others"] = places_json(f.others);
    out["ignored"] = places_json(f.ignored);
    return out;
}

template <class T>
std::vector<T> list_of(const Json& list) {
    std::vector<T> out;
    for (const Json& v : list) out.push_back(v.get<T>());
    return out;
}

std::vector<bool> bools_of(const Json& list) {
    std::vector<bool> out;
    for (const Json& v : list) out.push_back(v.get<bool>());
    return out;
}

ts::Table table_of(const Json& t, const std::string& src = "") {
    ts::Table out;
    out.classes = list_of<std::string>(t["classes"]);
    out.labels = list_of<std::uint16_t>(t["labels"]);
    out.gt = bools_of(t["gt"]);
    out.split = list_of<std::uint8_t>(t["split"]);
    out.removed = bools_of(t["removed"]);
    out.label_ids = list_of<std::int64_t>(t["label_ids"]);
    out.kinds = list_of<std::uint8_t>(t["kinds"]);
    out.sources = list_of<std::int32_t>(t["sources"]);
    out.xs = list_of<double>(t["xs"]);
    out.ys = list_of<double>(t["ys"]);
    out.object_ids = list_of<std::string>(t["object_ids"]);
    for (const Json& p : t["source_paths"]) {
        out.source_paths.push_back(untoken(p.get<std::string>(), src));
    }
    out.source_marks = list_of<std::string>(t["source_marks"]);
    out.looked = list_of<std::int64_t>(t["looked"]);
    return out;
}

Json table_json(const ts::Table& t, const std::string& src) {
    Json out = Json::object();
    out["classes"] = t.classes;
    out["labels"] = t.labels;
    out["gt"] = t.gt;
    out["split"] = t.split;
    out["removed"] = t.removed;
    out["label_ids"] = t.label_ids;
    out["kinds"] = t.kinds;
    out["sources"] = t.sources;
    out["xs"] = t.xs;
    out["ys"] = t.ys;
    out["object_ids"] = t.object_ids;
    Json paths = Json::array();
    for (const std::string& p : t.source_paths) paths.push_back(token(p, src));
    out["source_paths"] = paths;
    out["source_marks"] = t.source_marks;
    out["looked"] = t.looked;
    return out;
}

// What is wrong with ``rows`` against the fixture's, "" when nothing: every
// field, places to the bit.
std::string rows_wrong(const std::vector<ts::NewRow>& rows, const Json& want,
                       const std::string& src = "") {
    if (rows.size() != want.size()) {
        return std::to_string(rows.size()) + " rows, not " +
               std::to_string(want.size());
    }
    for (size_t i = 0; i < rows.size(); ++i) {
        const ts::NewRow& r = rows[i];
        const Json& w = want[i];
        const std::string where = "row " + std::to_string(i) + ": ";
        if (r.path != untoken(w[0].get<std::string>(), src)) return where + "path " + r.path;
        if (!same_number(r.x, w[1].get<double>())) return where + "x";
        if (!same_number(r.y, w[2].get<double>())) return where + "y";
        if (r.class_name != w[3].get<std::string>()) return where + "class " + r.class_name;
        if (r.kind != w[4].get<int>()) return where + "kind";
        if (r.split != w[5].get<int>()) return where + "split";
        if (r.label_id != w[6].get<std::int64_t>()) return where + "label id";
        if (r.object_id != w[7].get<std::string>()) return where + "object id";
    }
    return "";
}

void check_plan(const du::Plan& plan, const Json& want, const std::string& src = "") {
    CHECK(plan.remove == list_of<std::int64_t>(want["remove"]));
    CHECK(rows_wrong(plan.add, want["add"], src) == "");
    CHECK(plan.keep == want["keep"].get<std::int64_t>());
    std::map<std::string, std::int64_t> counts;
    for (const auto& [name, n] : want["counts"].items()) {
        counts[name] = n.get<std::int64_t>();
    }
    CHECK(plan.counts() == counts);
}

// The rules a plan keeps whatever the draws: every new background place
// more than kKeepAway of a snippet from each label on its image, every
// image's background within its share, no label twice, and an object's
// rows in one split (those kept in the table too).
void check_plan_rules(const du::Plan& plan, const ts::Table& table,
                      const du::Facts& facts, int pixels, double ratio) {
    const auto by_path = facts.by_path();
    std::map<std::string, std::int64_t> background;
    std::set<std::pair<std::string, LabelId>> labelled;
    std::map<std::string, int> object_split;
    const std::set<std::int64_t> removed(plan.remove.begin(), plan.remove.end());
    for (size_t r = 0; r < table.size(); ++r) {
        if (table.removed[r] || removed.count(static_cast<std::int64_t>(r))) continue;
        if (table.kinds[r] == ts::kLabel) {
            labelled.insert({table.source_paths[static_cast<size_t>(table.sources[r])],
                             table.label_ids[r]});
        }
        if (!table.object_ids[r].empty()) {
            object_split.emplace(table.object_ids[r], table.split[r]);
        }
    }
    const std::int64_t label_rows = static_cast<std::int64_t>(labelled.size()) +
                                    plan.counts().at("label");
    for (const ts::NewRow& row : plan.add) {
        const du::ImageFacts& f = *by_path.at(row.path);
        if (row.kind == ts::kBackground) {
            ++background[row.path];
            std::vector<double> nx;
            std::vector<double> ny;
            f.near(nx, ny);
            const PerAxis reach = du::keep_away_px(f, pixels);
            for (size_t j = 0; j < nx.size(); ++j) {
                const double dx = (row.x - nx[j]) / reach.x;
                const double dy = (row.y - ny[j]) / reach.y;
                CHECK(dx * dx + dy * dy > 1.0);
            }
            CHECK(f.complete);
            CHECK(row.x >= 0.0);
            CHECK(row.x <= f.width + 1e-9 * f.width);
            CHECK(row.y >= 0.0);
            CHECK(row.y <= f.height + 1e-9 * f.height);
            CHECK(row.class_name == ts::kHardNegative);
        }
        if (row.kind == ts::kLabel) {
            CHECK(labelled.insert({row.path, row.label_id}).second);
        }
        if (!row.object_id.empty()) {
            CHECK(object_split.emplace(row.object_id, row.split).first->second ==
                  row.split);
        }
    }
    double area = 0.0;
    for (const du::ImageFacts& f : facts.images) {
        if (f.complete) area += f.area();
    }
    const double wanted = std::ceil(std::max(0.0, ratio) * label_rows);
    for (const auto& [path, n] : background) {
        CHECK(n <= std::nearbyint(wanted * by_path.at(path)->area() / area));
    }
}

const learn::Trunk& trunk() {
    static const std::shared_ptr<const learn::Trunk> loaded = [] {
        std::string error;
        auto made = learn::Trunk::load(learn::default_model_path(), &error);
        INFO(error);
        REQUIRE(made);
        return made;
    }();
    return *loaded;
}

// The fixture's GeoTIFFs, written here from their recipes and checked
// against what the oracle wrote.
const std::string& image_folder() {
    static const std::string made = [] {
        const std::string src = work_folder("detection_update/src");
        for (const Json& image : cases()["apply"]["images"]) {
            const std::string path = write_image(image["recipe"], src);
            INFO(path);
            CHECK(differences(describe(path), image["describe"]) == "");
        }
        return src;
    }();
    return made;
}

std::vector<float> f32_file(const Json& entry) {
    const std::string bytes = file_bytes(dir() + entry["file"].get<std::string>());
    std::vector<float> out(bytes.size() / sizeof(float));
    std::memcpy(out.data(), bytes.data(), out.size() * sizeof(float));
    return out;
}

// IEEE half precision to single.
float from_half(std::uint16_t h) {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000u) << 16;
    const std::uint32_t exponent = (h >> 10) & 0x1Fu;
    const std::uint32_t mantissa = h & 0x3FFu;
    if (exponent == 0) {
        const float value = std::ldexp(static_cast<float>(mantissa), -24);
        return sign ? -value : value;
    }
    if (exponent == 31) {
        return std::bit_cast<float>(sign | 0x7F800000u | (mantissa << 13));
    }
    return std::bit_cast<float>(sign | ((exponent + 112) << 23) | (mantissa << 13));
}

std::vector<float> f16_file(const Json& entry) {
    const std::string bytes = file_bytes(dir() + entry["file"].get<std::string>());
    std::vector<float> out(bytes.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) {
        std::uint16_t h = 0;
        std::memcpy(&h, bytes.data() + 2 * i, 2);
        out[i] = from_half(h);
    }
    return out;
}

std::string sha_of(const std::uint8_t* bytes, size_t n) {
    return sha256_hex(std::string(reinterpret_cast<const char*>(bytes), n));
}

std::filesystem::path work_dir(const std::string& name) {
    const std::filesystem::path out = scratch_root() / "detection_update" / name;
    std::error_code ignored;
    std::filesystem::remove_all(out, ignored);
    std::filesystem::create_directories(out);
    return out;
}

}  // namespace

TEST_CASE("The network has one name, the Python app's", "[detection_update]") {
    CHECK(std::string(kNetwork) == cases()["network"].get<std::string>());
    const Json& c = cases()["constants"];
    CHECK(du::kSamePlacePx == c["same_place_px"].get<double>());
    CHECK(du::kKeepAway == c["keep_away"].get<double>());
    CHECK(du::kBackgroundSquare == c["background_square"].get<int>());
    CHECK(du::kPerSquare == c["per_square"].get<int>());
}

TEST_CASE("NumpyGenerator's uniform draws numpy's numbers", "[detection_update]") {
    for (const Json& c : cases()["uniform"]) {
        NumpyGenerator rng(c["seed"].get<std::uint64_t>());
        int step = 0;
        for (const Json& s : c["steps"]) {
            INFO("seed " << c["seed"] << ", step " << step++);
            if (s.contains("permutation")) {
                std::vector<std::int64_t> order(s["permutation"].get<size_t>());
                for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<std::int64_t>(i);
                rng.shuffle(order);
                CHECK(order == list_of<std::int64_t>(s["values"]));
                continue;
            }
            const double low = s["uniform"][0].get<double>();
            const double high = s["uniform"][1].get<double>();
            for (const Json& v : s["values"]) {
                CHECK(same_number(rng.uniform(low, high), v.get<double>()));
            }
        }
    }
}

TEST_CASE("An image's mark is the Python app's", "[detection_update]") {
    int k = 0;
    for (const Json& c : cases()["marks"]) {
        INFO("mark " << k++ << ": " << c["text"].get<std::string>());
        ImageEntry image;
        image.original_width = c["size"][0].get<int>();
        image.original_height = c["size"][1].get<int>();
        const PerAxis scale{c["scale"][0].get<double>(), c["scale"][1].get<double>()};
        std::optional<DisplaySettings> display;
        if (!c["display"].is_null()) {
            display = DisplaySettings::from_json(c["display"]);
            REQUIRE(display->to_json() == c["display"]);
        }
        const DisplaySettings* given = display ? &*display : nullptr;
        CHECK(du::image_mark_text(image, scale, given) == c["text"].get<std::string>());
        CHECK(du::image_mark(image, scale, given) == c["mark"].get<std::string>());
    }
}

TEST_CASE("The facts of a project are the Python app's", "[detection_update]") {
    const Json& c = cases()["facts"];
    const Project project =
        load_project(from_utf8(dir() + c["project"].get<std::string>()));
    DetectionNotes notes;
    for (const Json& id : c["notes"]["imported"]) notes.imported.insert(id.get<LabelId>());
    for (const auto& [path, places] : c["notes"]["ignored"].items()) {
        for (const Json& p : places) {
            notes.ignored[path].emplace_back(p[0].get<double>(), p[1].get<double>());
        }
    }
    for (const Json& s : c["specs"]) {
        INFO("square " << s["metres"] << " m at " << s["pixels"] << " px");
        const SnippetSpec spec(s["metres"].get<double>(), s["pixels"].get<int>());
        const du::Facts facts = du::project_facts(project, spec, notes);
        CHECK(facts.no_ground == s["no_ground"].get<std::int64_t>());
        REQUIRE(facts.images.size() == s["facts"].size());
        for (size_t i = 0; i < facts.images.size(); ++i) {
            const du::ImageFacts& f = facts.images[i];
            INFO(f.path);
            CHECK(differences(facts_json(f), s["facts"][i]) == "");
            // Numbers to the bit, not only by value.
            CHECK(same_number(f.scale.x, s["facts"][i]["scale"][0].get<double>()));
            CHECK(same_number(f.scale.y, s["facts"][i]["scale"][1].get<double>()));
            for (size_t k = 0; k < f.labels.size(); ++k) {
                CHECK(same_number(f.labels[k].x, s["facts"][i]["labels"][k][2].get<double>()));
                CHECK(same_number(f.labels[k].y, s["facts"][i]["labels"][k][3].get<double>()));
            }
            // source(): every label an object, or the taught classes'.
            const std::set<std::string> taught{"vessel"};
            for (const auto& [which, source] :
                 {std::pair{"all", f.source()}, std::pair{"taught", f.source(&taught)}}) {
                const Json& want = s["sources"][i][which];
                Json objects = Json::array();
                for (const du::Source::Object& o : source.objects) {
                    objects.push_back(Json::array({o.x, o.y, o.class_name}));
                }
                CHECK(objects == want["objects"]);
                CHECK(places_json(source.others) == want["others"]);
                CHECK(places_json(source.ignored) == want["ignored"]);
                CHECK(source.complete == want["complete"].get<bool>());
                CHECK(source.path == f.path);
                CHECK(source.scale == f.scale);
                CHECK(source.display == f.display);
            }
        }
        Json counts = Json::array();
        for (const auto& [name, n] : facts.label_counts()) {
            counts.push_back(Json::array({name, n}));
        }
        CHECK(counts == s["label_counts"]);
        const Json& sig = s["signature"];
        CHECK(du::signature_text(facts) == sig["plain_text"].get<std::string>());
        CHECK(du::signature(facts) == sig["plain"].get<std::string>());
        CHECK(du::signature_text(facts, sig["extra"]) == sig["extra_text"].get<std::string>());
        CHECK(du::signature(facts, sig["extra"]) == sig["with_extra"].get<std::string>());
        CHECK(du::signature_text(facts, sig["one"]) == sig["one_text"].get<std::string>());
        CHECK(du::signature(facts, sig["one"]) == sig["with_one"].get<std::string>());
    }
}

TEST_CASE("is_complete: any label a person placed, or a hard negative source",
          "[detection_update]") {
    ImageEntry image;
    CHECK_FALSE(du::is_complete(image, {}));
    image.labels.push_back(Label{});
    image.labels.back().id = 4;
    image.labels.push_back(Label{});
    image.labels.back().id = 9;
    CHECK(du::is_complete(image, {}));
    CHECK(du::is_complete(image, {4}));
    CHECK_FALSE(du::is_complete(image, {4, 9}));
    image.hard_negative_source = true;
    CHECK(du::is_complete(image, {4, 9}));
    image.labels.clear();
    CHECK(du::is_complete(image, {}));
}

TEST_CASE("Far from every label, by a circle or an ellipse", "[detection_update]") {
    const Json& c = cases()["far"];
    for (const Json& f : c["far"]) {
        CHECK(du::far(list_of<double>(f["xs"]), list_of<double>(f["ys"]),
                      list_of<double>(f["near_x"]), list_of<double>(f["near_y"]),
                      f["distance"].get<double>()) == bools_of(f["far"]));
    }
    for (const Json& f : c["far_px"]) {
        CHECK(du::far_px(list_of<double>(f["xs"]), list_of<double>(f["ys"]),
                         list_of<double>(f["near_x"]), list_of<double>(f["near_y"]),
                         {f["reach"][0].get<double>(), f["reach"][1].get<double>()}) ==
              bools_of(f["far"]));
    }
    for (const Json& k : c["keep_away"]) {
        du::ImageFacts f;
        f.width = k["width"].get<int>();
        f.height = k["height"].get<int>();
        f.scale = {k["scale"][0].get<double>(), k["scale"][1].get<double>()};
        const PerAxis factors = f.factors();
        CHECK(same_number(factors.x, k["factors"][0].get<double>()));
        CHECK(same_number(factors.y, k["factors"][1].get<double>()));
        CHECK(same_number(f.area(), k["area"].get<double>()));
        const PerAxis reach = du::keep_away_px(f, k["pixels"].get<int>());
        CHECK(same_number(reach.x, k["reach"][0].get<double>()));
        CHECK(same_number(reach.y, k["reach"][1].get<double>()));
    }
}

TEST_CASE("Background places are numpy's from a seed", "[detection_update]") {
    for (const Json& c : cases()["background"]) {
        const du::ImageFacts f = facts_of(c["facts"]);
        INFO(f.path);
        NumpyGenerator rng(c["seed"].get<std::uint64_t>());
        const int pixels = c["pixels"].get<int>();
        const std::vector<ts::NewRow> rows =
            du::background_places(f, c["count"].get<std::int64_t>(), pixels, rng);
        CHECK(rows_wrong(rows, c["rows"]) == "");
        // The generator is where numpy's was after: as many draws.
        CHECK(same_number(rng.uniform(0.0, 1.0), c["after"].get<double>()));
        std::vector<double> nx;
        std::vector<double> ny;
        f.near(nx, ny);
        std::vector<double> xs;
        std::vector<double> ys;
        for (const ts::NewRow& row : rows) {
            xs.push_back(row.x);
            ys.push_back(row.y);
            CHECK(row.kind == ts::kBackground);
            CHECK(row.label_id == -1);
        }
        const std::vector<bool> away = du::far_px(xs, ys, nx, ny, du::keep_away_px(f, pixels));
        CHECK(std::all_of(away.begin(), away.end(), [](bool b) { return b; }));
    }
}

TEST_CASE("plan_update follows the Python app's rules, draw for draw",
          "[detection_update]") {
    for (const Json& c : cases()["plans"]) {
        INFO("plan " << c["name"].get<std::string>());
        const ts::Table table = table_of(c["table"]);
        const du::Facts facts = all_facts_of(c["facts"]);
        NumpyGenerator rng(c["seed"].get<std::uint64_t>());
        const std::array<double, 3> shares{c["shares"][0].get<double>(),
                                           c["shares"][1].get<double>(),
                                           c["shares"][2].get<double>()};
        const du::Plan plan = du::plan_update(table, facts, c["pixels"].get<int>(),
                                              c["ratio"].get<double>(), shares, rng);
        check_plan(plan, c["plan"]);
        check_plan_rules(plan, table, facts, c["pixels"].get<int>(),
                         c["ratio"].get<double>());
    }
}

TEST_CASE("plan_update's rules, row by row", "[detection_update]") {
    // The rules case's rows, each with why it goes or stays
    // (make_detection_update_fixtures.rules_case).
    const Json& c = cases()["plans"][0];
    REQUIRE(c["name"] == "rules");
    const ts::Table table = table_of(c["table"]);
    const du::Facts facts = all_facts_of(c["facts"]);
    NumpyGenerator rng(1);      // any seed: the removals do not draw
    const du::Plan plan = du::plan_update(table, facts, 64, 3.0, {0.7, 0.15, 0.15}, rng);
    // 2: a second row of one label; 3: re-classed; 4: deleted; 5: moved 0.6;
    // 8: an ignored place no longer ignored; 10: a new label near; 12: a
    // rejected label near; 13, 14: another mark; 15: not fully labelled; 17:
    // the image left; 22: 40 px down from a rejected label (the reach);
    // 23: on the reach's line. 25, a label moved exactly 0.5, stays.
    CHECK(plan.remove == std::vector<std::int64_t>{2, 3, 4, 5, 8, 10, 12, 13, 14, 15,
                                                   17, 22, 23});
    // 26 rows, one removed before, 13 removed now.
    CHECK(plan.keep == 12);
    std::vector<LabelId> labels;
    std::vector<du::Place> ignored;
    for (const ts::NewRow& row : plan.add) {
        if (row.kind == ts::kLabel) labels.push_back(row.label_id);
        if (row.kind == ts::kIgnored) ignored.push_back({row.x, row.y});
    }
    // Re-classed, new and moved on a; another mark on b.
    CHECK(labels == std::vector<LabelId>{3, 4, 5, 10, 11});
    // (300, 50) is new; (300.2, 50.3) is the same place again.
    CHECK(ignored == std::vector<du::Place>{{300.0, 50.0}});
}

TEST_CASE("ResampledReader lets read_places read a GeoTIFF",
          "[detection_update][resampled]") {
    // At half size the resampled image cut a rectangle at a time is the
    // whole one's to the byte, so the two pictures hold the same pixels.
    raster::Resampled resampled(image_folder() + "/scene.tif", {0.5, 0.5},
                                DisplaySettings{});
    raster::ResampledReader reader(resampled);
    CHECK(reader.out_width() == resampled.out_width());
    CHECK(reader.out_height() == resampled.out_height());
    CHECK(reader.fx() == resampled.fx());
    CHECK(reader.fy() == resampled.fy());
    REQUIRE(reader.out_width() == 120);
    REQUIRE(reader.out_height() == 100);
    const raster::RgbImage whole =
        resampled.read(0, 0, resampled.out_width(), resampled.out_height());
    CHECK(reader.read(-7, 90, 20, 15) == resampled.read(-7, 90, 20, 15).rgb);
    MemoryPicture memory(whole.rgb, whole.width, whole.height, resampled.fx(),
                         resampled.fy());
    const std::vector<double> xs{0.0, 60.0, 119.5, 30.25, 100.0, 5.0};
    const std::vector<double> ys{0.0, 50.0, 99.5, 80.75, 10.0, 95.0};
    const learn::Places through = learn::read_places(trunk(), reader, xs, ys, 40, 64.0);
    const learn::Places held = learn::read_places(trunk(), memory, xs, ys, 40, 64.0);
    CHECK(through.read == held.read);
    CHECK(through.chips == held.chips);
    REQUIRE(through.described.size() == held.described.size());
    float largest = 0.0f;
    for (size_t i = 0; i < held.described.size(); ++i) {
        largest = std::max(largest, std::abs(through.described[i] - held.described[i]));
    }
    CHECK(largest <= 1e-6f);
    CHECK(std::all_of(through.read.begin(), through.read.end(), [](bool b) { return b; }));
}

TEST_CASE("apply_update writes the Python app's rows", "[detection_update]") {
    const Json& a = cases()["apply"];
    {
        const std::string model = file_bytes(to_utf8(learn::default_model_path()));
        REQUIRE(sha256_hex(model) == cases()["model_sha256"].get<std::string>());
    }
    const std::string src = image_folder();
    const std::filesystem::path folder = work_dir("apply");
    const std::string set_path = to_utf8(folder / "set.h5");
    ts::TrainingSet set(set_path, a["metres"].get<double>(), a["pixels"].get<int>());
    const int pixels = set.pixels();
    const size_t chip = static_cast<size_t>(pixels) * pixels * 3;
    float largest = 0.0f;
    float largest_file = 0.0f;
    for (const Json& step : a["steps"]) {
        INFO("step " << step["step"]);
        const du::Facts facts = all_facts_of(step["facts"], src);
        // The marks are the images' as the Python app gave them.
        for (const du::ImageFacts& f : facts.images) {
            ImageEntry image;
            image.original_width = f.width;
            image.original_height = f.height;
            CHECK(du::image_mark(image, f.scale, &f.display) == f.mark);
        }
        const ts::Table table = set.table();
        NumpyGenerator rng(step["seed"].get<std::uint64_t>());
        const du::Plan plan = du::plan_update(
            table, facts, pixels, step["ratio"].get<double>(),
            {step["shares"][0].get<double>(), step["shares"][1].get<double>(),
             step["shares"][2].get<double>()},
            rng);
        check_plan(plan, step["plan"], src);

        // read_rows, image by image as apply_update reads them.
        const auto by_path = facts.by_path();
        const std::vector<float> want = f32_file(step["described"]);
        size_t at = 0;      // rows of want used
        for (const Json& r : step["reads"]) {
            const std::string path = untoken(r["path"].get<std::string>(), src);
            INFO(path);
            std::vector<ts::NewRow> rows;
            for (const ts::NewRow& row : plan.add) {
                if (row.path == path) rows.push_back(row);
            }
            if (r.contains("error")) {
                CHECK_THROWS(du::read_rows(trunk(), *by_path.at(path), rows, pixels));
                continue;
            }
            const learn::Places read = du::read_rows(trunk(), *by_path.at(path), rows, pixels);
            CHECK(read.read == bools_of(r["read"]));
            for (size_t i = 0; i < rows.size(); ++i) {
                CHECK(sha_of(read.chips.data() + i * chip, chip) ==
                      r["chips"][i].get<std::string>());
                for (int k = 0; k < learn::kTrunkFeatures; ++k) {
                    const float mine = read.described[i * learn::kTrunkFeatures + k];
                    const float theirs = want.at((at + i) * learn::kTrunkFeatures + k);
                    largest = std::max(largest, std::abs(mine - theirs));
                }
            }
            at += rows.size();
        }
        CHECK(at * learn::kTrunkFeatures == want.size());

        Json told = Json::array();
        const du::Applied applied = du::apply_update(
            trunk(), set, plan, facts,
            [&](const std::string& text, std::int64_t done, std::int64_t total) {
                told.push_back(Json::array({text, done, total}));
            });
        CHECK(told == step["progress"]);
        const Json& w = step["applied"];
        std::map<std::string, std::int64_t> added;
        for (const auto& [name, n] : w["added"].items()) added[name] = n.get<std::int64_t>();
        CHECK(applied.added == added);
        CHECK(applied.removed == w["removed"].get<std::int64_t>());
        CHECK(applied.unread == w["unread"].get<std::int64_t>());
        CHECK(applied.stopped == w["stopped"].get<bool>());
        REQUIRE(applied.unreadable.size() == w["unreadable"].size());
        for (size_t i = 0; i < applied.unreadable.size(); ++i) {
            CHECK(applied.unreadable[i].first == w["unreadable"][i][0].get<std::string>());
            CHECK_FALSE(applied.unreadable[i].second.empty());
        }

        // The file: its rows exactly, the snippets to the byte, the
        // descriptions at half precision near Python's.
        const ts::Table after = set.table();
        CHECK(differences(table_json(after, src), step["table"]) == "");
        for (size_t r = 0; r < after.size(); ++r) {
            CHECK(same_number(after.xs[r], step["table"]["xs"][r].get<double>()));
            CHECK(same_number(after.ys[r], step["table"]["ys"][r].get<double>()));
        }
        std::vector<std::int64_t> every(after.size());
        for (size_t r = 0; r < every.size(); ++r) every[r] = static_cast<std::int64_t>(r);
        const std::vector<std::uint8_t> images = set.images(every);
        REQUIRE(images.size() == every.size() * chip);
        for (size_t r = 0; r < every.size(); ++r) {
            CHECK(sha_of(images.data() + r * chip, chip) ==
                  step["file_images"][r].get<std::string>());
        }
        const std::vector<float> features = set.features(every);
        const std::vector<float> theirs = f16_file(step["file_features"]);
        REQUIRE(features.size() == theirs.size());
        for (size_t i = 0; i < features.size(); ++i) {
            // Each rounded to half precision from within 1e-4: at most one
            // half-precision step apart beyond that.
            const float step_size = std::max(std::abs(theirs[i]), 6.1e-5f) / 1024.0f;
            const float apart = std::abs(features[i] - theirs[i]);
            largest_file = std::max(largest_file, apart);
            CHECK(apart <= kSameNetwork + step_size);
        }
    }
    INFO("largest difference: read_rows " << largest << ", in the file " << largest_file);
    CHECK(largest <= kSameNetwork);
    WARN("descriptions: largest difference from Python's " << largest
         << " (read_rows), " << largest_file << " (in the file, half precision)");
}

TEST_CASE("A stop keeps the images read before it", "[detection_update]") {
    const Json& step = cases()["apply"]["steps"][0];
    const std::string src = image_folder();
    const std::filesystem::path folder = work_dir("stop");
    ts::TrainingSet set(to_utf8(folder / "set.h5"), cases()["apply"]["metres"].get<double>(),
                        cases()["apply"]["pixels"].get<int>());
    const du::Facts facts = all_facts_of(step["facts"], src);
    NumpyGenerator rng(step["seed"].get<std::uint64_t>());
    const du::Plan plan = du::plan_update(set.table(), facts, set.pixels(), 2.0,
                                          {0.7, 0.15, 0.15}, rng);
    // The images in the plan's order: the missing one (never asked), no
    // data (asked once), the scene (once), then the plain image - stopped.
    int asked = 0;
    CHECK_THROWS_AS(du::apply_update(trunk(), set, plan, facts, {},
                                     [&] { return ++asked >= 3; }),
                    LearnCancelled);
    CHECK(asked == 3);
    std::int64_t scene_rows = 0;
    for (const ts::NewRow& row : plan.add) {
        if (row.path == src + "/scene.tif") ++scene_rows;
    }
    REQUIRE(scene_rows > 0);
    CHECK(set.size() == scene_rows);
    const ts::Table table = set.table();
    for (size_t r = 0; r < table.size(); ++r) {
        CHECK(table.source_paths.at(static_cast<size_t>(table.sources[r])) ==
              src + "/scene.tif");
    }
}
