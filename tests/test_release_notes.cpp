// The release-notes reader, against what the Python app reads from the
// same text (tests/oracle/make_release_notes_fixtures.py made the
// fixture), and the debug log's lines.
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/debug_log.h"
#include "core/release_notes.h"
#include "core/version.h"
#include "fixture_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

TEST_CASE("The draft's own notes start at the version being built",
          "[release_notes]") {
    // Help > Release Notes opens on the running version: the newest entry
    // of docs/RELEASE_NOTES.md must be it (the Python app's release build
    // asks the same of its notes).
    const std::string text = file_bytes(std::string(GEOLABELLER_FIXTURES) +
                                        "/../../docs/RELEASE_NOTES.md");
    const std::vector<Release> releases = parse_release_notes(text);
    REQUIRE_FALSE(releases.empty());
    CHECK(releases.front().version == version());
}

TEST_CASE("Release notes are read as the Python app reads them",
          "[release_notes]") {
    const Json cases = json_file(std::string(GEOLABELLER_FIXTURES) +
                                 "/release_notes/cases.json");
    REQUIRE(cases.size() >= 10);
    size_t releases = 0;
    size_t lists = 0;
    for (const Json& entry : cases) {
        const std::string text = entry["text"].get<std::string>();
        INFO("text: " << entry["text"].dump().substr(0, 200));
        std::vector<Release> expected;
        for (const Json& item : entry["releases"]) {
            Release release;
            release.version = item["version"].get<std::string>();
            release.date = item["date"].get<std::string>();
            release.title = item["title"].get<std::string>();
            for (const Json& block : item["blocks"]) {
                NotesBlock made;
                made.list = block["list"].get<bool>();
                if (made.list) {
                    made.items = block["items"].get<std::vector<std::string>>();
                    ++lists;
                } else {
                    made.text = block["text"].get<std::string>();
                }
                release.blocks.push_back(std::move(made));
            }
            expected.push_back(std::move(release));
        }
        releases += expected.size();
        const std::vector<Release> found = parse_release_notes(text);
        REQUIRE(found.size() == expected.size());
        for (size_t i = 0; i < found.size(); ++i) {
            INFO("release " << i << ": " << expected[i].version);
            CHECK(found[i].version == expected[i].version);
            CHECK(found[i].date == expected[i].date);
            CHECK(found[i].title == expected[i].title);
            REQUIRE(found[i].blocks.size() == expected[i].blocks.size());
            for (size_t b = 0; b < found[i].blocks.size(); ++b) {
                INFO("block " << b);
                CHECK(found[i].blocks[b] == expected[i].blocks[b]);
            }
        }
    }
    // The fixture holds what it was made to hold.
    REQUIRE(releases >= 20);
    REQUIRE(lists >= 10);
}

TEST_CASE("A debug line carries its time in UTC", "[debug_log]") {
    REQUIRE(debug_line("Debug Console opened", 0) ==
            "[1970-01-01 00:00:00Z DEBUG]: Debug Console opened");
    // 2026-12-07 21:30:05 UTC.
    REQUIRE(debug_line("x", 1796679005) == "[2026-12-07 21:30:05Z DEBUG]: x");
    // A leap day, and the last second of a year.
    REQUIRE(debug_line("", 1709164800) == "[2024-02-29 00:00:00Z DEBUG]: ");
    REQUIRE(debug_line("", 1735689599) == "[2024-12-31 23:59:59Z DEBUG]: ");
}

TEST_CASE("The debug log keeps its latest lines", "[debug_log]") {
    clear_debug_history();
    const std::uint64_t before = debug_serial();
    debug("first");
    debug("second");
    REQUIRE(debug_serial() == before + 2);
    std::vector<std::string> lines = debug_history();
    REQUIRE(lines.size() == 2);
    REQUIRE(lines[0].ends_with("DEBUG]: first"));
    REQUIRE(lines[1].ends_with("DEBUG]: second"));

    for (size_t i = 0; i < kDebugHistoryMax + 5; ++i) {
        debug("line " + std::to_string(i));
    }
    lines = debug_history();
    REQUIRE(lines.size() == kDebugHistoryMax);
    REQUIRE(lines.back().ends_with("line " +
                                   std::to_string(kDebugHistoryMax + 4)));
    REQUIRE(lines.front().ends_with("line 5"));

    clear_debug_history();
    REQUIRE(debug_history().empty());
    REQUIRE(debug_serial() > before + kDebugHistoryMax);
}
