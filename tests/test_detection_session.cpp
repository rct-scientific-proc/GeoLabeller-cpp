// Find Objects' jobs (view/detection_session.h) against the Python app's
// app/detection/session.py (tests/oracle/make_detection_session_fixtures.py):
// mining_tiles from seeds exactly; mine() on GeoTIFFs with the real trunk
// and a head both apps make from a seed - the rows added (places within
// 1e-3, kinds, splits, snippets to the byte, descriptions within the
// network's difference), the progress told and the generator after; the
// second look's inputs (rows chosen, rows described, what the fit is
// given); scan_job's records; scan_sources of a project; the signature.
// Then train_job and update_job on their own: what they make and refuse.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/chip_source.h"
#include "core/detection_settings.h"
#include "core/network.h"
#include "core/numbers.h"
#include "core/paths.h"
#include "core/project_io.h"
#include "core/python_random.h"
#include "core/sha256.h"
#include "fixture_values.h"
#include "learn/scan.h"
#include "learn/trunk.h"
#include "raster/training_set.h"
#include "raster_fixture.h"
#include "scratch.h"
#include "view/detection_session.h"

using namespace geolabeller;
using namespace geolabeller::testing;
namespace ds = geolabeller::detection;
namespace du = geolabeller::view::detection;
namespace ts = geolabeller::raster::trainingset;

namespace {

std::string dir() {
    return std::string(GEOLABELLER_FIXTURES) + "/detection_session/";
}

const Json& cases() {
    static const Json loaded = json_file(dir() + "cases.json");
    return loaded;
}

std::string untoken(const std::string& text, const std::string& src) {
    return with_tokens(text, {{"{SRC}", src}});
}

std::string token(const std::string& text, const std::string& src) {
    return as_tokens(text, {{"{SRC}", src}});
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
        const std::string src = work_folder("detection_session/src");
        for (const Json& image : cases()["images"]) {
            const std::string path = write_image(image["recipe"], src);
            INFO(path);
            CHECK(differences(describe(path), image["describe"]) == "");
        }
        return src;
    }();
    return made;
}

std::filesystem::path work_dir(const std::string& name) {
    const std::filesystem::path out = scratch_root() / "detection_session" / name;
    std::error_code ignored;
    std::filesystem::remove_all(out, ignored);
    std::filesystem::create_directories(out);
    return out;
}

std::vector<du::Place> places_of(const Json& list) {
    std::vector<du::Place> out;
    for (const Json& p : list) out.push_back({p[0].get<double>(), p[1].get<double>()});
    return out;
}

du::ImageFacts facts_of(const Json& f, const std::string& src) {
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

du::Facts all_facts_of(const Json& list, const std::string& src) {
    du::Facts out;
    for (const Json& f : list) out.images.push_back(facts_of(f, src));
    return out;
}

// The oracle's head_weights: each number a uniform draw from numpy's
// Generator in turn, made 32-bit last; normalised by noughts and ones.
ds::HeadWeights head_weights(const Json& spec) {
    NumpyGenerator rng(spec["seed"].get<std::uint64_t>());
    const int outputs = spec["outputs"].get<int>();
    const double scale = spec["scale"].get<double>();
    const double b1 = 1.0 / std::sqrt(512.0);
    const double b2 = 1.0 / std::sqrt(256.0);
    ds::HeadWeights w;
    w.inputs = 512;
    w.outputs = outputs;
    for (int i = 0; i < 256 * 512; ++i) {
        w.layer1_weight.push_back(static_cast<float>(rng.uniform(-b1, b1)));
    }
    for (int i = 0; i < 256; ++i) {
        w.layer1_bias.push_back(static_cast<float>(rng.uniform(-b1, b1)));
    }
    for (int i = 0; i < outputs * 256; ++i) {
        w.layer2_weight.push_back(static_cast<float>(rng.uniform(-b2, b2) * scale));
    }
    std::vector<double> bias;
    for (int i = 0; i < outputs; ++i) bias.push_back(rng.uniform(-b2, b2));
    bias[0] += spec["bias0"].get<double>();
    for (const double b : bias) w.layer2_bias.push_back(static_cast<float>(b));
    w.mean.assign(512, 0.0f);
    w.std.assign(512, 1.0f);
    return w;
}

std::vector<ts::NewRow> rows_of(const Json& rows, const std::string& src) {
    std::vector<ts::NewRow> out;
    for (const Json& r : rows) {
        ts::NewRow row;
        row.path = untoken(r[0].get<std::string>(), src);
        row.x = r[1].get<double>();
        row.y = r[2].get<double>();
        row.class_name = r[3].get<std::string>();
        row.kind = r[4].get<int>();
        row.split = r[5].get<int>();
        out.push_back(row);
    }
    return out;
}

template <class T>
std::vector<T> list_of(const Json& list) {
    std::vector<T> out;
    for (const Json& v : list) out.push_back(v.get<T>());
    return out;
}

// The oracle's digest: sum, sum of squares, the first four numbers.
std::vector<double> digest(const float* f, size_t n) {
    double sum = 0.0;
    double squares = 0.0;
    for (size_t i = 0; i < n; ++i) {
        sum += f[i];
        squares += static_cast<double>(f[i]) * f[i];
    }
    std::vector<double> out = {sum, squares};
    for (size_t i = 0; i < 4; ++i) out.push_back(f[i]);
    return out;
}

// Within the network's difference (1e-4 a number) and half precision's.
bool close_digest(const std::vector<double>& mine, const Json& theirs) {
    if (mine.size() != theirs.size()) return false;
    for (size_t i = 0; i < mine.size(); ++i) {
        const double b = theirs[i].get<double>();
        if (std::abs(mine[i] - b) > 2e-3 * std::max(1.0, std::abs(b))) return false;
    }
    return true;
}

// should_stop that says stop at its ``limit``-th ask.
LearnStop counter(int limit) {
    auto asked = std::make_shared<int>(0);
    return [asked, limit] { return ++*asked >= limit; };
}

struct Told {
    Json list = Json::array();
    LearnProgress progress(const std::string& src = "") {
        return [this, src](const std::string& text, std::int64_t done, std::int64_t total) {
            list.push_back(Json::array({src.empty() ? text : token(text, src), done, total}));
        };
    }
};

void build_set(const std::filesystem::path& path, const std::vector<ts::NewRow>& rows,
               const std::vector<std::int64_t>& removed,
               const std::map<std::string, std::string>& marks,
               const std::vector<std::uint8_t>& images) {
    ts::TrainingSet set(to_utf8(path), 24.0, 40);
    set.append(rows, images, std::vector<float>(rows.size() * ts::kFeatures, 0.0f), marks);
    if (!removed.empty()) set.set_removed(removed);
}

}  // namespace

TEST_CASE("Find Objects' jobs use the Python app's numbers", "[detection_session]") {
    CHECK(std::string(kNetwork) == cases()["network"].get<std::string>());
    const Json& c = cases()["constants"];
    CHECK(ds::kMinLabels == c["min_labels"].get<int>());
    CHECK(ds::kMiningArea == c["mining_area"].get<double>());
    CHECK(ds::kMinedPerImage == c["mined_per_image"].get<int>());
    CHECK(ds::kMinedFloor == c["mined_floor"].get<double>());
    CHECK(ds::kNamerPerClass == c["namer_per_class"].get<int>());
    CHECK(ds::kLookBatch == c["look_batch"].get<int>());
}

TEST_CASE("mining_tiles takes the Python app's tiles from a seed",
          "[detection_session]") {
    for (const Json& c : cases()["tiles"]) {
        std::vector<du::ImageFacts> images;
        for (const Json& i : c["images"]) {
            du::ImageFacts f;
            f.width = i[0].get<int>();
            f.height = i[1].get<int>();
            f.scale = {i[2].get<double>(), i[3].get<double>()};
            images.push_back(f);
        }
        std::vector<const du::ImageFacts*> pointers;
        for (const du::ImageFacts& f : images) pointers.push_back(&f);
        NumpyGenerator rng(c["seed"].get<std::uint64_t>());
        const std::vector<ds::MiningTile> taken =
            ds::mining_tiles(pointers, rng, c["area"].get<double>());
        Json mine = Json::array();
        for (const ds::MiningTile& t : taken) {
            mine.push_back(Json::array(
                {t.image - images.data(),
                 Json::array({t.rect[0], t.rect[1], t.rect[2], t.rect[3]})}));
        }
        INFO("seed " << c["seed"] << ", area " << c["area"] << ", "
                     << images.size() << " images");
        CHECK(mine == c["taken"]);
        CHECK(rng.next_double() == c["next"].get<double>());
    }
}

namespace {

// A mine case of the oracle's: its runs, each from the case's rows.
void check_mine(const std::string& name) {
    const Json& m = cases()[name];
    const std::string& src = image_folder();
    const du::Facts facts = all_facts_of(m["facts"], src);
    std::map<std::string, std::string> marks;
    for (const du::ImageFacts& f : facts.images) marks[f.path] = f.mark;
    const std::vector<ts::NewRow> rows = rows_of(m["rows"], src);
    const std::filesystem::path folder = work_dir(name);
    const std::filesystem::path start = folder / "start.h5";
    build_set(start, rows, list_of<std::int64_t>(m["removed"]), marks,
              std::vector<std::uint8_t>(rows.size() * 40 * 40 * 3, 0));
    const ds::Settings settings = ds::Settings::from_dict(m["settings"]);
    const ds::HeadWeights detector = head_weights(cases()["heads"]["detector"]);
    int n = 0;
    for (const Json& run : m["runs"]) {
        INFO("run " << n << ": seed " << run["seed"] << ", area " << run["area"]);
        const std::filesystem::path path = folder / ("run" + std::to_string(n++) + ".h5");
        std::filesystem::copy_file(start, path);
        ts::TrainingSet set(to_utf8(path), 24.0, 40);
        NumpyGenerator rng(run["seed"].get<std::uint64_t>());
        Told told;
        const LearnStop stop =
            run["stop_at"].is_null() ? LearnStop{} : counter(run["stop_at"].get<int>());
        std::optional<std::int64_t> added;
        bool stopped = false;
        try {
            added = ds::mine(trunk(), detector, set, facts, settings, rng,
                             told.progress(src), stop, run["area"].get<double>());
        } catch (const LearnCancelled&) {
            stopped = true;
        }
        CHECK(stopped == run["stopped"].get<bool>());
        if (!stopped) CHECK(*added == run["added"].get<std::int64_t>());
        CHECK(told.list == run["progress"]);
        const ts::Table table = set.table();
        const Json& want = run["rows"];
        REQUIRE(table.size() == rows.size() + want.size());
        std::vector<std::int64_t> fresh;
        for (size_t i = 0; i < want.size(); ++i) {
            const size_t r = rows.size() + i;
            fresh.push_back(static_cast<std::int64_t>(r));
            const Json& w = want[i];
            INFO("row " << r);
            CHECK(token(table.source_paths.at(static_cast<size_t>(table.sources[r])), src) ==
                  w[0].get<std::string>());
            CHECK(std::abs(table.xs[r] - w[1].get<double>()) < 1e-3);
            CHECK(std::abs(table.ys[r] - w[2].get<double>()) < 1e-3);
            CHECK(table.kinds[r] == w[3].get<int>());
            CHECK(table.split[r] == w[4].get<int>());
            CHECK(table.classes.at(table.labels[r]) == w[5].get<std::string>());
            CHECK(table.removed[r] == w[6].get<bool>());
        }
        CHECK(Json(table.source_marks) == run["source_marks"]);
        if (!fresh.empty()) {
            const std::vector<std::uint8_t> chips = set.images(fresh);
            const std::vector<float> described = set.features(fresh);
            const size_t chip = 40 * 40 * 3;
            for (size_t i = 0; i < fresh.size(); ++i) {
                INFO("row " << fresh[i]);
                CHECK(sha256_hex(std::string(
                          reinterpret_cast<const char*>(chips.data() + i * chip), chip)) ==
                      run["chips"][i].get<std::string>());
                CHECK(close_digest(digest(described.data() + i * ts::kFeatures, ts::kFeatures),
                                   run["described"][i]));
            }
        }
        if (!stopped) CHECK(rng.next_double() == run["next"].get<double>());
    }
}

}  // namespace

TEST_CASE("mine adds the Python app's mistakes, and passes by an image it "
          "cannot read", "[detection_session][network]") {
    check_mine("mine");
}

TEST_CASE("surest_mistakes keeps the surest, none within reach of a surer one",
          "[detection_session]") {
    // 2026-12-10 (Ryan: mining always trains on the most confident errors).
    const PerAxis reach{10.0, 20.0};
    const auto m = [](double score, double x, double y) {
        ds::Mistake out;
        out.score = score;
        out.x = x;
        out.y = y;
        return out;
    };
    const std::vector<ds::Mistake> pool = {
        m(0.5, 0, 0),        // past the cap
        m(0.9, 200, 0),      // as sure as the next 0.9, and before it
        m(0.7, 105, 0),      // within reach of the 0.9 at 100
        m(0.9, 100, 0),
        m(0.65, 110, 0),     // on the edge of its reach: not beyond it
        m(0.6, 300, 0),
        m(0.8, 100, 19),     // within reach down
        m(0.85, 100, 21)};   // beyond it
    const std::vector<ds::Mistake> kept = ds::surest_mistakes(pool, reach, 4);
    std::vector<std::pair<double, double>> places;
    for (const ds::Mistake& k : kept) places.emplace_back(k.x, k.y);
    CHECK(places == std::vector<std::pair<double, double>>{
                        {200, 0}, {100, 0}, {100, 21}, {300, 0}});
    CHECK(ds::surest_mistakes(pool, reach, 2).size() == 2);
    CHECK(ds::surest_mistakes({}, reach, 4).empty());
}

TEST_CASE("mine keeps an image's surest mistakes from every tile, none within "
          "reach of another", "[detection_session][network]") {
    // The seam image: two tiles at the scale, a patch of places across
    // where they meet - of two within reach there, the surer is kept,
    // whichever tile found it.
    const std::string& src = image_folder();
    du::ImageFacts f = facts_of(cases()["mine"]["facts"][0], src);
    f.path = untoken("{SRC}/seam.tif", src);
    f.name = "seam";
    f.width = 2400;
    f.height = 190;
    f.complete = true;
    f.labels.clear();
    f.others.clear();
    f.ignored.clear();
    du::Facts facts;
    facts.images.push_back(f);
    const std::filesystem::path path = work_dir("mine_seam") / "set.h5";
    ts::TrainingSet set(to_utf8(path), 24.0, 40);
    const ds::Settings settings = ds::Settings::from_dict(cases()["mine"]["settings"]);
    NumpyGenerator rng(1);
    const std::int64_t added =
        ds::mine(trunk(), head_weights(cases()["heads"]["detector"]), set, facts,
                 settings, rng);
    const ts::Table table = set.table();
    REQUIRE(static_cast<std::int64_t>(table.size()) == added);
    CHECK(added > 2);
    CHECK(added <= ds::kMinedPerImage);
    const PerAxis reach = du::keep_away_px(f, settings.pixels);
    const double seam = learn::kScanCore / f.scale.x;
    bool by_seam = false;
    for (size_t i = 0; i < table.size(); ++i) {
        by_seam = by_seam || std::abs(table.xs[i] - seam) < 2.0 * reach.x;
        // Top to bottom.
        if (i > 0) CHECK(table.ys[i - 1] <= table.ys[i]);
        for (size_t j = i + 1; j < table.size(); ++j) {
            const double dx = (table.xs[i] - table.xs[j]) / reach.x;
            const double dy = (table.ys[i] - table.ys[j]) / reach.y;
            INFO("rows " << i << " and " << j);
            CHECK(dx * dx + dy * dy > 1.0);
        }
    }
    CHECK(by_seam);
}

namespace {

// The oracle's chip_bytes and look_values.
std::vector<std::uint8_t> chip_bytes(std::uint64_t row) {
    std::vector<std::uint8_t> out(40 * 40 * 3);
    for (std::uint64_t i = 0; i < out.size(); ++i) {
        const std::uint64_t x = ((row * 131u + i) * 2654435761u) & 0xFFFFFFFFu;
        out[i] = static_cast<std::uint8_t>(x >> 24);
    }
    return out;
}

std::vector<float> look_values(std::uint64_t row, std::uint64_t klass) {
    std::vector<float> out;
    for (std::uint64_t v = 0; v < ts::kViews; ++v) {
        for (std::uint64_t k = 0; k < ts::kFeatures; ++k) {
            const std::uint64_t h = ((row * 7919u + v * 613u + k) * 2246822519u) & 0xFFFFFFFFu;
            out.push_back(static_cast<float>(static_cast<double>(h % 1000u) / 1000.0 +
                                             (k % 3u == klass ? 1.0 : 0.0)));
        }
    }
    return out;
}

std::string float_sha(const std::vector<float>& values) {
    return sha256_hex(std::string(reinterpret_cast<const char*>(values.data()),
                                  values.size() * sizeof(float)));
}

// The namer's training set, as the oracle builds it.
std::filesystem::path namer_start() {
    const Json& n = cases()["namer"];
    const std::string src = "{SRC}";   // no image is read from these paths
    const std::vector<ts::NewRow> rows = rows_of(n["rows"], src);
    std::vector<std::uint8_t> images;
    for (std::uint64_t r = 0; r < rows.size(); ++r) {
        const std::vector<std::uint8_t> chip = chip_bytes(r);
        images.insert(images.end(), chip.begin(), chip.end());
    }
    std::vector<std::string> plan;
    for (const Json& p : n["plan"]) plan.push_back(p[0].get<std::string>());
    const std::filesystem::path path = work_dir("namer") / "start.h5";
    build_set(path, rows, list_of<std::int64_t>(n["removed"]),
              {{"{SRC}/a.tif", "m"}, {"{SRC}/b.tif", "m"}}, images);
    const std::vector<std::int64_t> looked = list_of<std::int64_t>(n["looked"]);
    std::vector<float> views;
    for (const std::int64_t r : looked) {
        const std::string& name = rows[static_cast<size_t>(r)].class_name;
        const auto klass = static_cast<std::uint64_t>(
            std::find(plan.begin(), plan.end(), name) - plan.begin());
        const std::vector<float> v = look_values(static_cast<std::uint64_t>(r), klass);
        views.insert(views.end(), v.begin(), v.end());
    }
    ts::TrainingSet set(to_utf8(path), 24.0, 40);
    set.add_looks(looked, views);
    return path;
}

}  // namespace

TEST_CASE("The second look learns from the rows the Python app chooses, "
          "described as it describes them", "[detection_session][network]") {
    const std::filesystem::path start = namer_start();
    int n = 0;
    for (const Json& c : cases()["namer"]["cases"]) {
        const std::vector<std::string> classes = list_of<std::string>(c["classes"]);
        INFO("case " << n << ": " << c["classes"]);
        const std::filesystem::path path =
            start.parent_path() / ("case" + std::to_string(n++) + ".h5");
        std::filesystem::copy_file(start, path);
        ts::TrainingSet set(to_utf8(path), 24.0, 40);
        const ts::Table table = set.table();
        const ds::Settings settings = ds::Settings::from_dict(c["settings"]);
        NumpyGenerator rng(static_cast<std::uint64_t>(settings.seed));
        Told told;
        const ds::NamerInputs in = ds::namer_inputs(trunk(), set, table, classes, settings,
                                                    rng, told.progress());
        CHECK(Json(in.rows) == c["chosen"]);
        CHECK(told.list == c["progress"]);
        CHECK(rng.next_double() == c["next"].get<double>());
        // The rows described, in turn, and their views.
        const ts::Table after = set.table();
        const std::vector<std::int64_t> described(
            after.looked.begin() + static_cast<std::ptrdiff_t>(table.looked.size()),
            after.looked.end());
        CHECK(Json(described) == c["described"]);
        const auto looks = set.looks(described);
        for (size_t i = 0; i < described.size() && i < c["described_views"].size(); ++i) {
            const std::vector<float>& all = looks.at(described[i]);
            for (size_t v = 0; v < ts::kViews; ++v) {
                INFO("row " << described[i] << " view " << v);
                CHECK(close_digest(digest(all.data() + v * ts::kFeatures, ts::kFeatures),
                                   c["described_views"][i][v]));
            }
        }
        // What the fit is given.
        const Json& fit = c["fit"];
        const auto v = static_cast<size_t>(settings.views);
        CHECK(in.X.size() == fit["X_shape"][0].get<size_t>() * ts::kFeatures);
        CHECK(Json(in.fit_y) == fit["y"]);
        CHECK(Json(in.fit_split) == fit["split"]);
        CHECK(fit["outputs"].get<size_t>() == classes.size());
        CHECK(fit["batch"].get<std::int64_t>() == settings.batch);
        CHECK(fit["max_epochs"].get<std::int64_t>() == settings.epochs);
        CHECK(fit["seed"].get<std::int64_t>() == settings.seed);
        REQUIRE(in.alpha.size() == fit["alpha"].size());
        for (size_t k = 0; k < in.alpha.size(); ++k) {
            CHECK(in.alpha[k] == fit["alpha"][k].get<float>());
        }
        CHECK(Json(in.test_y) == c["test_y"]);
        REQUIRE(in.test_views.size() == v);
        if (described.empty()) {
            // Nothing described here: every number is the file's, to the bit.
            CHECK(float_sha(in.X) == fit["X_sha256"].get<std::string>());
            for (size_t k = 0; k < v; ++k) {
                CHECK(float_sha(in.test_views[k]) == c["test_views"][k].get<std::string>());
            }
        }
    }
}

TEST_CASE("fit_namer gives a second look of the classes and views asked, "
          "scored on the test split", "[detection_session][network]") {
    const std::filesystem::path start = namer_start();
    const Json& c = cases()["namer"]["cases"][0];
    const std::filesystem::path path = start.parent_path() / "fit.h5";
    std::filesystem::copy_file(start, path);
    ts::TrainingSet set(to_utf8(path), 24.0, 40);
    const ds::Settings settings = ds::Settings::from_dict(c["settings"]);
    const std::vector<std::string> classes = list_of<std::string>(c["classes"]);
    NumpyGenerator rng(static_cast<std::uint64_t>(settings.seed));
    const ds::FitNamer fitted =
        ds::fit_namer(trunk(), set, set.table(), classes, settings, rng);
    REQUIRE(fitted.namer.has_value());
    CHECK(fitted.namer->classes == classes);
    CHECK(fitted.namer->views == settings.views);
    CHECK(fitted.namer->net_px == 224);
    CHECK(fitted.namer->head.inputs == ts::kFeatures);
    CHECK(fitted.namer->head.outputs == static_cast<int>(classes.size()));
    CHECK(fitted.namer->head.shape_error() == "");
    REQUIRE(fitted.scores.is_object());
    CHECK(fitted.scores["labels"] == Json(cases()["namer"]["cases"][0]["test_y"].size()));
    CHECK(fitted.scores.contains("right"));
    // The same file but no label of the classes: no second look.
    NumpyGenerator again(1);
    const ds::FitNamer none = ds::fit_namer(trunk(), set, set.table(), {"nothing"}, settings,
                                            again);
    CHECK_FALSE(none.namer.has_value());
    CHECK(none.scores.is_null());
}

namespace {

ds::DetectorModel model_of(std::optional<int> views) {
    const Json& heads = cases()["heads"];
    ds::DetectorModel model;
    model.metres = heads["metres"].get<double>();
    model.pixels = heads["pixels"].get<int>();
    model.classes = list_of<std::string>(heads["classes"]);
    model.detector = head_weights(heads["detector"]);
    if (views) {
        ds::NamerWeights namer;
        namer.classes = model.classes;
        namer.head = head_weights(heads["namer"]);
        namer.views = *views;
        namer.net_px = 224;
        model.namer = namer;
    }
    return model;
}

std::vector<du::Source> scan_sources_of(const std::string& src) {
    std::vector<du::Source> out;
    for (const Json& s : cases()["scan"]["sources"]) {
        du::Source source;
        source.path = untoken(s["path"].get<std::string>(), src);
        source.name = s["name"].get<std::string>();
        source.group = s["group"].get<std::string>();
        source.width = s["width"].get<int>();
        source.height = s["height"].get<int>();
        source.scale = {s["scale"][0].get<double>(), s["scale"][1].get<double>()};
        out.push_back(source);
    }
    return out;
}

// A record's text with its numbers taken out: percentages rounded to a
// whole number may fall either side of a half.
std::string without_numbers(const std::string& text) {
    return std::regex_replace(text, std::regex("[0-9]+"), "#");
}

}  // namespace

TEST_CASE("scan_job finds and names what the Python app does",
          "[detection_session][network]") {
    const std::string& src = image_folder();
    const std::vector<du::Source> sources = scan_sources_of(src);
    for (const Json& run : cases()["scan"]["runs"]) {
        const std::optional<int> views =
            run["views"].is_null() ? std::nullopt : std::optional<int>(run["views"].get<int>());
        INFO("views " << run["views"]);
        Told told;
        const ds::ScanResult result = ds::scan_job(trunk(), sources, model_of(views),
                                                   run["threshold"].get<double>(),
                                                   told.progress());
        CHECK(told.list == run["progress"]);
        CHECK(result.summary() == run["summary"].get<std::string>());
        CHECK_FALSE(result.stopped);
        std::vector<std::string> covered;
        for (const std::string& p : result.covered) covered.push_back(token(p, src));
        CHECK(Json(covered) == run["covered"]);
        std::vector<std::string> unreadable;
        for (const auto& [name, why] : result.unreadable) {
            unreadable.push_back(name);
            CHECK_FALSE(why.empty());
        }
        CHECK(Json(unreadable) == run["unreadable"]);
        Json by_image = Json::object();
        for (const auto& [path, records] : result.by_image) {
            by_image[token(path, src)] = records.size();
        }
        CHECK(by_image == run["by_image"]);
        REQUIRE(result.records.size() == run["records"].size());
        for (size_t i = 0; i < result.records.size(); ++i) {
            const Json& mine = result.records[i];
            const Json& want = run["records"][i];
            INFO("record " << i << ": " << want.dump());
            std::vector<std::string> keys, wanted;
            for (const auto& [k, _] : mine.items()) keys.push_back(k);
            for (const auto& [k, _] : want.items()) wanted.push_back(k);
            CHECK(keys == wanted);
            CHECK(token(mine["image"].get<std::string>(), src) == want["image"].get<std::string>());
            CHECK(mine["image_width"] == want["image_width"]);
            CHECK(mine["image_height"] == want["image_height"]);
            CHECK(std::abs(mine["x"].get<double>() - want["x"].get<double>()) < 0.011);
            CHECK(std::abs(mine["y"].get<double>() - want["y"].get<double>()) < 0.011);
            CHECK(mine["class"] == want["class"]);
            CHECK(std::abs(mine["score"].get<double>() - want["score"].get<double>()) < 2.1e-4);
            CHECK(std::abs(mine["class_score"].get<double>() -
                           want["class_score"].get<double>()) < 2.1e-4);
            CHECK(mine["size_px"] == want["size_px"]);
            CHECK(without_numbers(mine["description"].get<std::string>()) ==
                  without_numbers(want["description"].get<std::string>()));
        }
    }
}

TEST_CASE("scan_job keeps what it did when stopped", "[detection_session][network]") {
    const std::string& src = image_folder();
    const std::vector<du::Source> sources = scan_sources_of(src);
    // Stopped before it begins.
    Told told;
    ds::ScanResult result =
        ds::scan_job(trunk(), sources, model_of(std::nullopt), 0.6, told.progress(), counter(1));
    CHECK(result.stopped);
    CHECK(result.covered.empty());
    CHECK(result.summary() == "0 proposals on 0 images; stopped early");
    CHECK(told.list == Json::array({Json::array({"Done", 300, 300})}));
    // Stopped in the third image (wide's second tile): the first is kept,
    // the second was passed by.
    const Json& full = cases()["scan"]["runs"][1];
    result = ds::scan_job(trunk(), sources, model_of(std::nullopt), 0.6, {}, counter(5));
    CHECK(result.stopped);
    REQUIRE(result.covered.size() == 1);
    CHECK(token(result.covered[0], src) == full["covered"][0].get<std::string>());
    CHECK(result.records.size() == full["by_image"]["{SRC}/field.tif"].get<size_t>());
    CHECK(result.unreadable.size() == 1);
    CHECK(result.summary() == "3 proposals on 1 image; 1 could not be read; stopped early");
}

TEST_CASE("A detector made for another network is refused, not read past",
          "[detection_session][network]") {
    CHECK_NOTHROW(ds::check_runnable(model_of(8)));
    // A head taking 8 numbers a place, as an edited file or another
    // network's would: refused as it is read...
    ds::DetectorModel narrow = model_of(std::nullopt);
    narrow.detector.inputs = 8;
    narrow.detector.layer1_weight.resize(256 * 8);
    narrow.detector.mean.assign(8, 0.0f);
    narrow.detector.std.assign(8, 1.0f);
    CHECK_THROWS_AS(ds::check_runnable(narrow), std::invalid_argument);
    ds::DetectorModel wide = model_of(8);
    wide.namer->head.inputs = 1024;
    wide.namer->head.layer1_weight.resize(256 * 1024);
    wide.namer->head.mean.assign(1024, 0.0f);
    wide.namer->head.std.assign(1024, 1.0f);
    CHECK_THROWS_AS(ds::check_runnable(wide), std::invalid_argument);
    // ...and a run given one anyway reads no image with it.
    const std::vector<du::Source> sources = scan_sources_of(image_folder());
    const ds::ScanResult result = ds::scan_job(trunk(), sources, narrow, 0.5);
    CHECK(result.records.empty());
    CHECK(result.covered.empty());
    REQUIRE_FALSE(result.unreadable.empty());
    CHECK(result.unreadable[0].second.find("takes 8 numbers a place") != std::string::npos);
}

TEST_CASE("scan_sources picks the images a run looks at, as the Python app "
          "does", "[detection_session]") {
    const Json update = json_file(std::string(GEOLABELLER_FIXTURES) +
                                  "/detection_update/cases.json");
    const Json& facts = update["facts"];
    const Project project = load_project(from_utf8(
        std::string(GEOLABELLER_FIXTURES) + "/detection_update/" +
        facts["project"].get<std::string>()));
    ds::Notes notes;
    for (const Json& id : facts["notes"]["imported"]) notes.imported.insert(id.get<LabelId>());
    for (const auto& [path, places] : facts["notes"]["ignored"].items()) {
        for (const Json& p : places) {
            notes.ignored[path].emplace_back(p[0].get<double>(), p[1].get<double>());
        }
    }
    std::vector<const ImageEntry*> images;
    for (const auto& image : project.images()) images.push_back(image.get());
    for (const Json& c : cases()["sources"]) {
        const SnippetSpec spec(c["metres"].get<double>(), c["pixels"].get<int>());
        INFO("square " << spec.metres << " m at " << spec.pixels << " px");
        const ds::ScanSources got = ds::scan_sources(project, images, spec, notes);
        CHECK(got.no_ground == c["no_ground"].get<std::int64_t>());
        REQUIRE(got.sources.size() == c["sources"].size());
        for (size_t i = 0; i < got.sources.size(); ++i) {
            const du::Source& s = got.sources[i];
            const Json& w = c["sources"][i];
            INFO(w.dump());
            CHECK(s.path == w["path"].get<std::string>());
            CHECK(s.name == w["name"].get<std::string>());
            CHECK(s.group == w["group"].get<std::string>());
            CHECK(s.width == w["width"].get<int>());
            CHECK(s.height == w["height"].get<int>());
            CHECK(same_number(s.scale.x, w["scale"][0].get<double>()));
            CHECK(same_number(s.scale.y, w["scale"][1].get<double>()));
            CHECK(differences(s.display.to_json(), w["display"]) == "");
            CHECK(same_number(ds::square_px(s.scale, spec), w["square_px"].get<double>()));
            CHECK(s.objects.empty());
        }
    }
    // Not georeferenced, or labelled in full: not looked at.
    CHECK(ds::scan_sources(project, {}, SnippetSpec(24.0, 100), notes).sources.empty());
}

TEST_CASE("The training's signature is the Python app's", "[detection_session]") {
    const du::Facts facts = all_facts_of(cases()["mine"]["facts"], "{SRC}");
    for (const Json& c : cases()["signature"]) {
        INFO(c.dump());
        CHECK(ds::training_signature(facts, ds::Settings::from_dict(c["settings"]),
                                     list_of<std::string>(c["classes"])) ==
              c["signature"].get<std::string>());
    }
}

namespace {

// Two of the GeoTIFFs, fully labelled: 12 cars on the field, 10 trucks
// across the wide one.
du::Facts training_facts(const std::string& src) {
    du::Facts facts;
    du::ImageFacts field;
    field.path = src + "/field.tif";
    field.name = "field";
    field.group = "g";
    field.width = 300;
    field.height = 260;
    field.scale = {0.9, 0.9};
    field.mark = "m-field";
    field.complete = true;
    for (int i = 0; i < 12; ++i) {
        field.labels.push_back({static_cast<LabelId>(i + 1), "", 30.0 + 60.0 * (i % 4),
                                40.0 + 70.0 * (i / 4), "car"});
    }
    du::ImageFacts wide = field;
    wide.path = src + "/wide.tif";
    wide.name = "wide";
    wide.width = 2300;
    wide.height = 820;
    wide.mark = "m-wide";
    wide.labels.clear();
    for (int i = 0; i < 10; ++i) {
        wide.labels.push_back({static_cast<LabelId>(i + 20), "", 100.0 + 210.0 * i,
                               200.0 + 40.0 * (i % 3), "truck"});
    }
    facts.images = {field, wide};
    return facts;
}

ds::Settings quick_settings() {
    ds::Settings s;
    s.metres = 24.0;
    s.pixels = 40;
    s.ratio = 2.0;
    s.epochs = 3;
    s.mining = 1;
    s.second_look = true;
    s.views = 1;
    s.seed = 5;
    return s;
}

bool said(const Json& told, const std::string& text) {
    return std::any_of(told.begin(), told.end(),
                       [&](const Json& t) { return t[0].get<std::string>() == text; });
}

}  // namespace

TEST_CASE("train_job learns a detector and its second look from the "
          "labels, and says what it learnt from", "[detection_session][network]") {
    const std::string& src = image_folder();
    const du::Facts facts = training_facts(src);
    const std::string set_path = to_utf8(work_dir("train") / "set.h5");
    const ds::Settings settings = quick_settings();
    Told told;
    const ds::TrainResult result = ds::train_job(trunk(), facts, {"truck", "car"}, settings,
                                                 set_path, "the signature", told.progress());
    const ds::DetectorModel& model = result.model;
    CHECK(model.classes == std::vector<std::string>{"truck", "car"});
    CHECK(model.metres == 24.0);
    CHECK(model.pixels == 40);
    CHECK(model.detector.inputs == ts::kFeatures);
    CHECK(model.detector.outputs == 3);
    CHECK(model.detector.shape_error() == "");
    CHECK(model.settings == settings.to_dict());
    CHECK(model.signature == "the signature");
    CHECK(model.check.is_null());
    CHECK(model.training_set == set_path);
    CHECK(std::regex_match(model.trained_at,
                           std::regex("[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z")));
    // The report, in the Python app's order.
    std::vector<std::string> keys;
    for (const auto& [k, _] : model.report.items()) keys.push_back(k);
    CHECK(keys == std::vector<std::string>{"epochs", "best_epoch", "validation_loss", "labels",
                                           "hard_negatives", "mined", "split"});
    CHECK(model.report["epochs"].get<int>() <= 3);
    CHECK(model.report["best_epoch"].get<int>() <= model.report["epochs"].get<int>());
    const double loss = model.report["validation_loss"].get<double>();
    CHECK(loss == round_decimal(loss, 5));
    REQUIRE(result.mined.size() == 1);
    CHECK(model.report["mined"] == Json(result.mined));
    CHECK(model.report["labels"].get<std::int64_t>() == 22);
    CHECK(model.report["labels"] == model.counts["labels"]);
    CHECK(model.report["hard_negatives"] == model.counts["hard_negatives"]);
    CHECK(model.report["split"] == model.counts["split"]);
    std::int64_t in_splits = 0;
    for (const char* split : {"train", "validate", "test"}) {
        in_splits += model.counts["split"][split]["labels"].get<std::int64_t>() +
                     model.counts["split"][split]["hard_negatives"].get<std::int64_t>();
    }
    CHECK(in_splits == model.counts["labels"].get<std::int64_t>() +
                           model.counts["hard_negatives"].get<std::int64_t>());
    keys.clear();
    for (const auto& [k, _] : model.counts.items()) keys.push_back(k);
    CHECK(keys == std::vector<std::string>{"labels", "hard_negatives", "images", "split"});
    CHECK(model.counts["images"].get<int>() == 2);
    // Scores of both, the second look's views as asked.
    REQUIRE(model.scores.has_value());
    keys.clear();
    for (const auto& [k, _] : model.scores->items()) keys.push_back(k);
    CHECK(keys == std::vector<std::string>{"detector", "namer"});
    REQUIRE(model.namer.has_value());
    CHECK(model.namer->classes == model.classes);
    CHECK(model.namer->views == 1);
    // The file as it is after.
    REQUIRE(result.held.has_value());
    CHECK(result.held->rows > 22);
    CHECK(result.held->mistakes == result.mined[0]);
    CHECK(result.applied.added.at("label") == 22);
    CHECK(result.seconds > 0.0);
    CHECK(said(told.list, "Comparing the training set with the labels"));
    CHECK(said(told.list, "Reading the training set"));
    CHECK(said(told.list, "Looking for its mistakes (round 1 of 1)"));
    CHECK(said(told.list, "Describing the labels' snippets for the second look"));

    // No mining, no second look: none of either.
    ds::Settings plain = settings;
    plain.mining = 0;
    plain.second_look = false;
    const ds::TrainResult again =
        ds::train_job(trunk(), facts, {"car", "truck"}, plain, set_path);
    CHECK(again.mined.empty());
    CHECK(again.model.report["mined"] == Json::array());
    CHECK_FALSE(again.model.namer.has_value());
    REQUIRE(again.model.scores.has_value());
    CHECK_FALSE(again.model.scores->contains("namer"));
    CHECK(again.model.classes == std::vector<std::string>{"car", "truck"});
}

TEST_CASE("fit_detector refuses a train split with no ground to learn",
          "[detection_session]") {
    // 2026-12-10: with no hard negative in the train split the detector
    // learnt that everything is an object, scored perfectly on a test split
    // of labels only, then proposed hundreds of places on bare ground.
    const std::filesystem::path path = work_dir("no_ground") / "set.h5";
    ts::TrainingSet set(to_utf8(path), 24.0, 40);
    ts::Table table;
    table.classes = {"car", ts::kHardNegative};
    const auto add = [&](int kind, std::uint8_t split) {
        table.labels.push_back(kind == ts::kLabel ? 0 : 1);
        table.kinds.push_back(static_cast<std::uint8_t>(kind));
        table.gt.push_back(kind == ts::kLabel);
        table.split.push_back(split);
        table.removed.push_back(false);
        table.label_ids.push_back(static_cast<std::int64_t>(table.labels.size()));
        table.sources.push_back(0);
        table.xs.push_back(10.0);
        table.ys.push_back(10.0);
        table.object_ids.emplace_back();
    };
    for (int i = 0; i < 12; ++i) add(ts::kLabel, static_cast<std::uint8_t>(i % 3));
    // Ground in the validate and test splits only: still none to learn.
    add(ts::kBackground, ts::kValidate);
    add(ts::kBackground, ts::kTest);
    NumpyGenerator rng(0);
    try {
        ds::fit_detector(set, table, {"car"}, ds::Settings(), rng);
        FAIL("a train split of labels only was learnt from");
    } catch (const LearnRefused& e) {
        CHECK(std::string(e.what()) == ds::kNoGroundToLearn);
    }
}

TEST_CASE("train_job refuses a negative seed and a set with no class to "
          "learn, in the Python app's words", "[detection_session][network]") {
    const std::string& src = image_folder();
    const du::Facts facts = training_facts(src);
    const std::string set_path = to_utf8(work_dir("refuse") / "set.h5");
    ds::Settings settings = quick_settings();
    settings.seed = -1;
    try {
        ds::train_job(trunk(), facts, {"car"}, settings, set_path);
        FAIL("a negative seed was taken");
    } catch (const LearnRefused& e) {
        CHECK(std::string(e.what()) == "expected non-negative integer");
    }
    CHECK_FALSE(std::filesystem::exists(from_utf8(set_path)));
    settings.seed = 0;
    settings.left_out = {"car", "truck"};
    try {
        ds::train_job(trunk(), facts, {"car"}, settings, set_path);
        FAIL("nothing to learn was taken");
    } catch (const LearnRefused& e) {
        CHECK(std::string(e.what()) ==
              "no class has 10 labels in the training set to learn from");
    }
    // update_job brought it up to date first, as the Python app does.
    const ds::UpdateResult updated = ds::update_job(trunk(), facts, settings, set_path);
    CHECK(updated.applied.added.empty());
    REQUIRE(updated.held.has_value());
    CHECK(updated.held->labels ==
          std::vector<std::pair<std::string, std::int64_t>>{{"car", 12}, {"truck", 10}});
}

TEST_CASE("update_job brings a new training set up to date and says what "
          "it holds", "[detection_session][network]") {
    const std::string& src = image_folder();
    du::Facts facts = training_facts(src);
    const std::string set_path = to_utf8(work_dir("update") / "set.h5");
    Told told;
    const ds::UpdateResult result =
        ds::update_job(trunk(), facts, quick_settings(), set_path, told.progress());
    CHECK(result.applied.added.at("label") == 22);
    CHECK(result.applied.added.at("background") > 0);
    CHECK(result.applied.removed == 0);
    REQUIRE(result.held.has_value());
    CHECK(result.held->rows == 22 + result.applied.added.at("background"));
    CHECK(result.held->metres == 24.0);
    CHECK(result.held->pixels == 40);
    CHECK(told.list[0] == Json::array({"Comparing the training set with the labels", 0, 1}));
    // A stop before the first square read: LearnCancelled.
    facts.images[0].labels.push_back({99, "", 150.0, 130.0, "car"});
    CHECK_THROWS_AS(ds::update_job(trunk(), facts, quick_settings(), set_path, {}, counter(1)),
                    LearnCancelled);
}
