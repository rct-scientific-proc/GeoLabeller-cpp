// The program's licence, from 3.0.4: the GNU General Public License,
// version 3 or later, as the Python app's (its tests/test_license.py).
// What the files of the repository say of it, and what the program says.
#include <algorithm>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "core/sha256.h"
#include "core/version.h"
#include "fixture_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

// The Free Software Foundation's text of version 3, its line ends as LF.
constexpr const char* kGpl3 =
    "3972dc9744f6499f0f9b2dbf76696f2ae7ad8af9b23dde66d6af86c9dfb36986";

// A file of the repository, its line ends as LF.
std::string repository_text(const std::string& name) {
    std::string text = file_bytes(std::string(GEOLABELLER_FIXTURES) + "/../../" + name);
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

// Its words a space apart: a sentence is found whatever line it broke on.
std::string words_of(const std::string& text) {
    std::string words;
    bool gap = false;
    for (const char c : text) {
        if (c == ' ' || c == '\n' || c == '\t') {
            gap = !words.empty();
            continue;
        }
        if (gap) words += ' ';
        gap = false;
        words += c;
    }
    return words;
}

bool has(const std::string& text, const std::string& words) {
    return text.find(words) != std::string::npos;
}

}  // namespace

TEST_CASE("LICENSE.txt is the GPL word for word", "[licence]") {
    // "Changing it is not allowed": not a word, and no notice of ours in it.
    CHECK(sha256_hex(repository_text("LICENSE.txt")) == kGpl3);
}

TEST_CASE("The program names its licence, its owner and its source", "[licence]") {
    CHECK(std::string(kLicenceId) == "GPL-3.0-or-later");
    std::string notice;
    for (const char* line : kLegalNotice) notice += std::string(line) + '\n';
    notice = words_of(notice);
    CHECK(has(notice, "either version 3 of the License, or (at your option) any later "
                      "version"));
    CHECK(has(notice, "ABSOLUTELY NO WARRANTY"));
    CHECK(has(notice, "License... shows the license"));
    CHECK(std::string(kCopyright).starts_with("Copyright (C) "));
    CHECK_FALSE(has(kCopyright, "All rights reserved"));

    // A copy whose licence file is gone still says which, and where.
    const std::string missing = licence_missing_text("C:/somewhere/docs/LICENSE.txt");
    CHECK(has(missing, "C:/somewhere/docs/LICENSE.txt could not be read."));
    CHECK(has(missing, "version 3 or (at your option) any later version"));
    CHECK(has(missing, kLicenceUrl));
    CHECK(has(missing, kSourceUrl));
}

TEST_CASE("The README says which licence, and what came before", "[licence]") {
    const std::string readme = words_of(repository_text("README.md"));
    for (const std::string& words :
         {std::string("either version 3 of the License, or (at your option) any later "
                      "version"),
          std::string("WITHOUT ANY WARRANTY"), std::string(kCopyright),
          std::string(kSourceUrl), std::string("from version 3.0.4 on"),
          std::string("remain under that agreement")}) {
        INFO(words);
        CHECK(has(readme, words));
    }
}

TEST_CASE("The release page says where the source is", "[licence]") {
    // Whoever gives out the program says where its source is (the licence's
    // 6 d): the workflow that publishes a release writes it on the page.
    const std::string workflow = repository_text(".github/workflows/release.yml");
    CHECK(has(workflow, "GNU General Public License, version 3 or later"));
    CHECK(has(workflow, "The source code of this version is under Assets below"));
    CHECK(has(workflow, "--notes $notes `"));
    CHECK(has(workflow, "--generate-notes `"));
    // And no longer on the Python app's page.
    CHECK_FALSE(has(workflow, "PUBLIC_RELEASE_TOKEN"));
}

TEST_CASE("The installer shows the same licence", "[licence]") {
    // packaging/build_msi.ps1 makes the installer's licence page from
    // LICENSE.txt, and the program ships it as docs/LICENSE.txt.
    const std::string script = repository_text("packaging/build_msi.ps1");
    CHECK(has(script, "New-LicenseRtf (Join-Path $Root \"LICENSE.txt\")"));
    CHECK(has(script, "\"docs\\LICENSE.txt\""));
    CHECK(has(script, kSourceUrl));
}
