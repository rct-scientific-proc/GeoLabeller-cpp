// Find Objects' numbers against the Python app's app/detection
// (tests/oracle/make_detection_fixtures.py): numpy's choice and bounded
// draws one after another on one generator; session.choose_rows (its
// hard negatives drawn as numpy draws them) and taught_in on tables given
// row by row and on large ones made by a formula; the test split's scores
// and their one line; evaluate.py's match, summary and per_class_recall;
// Settings.from_dict and to_dict; and the project's rules (class_counts,
// class_order, taught_classes, is_complete, needs_scan, square_px).
//
// Everything is compared as the Python app writes it: JSON text for JSON
// text (json.dumps), numbers to the bit.
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/detection_scores.h"
#include "core/detection_settings.h"
#include "core/json.h"
#include "core/project.h"
#include "core/python_json.h"
#include "core/python_random.h"
#include "core/python_text.h"
#include "core/sha256.h"
#include "core/snippet_spec.h"
#include "fixture_values.h"
#include "raster/training_set.h"
#include "view/detection_session.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using namespace geolabeller::detection;
namespace ts = geolabeller::raster::trainingset;

namespace {

std::string fixtures() {
    return std::string(GEOLABELLER_FIXTURES) + "/detection";
}

// A fixture read as Python reads it (NaN and Infinity allowed).
Json fixture(const std::string& name) {
    return python_json_load(file_bytes(fixtures() + "/" + name));
}

// json.dumps(value): one line, ", " and ": ", every character past ASCII
// escaped.
std::string dumps(const Json& value) {
    return dump_python(value, std::nullopt, true);
}

std::vector<std::string> strings_of(const Json& list) {
    std::vector<std::string> out;
    for (const Json& item : list) out.push_back(item.get<std::string>());
    return out;
}

std::vector<std::int64_t> ints_of(const Json& list) {
    std::vector<std::int64_t> out;
    for (const Json& item : list) out.push_back(item.get<std::int64_t>());
    return out;
}

std::vector<float> floats_of(const Json& list) {
    std::vector<float> out;
    for (const Json& item : list) out.push_back(static_cast<float>(item.get<double>()));
    return out;
}

// -- tables ------------------------------------------------------------------------

ts::Table table_of(const Json& spec) {
    ts::Table table;
    table.classes = strings_of(spec["classes"]);
    for (const Json& v : spec["labels"]) table.labels.push_back(v.get<std::uint16_t>());
    for (const Json& v : spec["kinds"]) {
        table.kinds.push_back(v.get<std::uint8_t>());
        table.gt.push_back(v.get<int>() == ts::kLabel);
    }
    for (const Json& v : spec["split"]) table.split.push_back(v.get<std::uint8_t>());
    for (const Json& v : spec["removed"]) table.removed.push_back(v.get<bool>());
    const size_t n = table.labels.size();
    table.label_ids.assign(n, -1);
    table.sources.assign(n, 0);
    table.xs.assign(n, 0.0);
    table.ys.assign(n, 0.0);
    table.object_ids.assign(n, "");
    return table;
}

// The oracle's formula_table, row by row.
ts::Table formula_table(std::int64_t n, const std::vector<std::string>& classes,
                        std::uint64_t seed) {
    const std::uint64_t k = classes.size();
    Json spec = {{"classes", classes}, {"labels", Json::array()},
                 {"kinds", Json::array()}, {"split", Json::array()},
                 {"removed", Json::array()}};
    for (std::uint64_t r = 0; r < static_cast<std::uint64_t>(n); ++r) {
        const std::uint64_t h = (r * 2654435761ULL + seed * 97) % 4294967296ULL;
        const std::uint64_t kind =
            h % 13 < 2 ? 0 : ((h >> 4) % 5 ? 1 + (h >> 8) % 3 : 1);
        spec["kinds"].push_back(kind);
        spec["labels"].push_back(kind == 0 ? (h >> 12) % (k - 1) : k - 1);
        spec["split"].push_back((h >> 16) % 7 % 3);
        spec["removed"].push_back((h >> 20) % 23 == 0);
    }
    return table_of(spec);
}

const std::map<std::string, ts::Table>& tables() {
    static const std::map<std::string, ts::Table> made = [] {
        std::map<std::string, ts::Table> out;
        const Json rows = fixture("rows.json");
        for (const auto& [name, entry] : rows["tables"].items()) {
            if (entry.contains("table")) {
                out.emplace(name, table_of(entry["table"]));
            } else {
                const Json& f = entry["formula"];
                out.emplace(name, formula_table(f["n"].get<std::int64_t>(),
                                                strings_of(f["classes"]),
                                                f["seed"].get<std::uint64_t>()));
            }
        }
        return out;
    }();
    return made;
}

std::string label_of(const Json& c) {
    return c["table"].get<std::string>() + " " + dumps(c["classes"]) +
           " ratio " + dumps(c["ratio"]) + " seed " + dumps(c["seed"]);
}

}  // namespace

// -- numpy's draws ----------------------------------------------------------------

TEST_CASE("bounded and choice draw as numpy's Generator does, one after another",
          "[detection_scores]") {
    const Json cases = fixture("random.json");
    REQUIRE(cases.size() == 4);
    int choices = 0;
    for (const Json& c : cases) {
        NumpyGenerator g(c["seed"].get<std::uint64_t>());
        int step_no = 0;
        for (const Json& step : c["steps"]) {
            INFO("seed " << c["seed"] << " step " << step_no++ << " " << dumps(step).substr(0, 120));
            const std::string op = step["op"].get<std::string>();
            if (op == "bounded") {
                const std::uint64_t max = std::stoull(step["max"].get<std::string>());
                CHECK(std::to_string(g.bounded(max)) == step["value"].get<std::string>());
            } else if (op == "random") {
                CHECK(same_number(g.next_double(), step["value"].get<double>()));
            } else {
                const std::vector<std::int64_t> picks = g.choice_without_replacement(
                    step["n"].get<std::int64_t>(), step["size"].get<std::int64_t>());
                CHECK(static_cast<std::int64_t>(picks.size()) == step["count"].get<std::int64_t>());
                if (step.contains("picks")) CHECK(dumps(Json(picks)) == dumps(step["picks"]));
                CHECK(sha256_hex(dumps(Json(picks))) == step["sha256"].get<std::string>());
                ++choices;
            }
        }
    }
    CHECK(choices == 4 * 12);
}

TEST_CASE("choice refuses what numpy refuses", "[detection_scores]") {
    NumpyGenerator g(0);
    CHECK_THROWS_AS(g.choice_without_replacement(3, 4), std::invalid_argument);
    CHECK_THROWS_AS(g.choice_without_replacement(3, -1), std::invalid_argument);
    CHECK(g.choice_without_replacement(0, 0).empty());
}

// -- the rows a fit learns from --------------------------------------------------

TEST_CASE("choose_rows takes the Python app's rows, its draws numpy's",
          "[detection_scores]") {
    const Json rows = fixture("rows.json");
    REQUIRE(rows["choose"].size() == 56);
    for (const Json& c : rows["choose"]) {
        INFO(label_of(c));
        const ts::Table& table = tables().at(c["table"].get<std::string>());
        NumpyGenerator g(c["seed"].get<std::uint64_t>());
        const Chosen chosen = choose_rows(table, strings_of(c["classes"]),
                                          c["ratio"].get<double>(), g);
        const Json& want = c["chosen"];
        CHECK(static_cast<std::int64_t>(chosen.rows.size()) == want["count"].get<std::int64_t>());
        CHECK(dumps(chosen.counts()) == want["counts"].get<std::string>());
        const Json three = Json::array({Json(chosen.rows), Json(chosen.y), Json(chosen.split)});
        CHECK(sha256_hex(dumps(three)) == want["sha256"].get<std::string>());
        if (want.contains("rows")) {
            CHECK(dumps(Json(chosen.rows)) == dumps(want["rows"]));
            CHECK(dumps(Json(chosen.y)) == dumps(want["y"]));
            CHECK(dumps(Json(chosen.split)) == dumps(want["split"]));
        }
        CHECK(chosen.classes == strings_of(c["classes"]));
        // The generator is left where numpy's is.
        CHECK(same_number(g.next_double(), c["after"].get<double>()));
    }
}

TEST_CASE("choose_rows: a NaN ratio is refused, as Python cannot floor one",
          "[detection_scores]") {
    const ts::Table& table = tables().at("small");
    NumpyGenerator g(0);
    CHECK_THROWS_AS(choose_rows(table, {"car"}, std::nan(""), g), std::invalid_argument);
}

TEST_CASE("taught_in teaches the Python app's classes in its order",
          "[detection_scores]") {
    const Json rows = fixture("rows.json");
    REQUIRE(rows["taught"].size() == 28);
    for (const Json& c : rows["taught"]) {
        INFO(c["table"].get<std::string>() << " order " << dumps(c["order"])
                                           << " left out " << dumps(c["left_out"]));
        Settings settings;
        settings.left_out = strings_of(c["left_out"]);
        CHECK(dumps(Json(taught_in(tables().at(c["table"].get<std::string>()), settings,
                                   strings_of(c["order"])))) == dumps(c["taught"]));
    }
}

// -- the test split's scores -----------------------------------------------------

TEST_CASE("detector_scores and its line are the Python app's",
          "[detection_scores]") {
    const Json scores = fixture("scores.json");
    REQUIRE(scores["detector"].size() == 11);
    for (const Json& c : scores["detector"]) {
        INFO(c["name"].get<std::string>());
        const std::vector<float> probs = floats_of(c["probs"]);
        const std::vector<std::int64_t> y = ints_of(c["y"]);
        const Json got = detector_scores(probs, c["outputs"].get<size_t>(), y,
                                         strings_of(c["classes"]),
                                         c["threshold"].get<double>());
        CHECK(dumps(got) == c["json"].get<std::string>());
        CHECK(scores_summary(Json{{"detector", got}, {"namer", nullptr}}) ==
              c["summary"].get<std::string>());
    }
}

TEST_CASE("detector_scores refuses probabilities that are not a row per label",
          "[detection_scores]") {
    const std::vector<float> probs = {0.5f, 0.5f, 0.2f};
    const std::vector<std::int64_t> y = {0, 1};
    CHECK_THROWS_AS(detector_scores(probs, 2, y, {"a"}, 0.5), std::invalid_argument);
}

TEST_CASE("namer_scores are the Python app's", "[detection_scores]") {
    const Json scores = fixture("scores.json");
    REQUIRE(scores["namer"].size() == 4);
    for (const Json& c : scores["namer"]) {
        INFO(c["name"].get<std::string>());
        const std::vector<float> probs = floats_of(c["probs"]);
        const std::vector<std::int64_t> y = ints_of(c["y"]);
        CHECK(dumps(namer_scores(probs, c["outputs"].get<size_t>(), y,
                                 strings_of(c["classes"]))) ==
              c["json"].get<std::string>());
    }
}

TEST_CASE("average_precision is the Python app's to the bit", "[detection_scores]") {
    const Json scores = fixture("scores.json");
    REQUIRE(scores["average_precision"].size() == 9);
    for (const Json& c : scores["average_precision"]) {
        INFO(c["name"].get<std::string>());
        const std::vector<float> s = floats_of(c["scores"]);
        std::vector<bool> truth;
        for (const Json& t : c["truth"]) truth.push_back(t.get<bool>());
        const double got = average_precision(s, truth);
        INFO("got " << python_float_repr(got) << " want " << dumps(c["value"]));
        CHECK(same_number(got, c["value"].get<double>()));
    }
}

TEST_CASE("scores_summary writes the Python app's line from what a file holds",
          "[detection_scores]") {
    const Json scores = fixture("scores.json");
    REQUIRE(scores["summary"].size() == 7);
    for (const Json& c : scores["summary"]) {
        INFO(c["name"].get<std::string>());
        CHECK(scores_summary(python_json_load(c["scores"].get<std::string>())) ==
              c["text"].get<std::string>());
    }
    // A key the line needs, missing: Python's KeyError.
    CHECK_THROWS_AS(scores_summary(Json{{"detector", {{"labels", 3}}}}), std::out_of_range);
}

TEST_CASE("score_ratio is round(a / b, 4), or null", "[detection_scores]") {
    CHECK(dumps(score_ratio(1, 3)) == "0.3333");
    CHECK(dumps(score_ratio(2, 3)) == "0.6667");
    CHECK(dumps(score_ratio(0, 0)) == "null");
    CHECK(dumps(score_ratio(5, 5)) == "1.0");
}

// -- proposals against known objects ---------------------------------------------

TEST_CASE("evaluate: match, summary and per_class_recall are the Python app's",
          "[detection_scores]") {
    const Json cases = fixture("evaluate.json");
    REQUIRE(cases.size() == 6);
    for (const Json& c : cases) {
        INFO(c["name"].get<std::string>());
        std::vector<Proposed> proposals;
        for (const Json& p : c["proposals"]) {
            proposals.push_back({p[0].get<std::string>(), p[1].get<double>(),
                                 p[2].get<double>(), p[3].get<std::string>(),
                                 p[4].get<double>()});
        }
        std::vector<Known> known;
        for (const Json& k : c["known"]) {
            known.push_back({k[0].get<std::string>(), k[1].get<double>(), k[2].get<double>(),
                             k[3].get<std::string>(), k[4].get<double>(), k[5].get<bool>()});
        }
        const std::vector<MatchRecord> records = match(proposals, known);
        Json listed = Json::array();
        for (const MatchRecord& r : records) listed.push_back(r.to_json());
        CHECK(dumps(listed) == c["records"].get<std::string>());
        CHECK(dumps(summary(records, known, c["images"].get<std::int64_t>()).to_json()) ==
              c["summary"].get<std::string>());
        Json per_class = Json::object();
        for (const auto& [name, recall] : per_class_recall(records, known,
                                                           c["threshold"].get<double>())) {
            per_class[name] = recall;
        }
        CHECK(dumps(per_class) == c["per_class"].get<std::string>());
    }
}

// -- the settings ------------------------------------------------------------------

TEST_CASE("Settings.from_dict and to_dict are the Python app's", "[detection_scores]") {
    const Json cases = fixture("settings.json");
    REQUIRE(cases.size() == 75);
    for (const Json& c : cases) {
        INFO(c["input"].get<std::string>());
        const Settings settings =
            Settings::from_dict(python_json_load(c["input"].get<std::string>()));
        CHECK(dumps(settings.to_dict()) == c["output"].get<std::string>());
        const std::array<double, 3> shares = settings.shares();
        for (size_t i = 0; i < 3; ++i) CHECK(same_number(shares[i], c["shares"][i].get<double>()));
        // What to_dict writes, read back, is the same settings.
        CHECK(dumps(Settings::from_dict(settings.to_dict()).to_dict()) == dumps(settings.to_dict()));
    }
}

TEST_CASE("Settings: an infinite number for a whole one is left at its default",
          "[detection_scores]") {
    // Python's OverflowError escaped from_dict until 2026-12-09.
    const Settings read = Settings::from_dict(
        python_json_load(R"({"pixels": Infinity, "seed": -Infinity, "epochs": 50})"));
    CHECK(read.pixels == 100);
    CHECK(read.seed == 0);
    CHECK(read.epochs == 50);
    // A NaN is ValueError, which from_dict passes by too.
    CHECK(Settings::from_dict(python_json_load(R"({"seed": NaN})")).seed == 0);
    const Settings zero{0.0, 100};
    CHECK_THROWS_AS(zero.spec(), std::invalid_argument);
}

// -- the project -------------------------------------------------------------------

TEST_CASE("the project's rules are the Python app's", "[detection_scores]") {
    const Json c = fixture("project.json");
    Project project;
    project.classes = strings_of(c["project"]["classes"]);
    for (const Json& im : c["project"]["images"]) {
        const std::string path = im["path"].get<std::string>();
        ImageEntry& entry = project.add_image(path, path.substr(8, 5));
        entry.hard_negative_source = im["hard_negative_source"].get<bool>();
        for (const Json& lb : im["labels"]) {
            Label label;
            label.id = lb[0].get<LabelId>();
            label.class_name = lb[1].get<std::string>();
            label.review = lb[2].get<std::string>();
            entry.labels.push_back(label);
        }
    }
    Notes notes;
    for (const Json& id : c["imported"]) notes.imported.insert(id.get<LabelId>());

    std::map<std::string, std::int64_t> want;
    for (const auto& [name, count] : c["class_counts"].items()) {
        want[name] = count.get<std::int64_t>();
    }
    CHECK(class_counts(project) == want);
    CHECK(class_order(project) == strings_of(c["class_order"]));
    REQUIRE(c["taught"].size() == 3);
    for (const Json& t : c["taught"]) {
        Settings settings;
        settings.left_out = strings_of(t["left_out"]);
        CHECK(taught_classes(project, settings) == strings_of(t["taught"]));
    }
    REQUIRE(c["images"].size() == 7);
    for (const Json& im : c["images"]) {
        INFO(im["path"].get<std::string>());
        const ImageEntry* entry = project.image(im["path"].get<std::string>());
        REQUIRE(entry != nullptr);
        CHECK(is_complete(*entry, notes) == im["complete"].get<bool>());
        CHECK(is_complete(*entry, Notes{}) == im["complete_without_notes"].get<bool>());
        CHECK(needs_scan(*entry, notes) == im["needs_scan"].get<bool>());
    }
    REQUIRE(c["square_px"].size() == 5);
    for (const Json& s : c["square_px"]) {
        INFO(dumps(s));
        const PerAxis scale{s["scale"][0].get<double>(), s["scale"][1].get<double>()};
        const SnippetSpec spec(s["metres"].get<double>(), s["pixels"].get<int>());
        CHECK(same_number(square_px(scale, spec), s["value"].get<double>()));
    }
}
