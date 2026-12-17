// Model Review's notes written back into the review file, against the
// Python app's app/model_review/outcomes.py, and dump_python against
// Python's json.dumps (tests/oracle/make_review_outcomes_fixtures.py made
// the fixtures).
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/json.h"
#include "core/paths.h"
#include "core/python_json.h"
#include "core/review_ledger.h"
#include "core/review_outcomes.h"
#include "core/review_source.h"
#include "fixture_values.h"
#include "json_compare.h"
#include "review_values.h"
#include "scratch.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/review_outcomes/";

const Json& fixture(const std::string& name) {
    static std::map<std::string, Json> files;
    auto found = files.find(name);
    if (found == files.end()) {
        found = files.emplace(name, read_json(kFixtures + name)).first;
    }
    return found->second;
}

RecordAnchor anchor_from(const Json& want) {
    return {want[0].get<std::string>(), want[1].get<double>(), want[2].get<double>(),
            want[3].get<std::string>()};
}

// Every write bit: Windows marks a file read-only only when none is left.
constexpr std::filesystem::perms kWrite = std::filesystem::perms::owner_write |
                                          std::filesystem::perms::group_write |
                                          std::filesystem::perms::others_write;

void make_writable(const std::filesystem::path& path) {
    std::error_code ignored;
    std::filesystem::permissions(path, kWrite,
                                 std::filesystem::perm_options::add, ignored);
}

}  // namespace

TEST_CASE("dump_python writes what Python's json.dumps writes", "[review]") {
    const Json& cases = fixture("dump.json");
    REQUIRE(cases.size() > 50);
    for (const Json& one : cases) {
        const Json value = input(one["text"]);
        for (const Json& dumped : one["dumps"]) {
            const std::optional<int> indent =
                dumped[0].is_null() ? std::nullopt : std::optional<int>(dumped[0].get<int>());
            const bool ensure_ascii = dumped[1].get<bool>();
            const std::string want = from_hex(dumped[2].get<std::string>());
            INFO(one["text"].get<std::string>() << " indent " << dumped[0].dump()
                                                << " ensure_ascii " << ensure_ascii);
            const std::string got = dump_python(value, indent, ensure_ascii);
            INFO("want " << printable(want) << "\ngot  " << printable(got));
            CHECK(got == want);
        }
    }
}

TEST_CASE("Notes are written into a review file byte for byte as Python writes them",
          "[review]") {
    const Json& cases = fixture("write.json");
    REQUIRE(cases.size() >= 18);
    const std::filesystem::path root = scratch_root() / "review_outcomes";
    int n = 0;
    for (const Json& one : cases) {
        INFO(one["name"].get<std::string>());
#ifndef _WIN32
        // Only Windows refuses to put a file in a read-only file's place;
        // elsewhere the folder says who may, and os.replace goes through.
        if (one["read_only"].get<bool>()) continue;
#endif
        const std::filesystem::path folder = root / ("case_" + std::to_string(n++));
        std::filesystem::create_directories(folder);
        const std::filesystem::path path = folder / "review.json";
        const std::string before = from_hex(one["file"].get<std::string>());
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(before.data(), static_cast<std::streamsize>(before.size()));
        }
        if (one["read_only"].get<bool>()) {
            std::filesystem::permissions(path, kWrite,
                                         std::filesystem::perm_options::remove);
        }
        ReviewNotes notes;
        for (const Json& note : one["notes"]) {
            std::optional<Verdict> verdict;
            if (!note[1].is_null()) verdict = verdict_from(note[1]);
            notes.emplace_back(note[0].get<std::int64_t>(), std::move(verdict));
        }
        std::unordered_map<std::int64_t, RecordAnchor> anchors;
        for (const Json& anchor : one["anchors"]) {
            anchors.emplace(anchor[0].get<std::int64_t>(), anchor_from(anchor[1]));
        }
        std::vector<std::int64_t> misplaced;
        std::vector<std::int64_t>* asked =
            one["misplaced_list"].get<bool>() ? &misplaced : nullptr;
        if (one.contains("error")) {
            try {
                (void)write_outcomes(path, notes, asked, anchors);
                FAIL("no error");
            } catch (const ReviewFileError& error) {
                CHECK(error.python_type() == one["error"][0].get<std::string>());
                std::string text = error.what();
                std::filesystem::path spelled = folder;
                const std::string shown = python_repr(to_utf8(spelled.make_preferred()));
                const std::string inner = shown.substr(1, shown.size() - 2);
                for (size_t at = text.find(inner); at != std::string::npos;
                     at = text.find(inner)) {
                    text.replace(at, inner.size(), "<folder>");
                }
                CHECK(text == one["error"][1].get<std::string>());
            }
            make_writable(path);
            CHECK(file_bytes(to_utf8(path)) == before);
            CHECK_FALSE(std::filesystem::exists(folder / "review.json.tmp"));
            continue;
        }
        const std::int64_t changed = write_outcomes(path, notes, asked, anchors);
        make_writable(path);
        CHECK(changed == one["changed"].get<std::int64_t>());
        if (asked != nullptr) {
            CHECK(misplaced == one["misplaced"].get<std::vector<std::int64_t>>());
        }
        const std::string after = file_bytes(to_utf8(path));
        if (one["after"].is_null()) {
            CHECK(after == before);
        } else {
            const std::string want = from_hex(one["after"].get<std::string>());
            INFO("want " << printable(want) << "\ngot  " << printable(after));
            CHECK(after == want);
        }
        CHECK_FALSE(std::filesystem::exists(folder / "review.json.tmp"));
    }
}

TEST_CASE("A record is the chip's by Python's rule", "[review]") {
    const Json& cases = fixture("same.json");
    REQUIRE(cases.size() > 200);
    for (const Json& one : cases) {
        const Json record = input(one[0]);
        const std::optional<std::string> image = optional_text(one[1]);
        std::optional<RecordAnchor> anchor;
        if (!one[2].is_null()) anchor = anchor_from(one[2]);
        INFO(one.dump());
        CHECK(same_record(record, image, anchor ? &*anchor : nullptr) ==
              one[3].get<bool>());
    }
}

TEST_CASE("A file the two apps take turns on comes back as it was written", "[review]") {
    // Python's own write of a file, read and written again with no change
    // to make: the same bytes (outcome_file_bytes of what python_json_load
    // read).
    for (const Json& one : fixture("write.json")) {
        if (!one.contains("changed") || one["after"].is_null()) continue;
        const std::string written = from_hex(one["after"].get<std::string>());
        CHECK(outcome_file_bytes(python_json_load(written)) == written);
    }
}
