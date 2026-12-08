// Python's handling of text and numbers, against Python's own answers
// (tests/oracle/make_python_text_fixtures.py made the fixture). Every
// comparison is exact: the same characters, the same bits.
#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/python_text.h"
#include "fixture_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const Json& fixture() {
    static const Json data = json_file(std::string(GEOLABELLER_FIXTURES) +
                                       "/python_text/cases.json");
    return data;
}

bool surrogate(char32_t c) { return c >= 0xD800 && c <= 0xDFFF; }

}  // namespace

TEST_CASE("White space is the characters Python's isspace is true for") {
    const auto listed = fixture()["spaces"].get<std::vector<char32_t>>();
    const std::set<char32_t> spaces(listed.begin(), listed.end());
    REQUIRE(spaces.size() > 20);
    int wrong = 0;
    for (char32_t c = 0; c < 0x110000; ++c) {
        if (surrogate(c)) continue;
        if (python_is_space(c) != (spaces.count(c) == 1)) ++wrong;
    }
    CHECK(wrong == 0);
}

TEST_CASE("A decimal digit of any script has the value Python gives it") {
    const auto zeros = fixture()["digit_zeros"].get<std::vector<char32_t>>();
    REQUIRE(zeros.size() > 60);
    int wrong = 0;
    size_t run = 0;
    for (char32_t c = 0; c < 0x110000; ++c) {
        if (surrogate(c)) continue;
        while (run < zeros.size() && c > zeros[run] + 9) ++run;
        const int expected = run < zeros.size() && c >= zeros[run]
            ? static_cast<int>(c - zeros[run]) : -1;
        if (python_decimal_digit(c) != expected) ++wrong;
    }
    CHECK(wrong == 0);
}

TEST_CASE("A text is trimmed of what Python's strip takes off") {
    for (const Json& entry : fixture()["strip"]) {
        INFO("text: " << entry["text"].dump());
        CHECK(python_strip(entry["text"].get<std::string>()) ==
              entry["stripped"].get<std::string>());
    }
    CHECK(fixture()["strip"].size() > 200);
}

TEST_CASE("A text is case-folded as Python's casefold folds it") {
    size_t characters = 0;
    for (const Json& entry : fixture()["casefold"]) {
        INFO("text: " << entry["text"].dump());
        const std::string text = entry["text"].get<std::string>();
        CHECK(python_casefold(text) == entry["folded"].get<std::string>());
        characters += code_points(text).size();
    }
    // Every character casefold changes is in there at least once.
    CHECK(characters > 1557);
}

TEST_CASE("A text is the number Python's float makes of it, or none") {
    int refused = 0;
    int read = 0;
    for (const Json& entry : fixture()["float"]) {
        INFO("text: " << entry["text"].dump());
        const auto value = python_float(entry["text"].get<std::string>());
        if (entry["bits"].is_null()) {
            CHECK_FALSE(value.has_value());
            ++refused;
            continue;
        }
        ++read;
        REQUIRE(value.has_value());
        CHECK(same_number(
            *value, number_from_bits(entry["bits"].get<std::string>())));
    }
    CHECK(refused > 500);
    CHECK(read > 3000);
}

TEST_CASE("A number is spelled as Python's repr spells it") {
    for (const Json& entry : fixture()["repr"]) {
        INFO("bits: " << entry["bits"].get<std::string>());
        CHECK(python_float_repr(
                  number_from_bits(entry["bits"].get<std::string>())) ==
              entry["repr"].get<std::string>());
    }
    CHECK(fixture()["repr"].size() > 1500);
}

TEST_CASE("A number to so many places is the digits Python formats") {
    for (const Json& entry : fixture()["fixed"]) {
        INFO("bits: " << entry["bits"].get<std::string>() << " places "
                      << entry["places"].dump());
        CHECK(python_fixed(number_from_bits(entry["bits"].get<std::string>()),
                           entry["places"].get<int>()) ==
              entry["text"].get<std::string>());
    }
    CHECK(fixture()["fixed"].size() > 800);
}

TEST_CASE("A value read from JSON is spelled and weighed as Python does") {
    int truthy = 0;
    for (const Json& entry : fixture()["values"]) {
        INFO("value: " << entry["value"].dump());
        CHECK(python_str(entry["value"]) == entry["str"].get<std::string>());
        CHECK(python_truthy(entry["value"]) == entry["truthy"].get<bool>());
        if (entry["truthy"].get<bool>()) ++truthy;
    }
    CHECK(truthy > 80);
    CHECK(fixture()["values"].size() - static_cast<size_t>(truthy) >= 8);
}
