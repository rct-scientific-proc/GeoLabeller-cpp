// The XML reader against Python's xml.etree.ElementTree, which is what
// reads a GPX file in the Python app
// (tests/oracle/make_waypoint_io_fixtures.py made the fixtures). For
// every document: the same elements, attributes and text, or the same
// sentence with the same line and column.
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/xml_reader.h"
#include "fixture_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/waypoint_io/";

// What the reader made of a document, in the fixture's own terms.
struct Outcome {
    enum class Kind { elements, error, unsupported } kind = Kind::elements;
    std::vector<XmlElement> elements;
    std::string message;
};

Outcome read(const std::string& document) {
    Outcome out;
    try {
        out.elements = parse_xml(document);
    } catch (const XmlParseError& error) {
        out.kind = Outcome::Kind::error;
        out.message = error.what();
    } catch (const XmlUnsupported& error) {
        out.kind = Outcome::Kind::unsupported;
        out.message = error.what();
    }
    return out;
}

// The elements as the script flattens them before hashing: tag, parent,
// text and each attribute's name and value, every one followed by U+001F,
// every element by U+001D.
std::string flattened(const std::vector<XmlElement>& elements) {
    std::string out;
    for (const XmlElement& element : elements) {
        out += element.tag + '\x1f' + std::to_string(element.parent) + '\x1f' +
               element.text + '\x1f';
        for (const auto& [key, value] : element.attributes) {
            out += key + '\x1f' + value + '\x1f';
        }
        out += '\x1d';
    }
    return out;
}

std::string shown(const Outcome& outcome) {
    switch (outcome.kind) {
    case Outcome::Kind::error: return "refused: " + outcome.message;
    case Outcome::Kind::unsupported: return "not read: " + outcome.message;
    default: break;
    }
    std::string out = "read:";
    for (const XmlElement& element : outcome.elements) {
        out += " <" + element.tag + " ^" + std::to_string(element.parent);
        for (const auto& [key, value] : element.attributes) {
            out += " " + key + "=[" + value + "]";
        }
        out += ">[" + element.text + "]";
        if (out.size() > 600) return out + " ...";
    }
    return out;
}

// Does the outcome answer the fixture's? ``tally`` counts each kind met.
struct Tally {
    int read = 0;
    int refused = 0;
    int not_read_here = 0;
    int unchecked = 0;
};

bool answers(const Outcome& outcome, const Json& expected, Tally& tally) {
    if (expected.contains("cpp")) {
        const std::string cpp = expected["cpp"].get<std::string>();
        if (cpp == "unchecked") {
            ++tally.unchecked;
            return true;
        }
        ++tally.not_read_here;
        return cpp == "not read here" &&
               outcome.kind == Outcome::Kind::unsupported;
    }
    if (expected.contains("error")) {
        ++tally.refused;
        return outcome.kind == Outcome::Kind::error &&
               outcome.message == expected["error"].get<std::string>();
    }
    if (outcome.kind != Outcome::Kind::elements) return false;
    ++tally.read;
    if (expected.contains("elements_hash")) {
        return fnv_hex(flattened(outcome.elements)) ==
               expected["elements_hash"].get<std::string>();
    }
    if (!expected.contains("elements")) return false;   // Python raised
    const Json& elements = expected["elements"];
    if (elements.size() != outcome.elements.size()) return false;
    for (size_t i = 0; i < elements.size(); ++i) {
        const XmlElement& mine = outcome.elements[i];
        const Json& theirs = elements[i];
        if (mine.tag != theirs[0].get<std::string>() ||
            mine.parent != theirs[1].get<int>() ||
            mine.text != theirs[2].get<std::string>() ||
            mine.attributes !=
                theirs[3].get<std::vector<std::pair<std::string,
                                                    std::string>>>()) {
            return false;
        }
    }
    return true;
}

}  // namespace

TEST_CASE("A document is the elements ElementTree reads, or its refusal") {
    const Json fixture = json_file(kFixtures + "xml.json");
    Tally tally;
    for (const Json& entry : fixture["cases"]) {
        const std::string document =
            document_bytes(entry, fixture["blobs"]);
        const Json& expected =
            fixture["outcomes"][entry["outcome"].get<size_t>()];
        const Outcome outcome = read(document);
        INFO("case: " << entry["name"].get<std::string>());
        INFO("here:   " << shown(outcome));
        INFO("Python: " << expected.dump().substr(0, 600));
        CHECK(answers(outcome, expected, tally));
    }
    CHECK(tally.read > 300);
    CHECK(tally.refused > 400);
    CHECK(tally.not_read_here > 20);
    CHECK(tally.unchecked > 5);
}

TEST_CASE("A GPX file cut short or changed by a byte is read or refused "
          "as ElementTree does") {
    const Json fixture = json_file(kFixtures + "read.json");
    const Json& derived = fixture["derived"]["gpx"];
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
                // The first few in full; the count of the rest.
                if (++wrong <= 5) {
                    INFO("row " << row << ": " << printable(document));
                    INFO("here:   " << shown(outcome));
                    INFO("Python: " << expected.dump().substr(0, 600));
                    CHECK(false);
                }
            }
            ++row;
        });
    CHECK(row == below.size());
    CHECK(wrong == 0);
    CHECK(tally.read > 1000);
    CHECK(tally.refused > 3000);
}

TEST_CASE("A tag without its namespace is the name after the brace") {
    CHECK(xml_local_name("{http://www.topografix.com/GPX/1/1}wpt") == "wpt");
    CHECK(xml_local_name("wpt") == "wpt");
    CHECK(xml_local_name("{}wpt") == "wpt");
    CHECK(xml_local_name("{a}{b}c") == "c");
    CHECK(xml_local_name("") == "");
    XmlElement element;
    element.attributes = {{"lat", "1"}, {"{urn:x}lat", "2"}, {"lat", "3"}};
    REQUIRE(element.attribute("lat") != nullptr);
    CHECK(*element.attribute("lat") == "1");
    CHECK(*element.attribute("{urn:x}lat") == "2");
    CHECK(element.attribute("lon") == nullptr);
}
