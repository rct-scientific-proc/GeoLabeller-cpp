#pragma once

// What the Model Review oracle scripts (tests/oracle/make_review_*.py)
// write, read back: inputs as JSON text, verdicts and notes field by
// field, numbers to the last bit.

#include <optional>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "core/json.h"
#include "core/python_json.h"
#include "core/python_text.h"
#include "core/review_ledger.h"
#include "core/review_source.h"
#include "fixture_values.h"

namespace geolabeller::testing {

// An input as the script wrote it: JSON text, NaN and Infinity included,
// read as the app reads a review file.
inline Json input(const Json& text) { return python_json_load(text.get<std::string>()); }

inline std::optional<std::string> optional_text(const Json& value) {
    if (value.is_null()) return std::nullopt;
    return value.get<std::string>();
}

// A label id as the script writes one: null, a number, or "big" for one
// beyond 64 bits, which the C++ keeps as none.
inline void check_id(const std::optional<LabelId>& actual, const Json& want) {
    if (want.is_null() || want == "big") {
        CHECK_FALSE(actual.has_value());
    } else {
        REQUIRE(actual.has_value());
        CHECK(*actual == want.get<LabelId>());
    }
}

inline void check_number(double actual, const Json& want) {
    INFO("want " << want.dump() << ", got " << python_float_repr(actual));
    CHECK(same_number(actual, number_of(want)));
}

inline void check_optional(const std::optional<double>& actual, const Json& want) {
    INFO("want " << want.dump());
    CHECK(same_number(actual, optional_number(want)));
}

inline void check_verdict(const Verdict& v, const Json& want) {
    CHECK(v.image == want["image"].get<std::string>());
    check_number(v.pixel_x, want["pixel_x"]);
    check_number(v.pixel_y, want["pixel_y"]);
    CHECK(v.predicted == want["predicted"].get<std::string>());
    check_number(v.score, want["score"]);
    CHECK(v.became == want["became"].get<std::string>());
    CHECK(v.source == want["source"].get<std::string>());
    check_id(v.label_id, want["label_id"]);
    CHECK(v.by == want["by"].get<std::string>());
    CHECK(v.at == want["at"].get<std::string>());
    CHECK(v.group == want["group"].get<std::string>());
    check_optional(v.label_x, want["label_x"]);
    check_optional(v.label_y, want["label_y"]);
}

inline void check_note(const std::optional<ReviewNote>& note, const Json& want) {
    if (want.is_null()) {
        CHECK_FALSE(note.has_value());
        return;
    }
    REQUIRE(note.has_value());
    CHECK(note->became == want["became"].get<std::string>());
    check_id(note->label_id, want["label_id"]);
    CHECK(note->by == want["by"].get<std::string>());
    CHECK(note->at == want["at"].get<std::string>());
    CHECK(note->source == want["source"].get<std::string>());
    if (want.contains("label_x")) {
        REQUIRE(note->label_x.has_value());
        REQUIRE(note->label_y.has_value());
        check_number(*note->label_x, want["label_x"]);
        check_number(*note->label_y, want["label_y"]);
    } else {
        CHECK_FALSE(note->label_x.has_value());
        CHECK_FALSE(note->label_y.has_value());
    }
}

inline Verdict verdict_from(const Json& want) {
    Verdict v;
    v.image = want["image"].get<std::string>();
    v.pixel_x = number_of(want["pixel_x"]);
    v.pixel_y = number_of(want["pixel_y"]);
    v.predicted = want["predicted"].get<std::string>();
    v.score = number_of(want["score"]);
    v.became = want["became"].get<std::string>();
    v.source = want["source"].get<std::string>();
    if (want["label_id"].is_number()) v.label_id = want["label_id"].get<LabelId>();
    v.by = want["by"].get<std::string>();
    v.at = want["at"].get<std::string>();
    v.group = want["group"].get<std::string>();
    v.label_x = optional_number(want["label_x"]);
    v.label_y = optional_number(want["label_y"]);
    return v;
}

// A label near a chip as the scripts write one: [id, class, x, y, distance].
inline Near near_from(const Json& want) {
    return {want[0].get<LabelId>(), want[1].get<std::string>(), number_of(want[2]),
            number_of(want[3]), number_of(want[4])};
}

inline void check_near(const std::vector<Near>& found, const Json& want) {
    REQUIRE(found.size() == want.size());
    for (size_t i = 0; i < found.size(); ++i) {
        CHECK(found[i].label_id == want[i][0].get<LabelId>());
        CHECK(found[i].class_name == want[i][1].get<std::string>());
        check_number(found[i].pixel_x, want[i][2]);
        check_number(found[i].pixel_y, want[i][3]);
        check_number(found[i].distance, want[i][4]);
    }
}

// A chip as the scripts write one, every field.
inline Chip chip_from(const Json& want) {
    Chip c;
    c.key = want["key"].get<std::int64_t>();
    c.image_path = want["image_path"].get<std::string>();
    c.image_name = want["image_name"].get<std::string>();
    c.group = want["group"].get<std::string>();
    c.pixel_x = number_of(want["pixel_x"]);
    c.pixel_y = number_of(want["pixel_y"]);
    c.predicted = want["predicted"].get<std::string>();
    c.score = number_of(want["score"]);
    c.rescaled = want["rescaled"].get<bool>();
    c.verdict = optional_text(want["verdict"]);
    if (!want["earlier"].is_null()) c.earlier = verdict_from(want["earlier"]);
    c.label_gone = want["label_gone"].get<bool>();
    if (want.contains("near")) {
        for (const Json& n : want["near"]) c.near.push_back(near_from(n));
    }
    c.as_new = want["as_new"].get<bool>();
    c.image_width = want["image_width"].get<int>();
    c.image_height = want["image_height"].get<int>();
    c.source_x = number_of(want["source_x"]);
    c.source_y = number_of(want["source_y"]);
    c.file_x = number_of(want["file_x"]);
    c.file_y = number_of(want["file_y"]);
    c.description = want["description"].get<std::string>();
    c.anchor_x = number_of(want["anchor_x"]);
    c.anchor_y = number_of(want["anchor_y"]);
    if (want.contains("held") && !want["held"].is_null()) {
        c.held = want["held"].get<LabelId>();
    }
    return c;
}

// Every field of a chip against the script's account of it.
inline void check_chip_state(const Chip& c, const Json& want) {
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
    check_near(c.near, want["near"]);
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
    if (want["held"].is_null()) {
        CHECK_FALSE(c.held.has_value());
    } else {
        REQUIRE(c.held.has_value());
        CHECK(*c.held == want["held"].get<LabelId>());
    }
}

}  // namespace geolabeller::testing
