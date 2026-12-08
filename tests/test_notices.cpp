// The third-party notices as the About window shows them (core/notices.h).

#include <filesystem>
#include <fstream>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "core/notices.h"

#include "scratch.h"

using namespace geolabeller;

namespace {

std::filesystem::path scratch() {
    const std::filesystem::path dir = testing::scratch_root() / "notices";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

void write(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

}  // namespace

TEST_CASE("A notice is read as its lines", "[notices]") {
    using Lines = std::vector<std::string>;
    REQUIRE(notice_lines("").empty());
    REQUIRE(notice_lines("one\ntwo\n") == Lines{"one", "two"});
    // Either line ending, and a last line without one.
    REQUIRE(notice_lines("one\r\ntwo\rthree") == Lines{"one", "two", "three"});
    // Blank lines inside are kept; those at the end are not.
    REQUIRE(notice_lines("one\n\ntwo\n\n  \n\n") == Lines{"one", "", "two"});
    // A tab runs to the next eighth column.
    REQUIRE(notice_lines("a\tb\n\tc") == Lines{"a       b", "        c"});
    // A byte order mark is not text.
    REQUIRE(notice_lines("\xEF\xBB\xBFMIT") == Lines{"MIT"});
}

TEST_CASE("The notices folder is read: the list first, then each library",
          "[notices]") {
    const std::filesystem::path dir = scratch();
    REQUIRE(read_notices(dir / "not_there").empty());
    REQUIRE(read_notices(dir).empty());

    write(dir / "zlib.txt", "zlib licence\n");
    write(dir / "gdal.txt", "GDAL licence\r\nsecond line\r\n");
    write(dir / kNoticesListFile, "The libraries\n\n  gdal\n  zlib\n");
    write(dir / "notes.md", "not a notice");                // not a .txt
    std::filesystem::create_directories(dir / "more.txt");  // not a file

    const std::vector<Notice> notices = read_notices(dir);
    REQUIRE(notices.size() == 3);
    REQUIRE(notices[0].name == kNoticesListName);
    REQUIRE(notices[0].lines ==
            std::vector<std::string>{"The libraries", "", "  gdal", "  zlib"});
    REQUIRE(notices[1].name == "gdal");
    REQUIRE(notices[1].lines ==
            std::vector<std::string>{"GDAL licence", "second line"});
    REQUIRE(notices[2].name == "zlib");
    REQUIRE(notice_text(notices[1]) == "GDAL licence\nsecond line\n");

    // Without the list, the libraries all the same.
    std::filesystem::remove(dir / kNoticesListFile);
    const std::vector<Notice> libraries = read_notices(dir);
    REQUIRE(libraries.size() == 2);
    REQUIRE(libraries[0].name == "gdal");
    std::filesystem::remove_all(dir);
}
