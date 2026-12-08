// The JSON reader against Python's json.load of a file opened as UTF-8
// text, which is how the Python app reads a project for its waypoints
// (tests/oracle/make_waypoint_io_fixtures.py made the fixtures). For
// every file: the same value - compared as Python's str() of it - or the
// same sentence with the same line, column and character.
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/python_json.h"
#include "core/python_text.h"
#include "fixture_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/waypoint_io/";

struct Outcome {
    bool read = false;
    std::string text;       // str() of the value, or the error's sentence
};

Outcome read(const std::string& bytes) {
    try {
        return {true, python_str(python_json_load(bytes))};
    } catch (const PythonJsonError& error) {
        return {false, error.what()};
    }
}

struct Tally {
    int read = 0;
    int refused = 0;
    int differing = 0;
};

bool ends_with(const std::string& text, const std::string& ending) {
    return text.size() >= ending.size() &&
           text.compare(text.size() - ending.size(), ending.size(),
                        ending) == 0;
}

bool answers(const Outcome& outcome, const Json& expected, Tally& tally) {
    if (expected.contains("cpp")) {
        ++tally.differing;
        const std::string cpp = expected["cpp"].get<std::string>();
        // More nesting than is read here is said so; a value held another
        // way (a whole number beyond 64 bits) is still read.
        if (cpp == "not read here") {
            return !outcome.read &&
                   ends_with(outcome.text, "which is not read here");
        }
        return cpp == "differs" && outcome.read;
    }
    if (expected.contains("error")) {
        ++tally.refused;
        return !outcome.read &&
               outcome.text == expected["error"].get<std::string>();
    }
    if (!outcome.read) return false;
    ++tally.read;
    if (expected.contains("str_hash")) {
        return fnv_hex(outcome.text) == expected["str_hash"].get<std::string>();
    }
    return expected.contains("str") &&
           outcome.text == expected["str"].get<std::string>();
}

}  // namespace

TEST_CASE("A JSON file is the value Python's json reads, or its refusal") {
    const Json fixture = json_file(kFixtures + "json.json");
    Tally tally;
    for (const Json& entry : fixture["cases"]) {
        const std::string bytes = document_bytes(entry, fixture["blobs"]);
        const Json& expected =
            fixture["outcomes"][entry["outcome"].get<size_t>()];
        const Outcome outcome = read(bytes);
        INFO("case: " << entry["name"].get<std::string>());
        INFO("here:   " << (outcome.read ? "read: " : "refused: ")
                        << outcome.text.substr(0, 600));
        INFO("Python: " << expected.dump().substr(0, 600));
        CHECK(answers(outcome, expected, tally));
    }
    CHECK(tally.read > 80);
    CHECK(tally.refused > 100);
    CHECK(tally.differing >= 4);
}

TEST_CASE("A project file cut short or changed by a byte is read or "
          "refused as Python's json does") {
    const Json fixture = json_file(kFixtures + "read.json");
    const Json& derived = fixture["derived"]["project"];
    const std::string base = document_bytes(derived["base"], fixture["blobs"]);
    const auto below = derived["below"].get<std::vector<size_t>>();
    size_t row = 0;
    Tally tally;
    int wrong = 0;
    for_each_derived(
        base, from_hex(derived["put"].get<std::string>()),
        from_hex(derived["add"].get<std::string>()),
        [&](const std::string& document, bool) {
            REQUIRE(row < below.size());
            const Json& expected = derived["outcomes"][below[row]];
            const Outcome outcome = read(document);
            if (!answers(outcome, expected, tally)) {
                if (++wrong <= 5) {
                    INFO("row " << row << ": " << printable(document));
                    INFO("here:   " << (outcome.read ? "read: " : "refused: ")
                                    << outcome.text.substr(0, 600));
                    INFO("Python: " << expected.dump().substr(0, 600));
                    CHECK(false);
                }
            }
            ++row;
        });
    CHECK(row == below.size());
    CHECK(wrong == 0);
    CHECK(tally.read > 300);
    CHECK(tally.refused > 3000);
}

TEST_CASE("What Python's json lets through is let through") {
    // Not a number, the infinities, a float too large, the last of two
    // equal keys - each as Python has it.
    const Json value = python_json_load(
        "{\"a\": NaN, \"b\": [Infinity, -Infinity, 1e999], \"a\": 2, "
        "\"c\": -0.0}");
    CHECK(python_str(value) == "{'a': 2, 'b': [inf, -inf, inf], 'c': -0.0}");
    // A whole number beyond 64 bits is the one value held another way: as
    // the nearest floating-point number, where Python keeps every digit.
    CHECK(python_str(python_json_load("10000000000000000000001")) == "1e+22");
    CHECK(kPythonJsonMaxDepth == 1000);
}
