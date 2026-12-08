// Model Review's review file read and matched onto a project, against the
// Python app's app/model_review/ledger.py and source.py
// (tests/oracle/make_review_source_fixtures.py made the fixtures).
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/json.h"
#include "core/project.h"
#include "core/project_io.h"
#include "core/python_json.h"
#include "core/python_text.h"
#include "core/review_ledger.h"
#include "core/review_source.h"
#include "fixture_values.h"
#include "json_compare.h"
#include "review_values.h"
#include "scratch.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/review_source/";

const Json& fixture(const std::string& name) {
    static std::map<std::string, Json> files;
    auto found = files.find(name);
    if (found == files.end()) {
        found = files.emplace(name, read_json(kFixtures + name)).first;
    }
    return found->second;
}

void check_candidate(const Candidate& c, const Json& want) {
    CHECK(c.index == want["index"].get<std::int64_t>());
    CHECK(c.image == want["image"].get<std::string>());
    check_number(c.x, want["x"]);
    check_number(c.y, want["y"]);
    check_optional(c.image_width, want["image_width"]);
    check_optional(c.image_height, want["image_height"]);
    CHECK(c.predicted == want["predicted"].get<std::string>());
    check_number(c.score, want["score"]);
    check_note(c.review, want["review"]);
    CHECK(c.description == want["description"].get<std::string>());
    CHECK(c.name() == want["name"].get<std::string>());
}

void check_parsed(const ParsedCandidates& parsed, const Json& want) {
    CHECK(parsed.malformed == want["malformed"].get<std::int64_t>());
    REQUIRE(parsed.candidates.size() == want["candidates"].size());
    for (size_t i = 0; i < parsed.candidates.size(); ++i) {
        INFO("candidate " << i);
        check_candidate(parsed.candidates[i], want["candidates"][i]);
    }
}

void check_chip(const Chip& c, const Json& want) {
    INFO("chip " << c.key);
    CHECK(c.key == want["key"].get<std::int64_t>());
    CHECK(c.image_path == want["image_path"].get<std::string>());
    CHECK(c.image_name == want["image_name"].get<std::string>());
    CHECK(c.group == want["group"].get<std::string>());
    check_number(c.pixel_x, want["pixel_x"]);
    check_number(c.pixel_y, want["pixel_y"]);
    CHECK(c.predicted == want["predicted"].get<std::string>());
    check_number(c.score, want["score"]);
    CHECK(c.rescaled == want["rescaled"].get<bool>());
    CHECK(c.verdict == optional_text(want["verdict"]));
    if (want["earlier"].is_null()) {
        CHECK_FALSE(c.earlier.has_value());
    } else {
        REQUIRE(c.earlier.has_value());
        check_verdict(*c.earlier, want["earlier"]);
    }
    CHECK(c.label_gone == want["label_gone"].get<bool>());
    CHECK(c.as_new == want["as_new"].get<bool>());
    CHECK(c.image_width == want["image_width"].get<int>());
    CHECK(c.image_height == want["image_height"].get<int>());
    check_number(c.source_x, want["source_x"]);
    check_number(c.source_y, want["source_y"]);
    check_number(c.file_x, want["file_x"]);
    check_number(c.file_y, want["file_y"]);
    CHECK(c.description == want["description"].get<std::string>());
    check_number(c.anchor_x, want["anchor_x"]);
    check_number(c.anchor_y, want["anchor_y"]);
    CHECK_FALSE(c.held.has_value());
    CHECK(called(c) == want["called"].get<std::string>());
}

std::map<std::string, std::int64_t> counts_from(const Json& want) {
    std::map<std::string, std::int64_t> out;
    for (const auto& [name, count] : want.items()) out[name] = count.get<std::int64_t>();
    return out;
}

void check_report(const MatchReport& report, const Json& want) {
    CHECK(report.total == want["total"].get<std::int64_t>());
    CHECK(report.malformed == want["malformed"].get<std::int64_t>());
    CHECK(report.matched == want["matched"].get<std::int64_t>());
    CHECK(report.duplicates == want["duplicates"].get<std::int64_t>());
    CHECK(report.unknown_class == counts_from(want["unknown_class"]));
    CHECK(report.no_image == counts_from(want["no_image"]));
    CHECK(report.ambiguous == counts_from(want["ambiguous"]));
    CHECK(report.unreadable == counts_from(want["unreadable"]));
    CHECK(report.rejected() == want["rejected"].get<std::int64_t>());
    CHECK(report.dropped() == want["dropped"].get<std::int64_t>());
    CHECK(report.summary() == want["summary"].get<std::string>());
}

std::filesystem::path scratch_file(const std::string& name, const std::string& bytes) {
    const std::filesystem::path dir = scratch_root() / "review_source";
    std::filesystem::create_directories(dir);
    const std::filesystem::path path = dir / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return path;
}

}  // namespace

TEST_CASE("A project's review memory entry is read as Python reads it", "[review]") {
    const Json& cases = fixture("ledger.json")["from_dict"];
    REQUIRE(cases.size() > 150);
    for (const Json& one : cases) {
        INFO(one["record"].get<std::string>());
        const Json record = input(one["record"]);
        if (one.contains("error")) {
            // int() of an infinite label id: OverflowError, in Python's words.
            try {
                (void)Verdict::from_dict(record);
                FAIL("no OverflowError");
            } catch (const PythonOverflowError& error) {
                CHECK(one["error"][0] == "OverflowError");
                CHECK(std::string(error.what()) == one["error"][1].get<std::string>());
            }
            continue;
        }
        const std::optional<Verdict> found = Verdict::from_dict(record);
        if (one["value"].is_null()) {
            CHECK_FALSE(found.has_value());
        } else {
            REQUIRE(found.has_value());
            check_verdict(*found, one["value"]);
        }
    }
}

TEST_CASE("A review file's note on a chip is read as Python reads it", "[review]") {
    for (const Json& one : fixture("ledger.json")["outcome_from_record"]) {
        INFO(one["record"].get<std::string>());
        const Json record = input(one["record"]);
        if (one.contains("error")) {
            CHECK_THROWS_AS(outcome_from_record(record), PythonOverflowError);
            continue;
        }
        check_note(outcome_from_record(record), one["value"]);
    }
}

TEST_CASE("A note and a memory entry are written as Python writes them", "[review]") {
    for (const Json& one : fixture("ledger.json")["outcome_to_dict"]) {
        const Verdict v = verdict_from(one["verdict"]);
        CHECK(dump_python(outcome_to_dict(v), std::nullopt, true) ==
              one["note"].get<std::string>());
        CHECK(dump_python(v.to_dict(), std::nullopt, true) ==
              one["entry"].get<std::string>());
        // And read back, the entry is the verdict without its place.
        const std::optional<Verdict> back = Verdict::from_dict(v.to_dict());
        REQUIRE(back.has_value());
        CHECK(back->label_x == std::nullopt);
        CHECK(back->became == v.became);
    }
}

TEST_CASE("Image names are compared as Python's image_key has them", "[review]") {
    for (const Json& one : fixture("ledger.json")["image_key"]) {
        INFO(one[0].get<std::string>());
        CHECK(image_key(one[0].get<std::string>()) == one[1].get<std::string>());
    }
}

TEST_CASE("A project's model_review value is read as Python reads it", "[review]") {
    for (const Json& one : fixture("ledger.json")["from_project"]) {
        INFO(one["data"].get<std::string>());
        const std::vector<Verdict> found = verdicts_from_project_data(input(one["data"]));
        REQUIRE(found.size() == one["value"].size());
        for (size_t i = 0; i < found.size(); ++i) check_verdict(found[i], one["value"][i]);
    }
}

TEST_CASE("The memory index finds Python's entries, in Python's order", "[review]") {
    const Json& cases = fixture("ledger.json")["index"];
    REQUIRE(cases.size() == 6);
    for (const Json& one : cases) {
        const double tolerance = one["tolerance"].get<double>();
        INFO("tolerance " << tolerance);
        std::vector<Verdict> verdicts;
        for (const Json& v : one["verdicts"]) verdicts.push_back(verdict_from(v));
        const LedgerIndex index(verdicts, tolerance);
        CHECK(index.size() == one["size"].get<size_t>());
        size_t found_any = 0;
        for (const Json& query : one["queries"]) {
            const std::string image = query["image"].get<std::string>();
            const double x = query["x"].get<double>();
            const double y = query["y"].get<double>();
            const auto predicted = optional_text(query["predicted"]);
            const auto group = optional_text(query["group"]);
            INFO(image << " " << python_float_repr(x) << " " << python_float_repr(y));
            const std::vector<LedgerMatch> found =
                index.candidates(image, x, y, predicted, group);
            REQUIRE(found.size() == query["found"].size());
            for (size_t i = 0; i < found.size(); ++i) {
                const Json& want = query["found"][i];
                CHECK(found[i].goodness.own == want[0].get<int>());
                CHECK(found[i].goodness.other_class == want[1].get<bool>());
                CHECK(same_number(found[i].goodness.distance, want[2].get<double>()));
                CHECK(found[i].index == want[3].get<size_t>());
                CHECK(found[i].verdict == &verdicts[found[i].index]);
            }
            found_any += found.empty() ? 0 : 1;
            const Verdict* best = index.find(image, x, y, predicted, group);
            if (query["find"].is_null()) {
                CHECK(best == nullptr);
            } else {
                REQUIRE(best != nullptr);
                CHECK(best - verdicts.data() == query["find"].get<std::ptrdiff_t>());
            }
        }
        CHECK(found_any > 5);
        for (size_t i = 0; i < one["find_verdict"].size(); ++i) {
            const Json& query = one["queries"][i];
            const Verdict* best =
                find_verdict(verdicts, query["image"].get<std::string>(),
                             query["x"].get<double>(), query["y"].get<double>(), tolerance);
            const Json& want = one["find_verdict"][i];
            if (want.is_null()) {
                CHECK(best == nullptr);
            } else {
                REQUIRE(best != nullptr);
                CHECK(best - verdicts.data() == want.get<std::ptrdiff_t>());
            }
        }
    }
}

TEST_CASE("A review file's chips are read as Python reads them", "[review]") {
    const Json& cases = fixture("parse.json")["parse"];
    REQUIRE(cases.size() > 15);
    for (const Json& one : cases) {
        INFO(one["text"].get<std::string>());
        const Json data = input(one["text"]);
        if (one.contains("error")) {
            try {
                (void)parse_candidates(data);
                FAIL("no error");
            } catch (const ReviewFileError& error) {
                CHECK(error.python_type() == one["error"][0].get<std::string>());
                CHECK(std::string(error.what()) == one["error"][1].get<std::string>());
            }
            continue;
        }
        check_parsed(parse_candidates(data), one["value"]);
    }
}

TEST_CASE("A review file that cannot be read is refused in Python's words", "[review]") {
    const Json& files = fixture("parse.json")["files"];
    int n = 0;
    for (const Json& one : files) {
        const std::string bytes = from_hex(one["hex"].get<std::string>());
        INFO(printable(bytes));
        const auto path = scratch_file("file_" + std::to_string(n++) + ".json", bytes);
        if (one.contains("error")) {
            try {
                (void)read_candidates(path);
                FAIL("no error");
            } catch (const ReviewFileError& error) {
                CHECK(error.python_type() == one["error"][0].get<std::string>());
                CHECK(std::string(error.what()) == one["error"][1].get<std::string>());
            }
            continue;
        }
        check_parsed(read_candidates(path), one["value"]);
    }
    // A file that is not there: Python's FileNotFoundError, and its
    // "[Errno 2] No such file or directory: '...'".
    const auto missing = scratch_root() / "review_source" / "missing.json";
    try {
        (void)read_candidates(missing);
        FAIL("no error");
    } catch (const ReviewFileError& error) {
        CHECK(error.python_type() == fixture("parse.json")["missing_type"].get<std::string>());
        CHECK(std::string(error.what()).starts_with("[Errno 2] No such file or directory: '"));
    }
}

TEST_CASE("A review file's chips are matched onto the project as Python matches them",
          "[review]") {
    const Json& cases = fixture("match.json")["cases"];
    REQUIRE(cases.size() == 3);
    for (const Json& one : cases) {
        INFO(one["project"].get<std::string>());
        Project project = project_from_json(read_json(kFixtures + one["project"].get<std::string>()));
        const ParsedCandidates parsed = parse_candidates(input(one["records"]));
        std::vector<std::string> asked;
        ReviewSizeReader reader;
        if (!one["asked"].is_null()) {
            reader = [&](const std::string& path) -> std::optional<std::pair<int, int>> {
                asked.push_back(path);
                const Json& sizes = one["sizes"];
                if (!sizes.contains(path) || sizes[path].is_null()) return std::nullopt;
                return std::pair{sizes[path][0].get<int>(), sizes[path][1].get<int>()};
            };
        }
        const MatchedChips matched =
            match_candidates(parsed.candidates, project, parsed.malformed, reader);
        REQUIRE(matched.chips.size() == one["chips"].size());
        for (size_t i = 0; i < matched.chips.size(); ++i) {
            check_chip(matched.chips[i], one["chips"][i]);
        }
        check_report(matched.report, one["report"]);
        const auto grouped = by_class(matched.chips);
        REQUIRE(grouped.size() == one["by_class"].size());
        for (size_t i = 0; i < grouped.size(); ++i) {
            CHECK(grouped[i].first == one["by_class"][i][0].get<std::string>());
            std::vector<std::int64_t> keys;
            for (const Chip* chip : grouped[i].second) keys.push_back(chip->key);
            CHECK(keys == one["by_class"][i][1].get<std::vector<std::int64_t>>());
        }
        if (!one["asked"].is_null()) {
            CHECK(asked == one["asked"].get<std::vector<std::string>>());
            for (const auto& [path, size] : one["recorded"].items()) {
                const ImageEntry* image = project.image(path);
                REQUIRE(image != nullptr);
                CHECK(image->original_width == size[0].get<int>());
                CHECK(image->original_height == size[1].get<int>());
            }
        }
    }
}

TEST_CASE("Folder tails and match reports are Python's", "[review]") {
    for (const Json& one : fixture("match.json")["tail_overlap"]) {
        INFO(one.dump());
        CHECK(review_tail_overlap(one[0].get<std::string>(), one[1].get<std::string>()) ==
              one[2].get<int>());
    }
    for (const Json& want : fixture("match.json")["summaries"]) {
        MatchReport report;
        report.matched = want["matched"].get<std::int64_t>();
        report.malformed = want["malformed"].get<std::int64_t>();
        report.duplicates = want["duplicates"].get<std::int64_t>();
        report.unknown_class = counts_from(want["unknown_class"]);
        report.no_image = counts_from(want["no_image"]);
        report.ambiguous = counts_from(want["ambiguous"]);
        report.unreadable = counts_from(want["unreadable"]);
        check_report(report, want);
    }
}
