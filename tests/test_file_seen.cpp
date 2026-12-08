// A project file as last read or written, and whether somebody else has
// saved it since (core/file_seen.h).

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include <process.h>

#include <catch2/catch_test_macros.hpp>

#include "core/file_seen.h"

using namespace geolabeller;

namespace {

// A folder of this process's own: two runs at once do not clear each
// other's files.
std::filesystem::path scratch() {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "geolabeller_tests" /
        ("file_seen_" + std::to_string(_getpid()));
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

void write(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

// A later time than the file has, as a save from elsewhere would leave.
void move_time_on(const std::filesystem::path& file, int seconds) {
    std::filesystem::last_write_time(
        file,
        std::filesystem::last_write_time(file) + std::chrono::seconds(seconds));
}

}  // namespace

TEST_CASE("One file under two spellings has one key", "[file_seen]") {
    const std::filesystem::path dir = scratch();
    const std::filesystem::path file = dir / "Survey.geolabel";
    REQUIRE(file_key(file) == file_key(dir / "sub" / ".." / "SURVEY.GEOLABEL"));
    REQUIRE(file_key(file) != file_key(dir / "other.geolabel"));
    std::filesystem::remove_all(dir);
}

TEST_CASE("A file is changed when its bytes are, not when only its time is",
          "[file_seen]") {
    const std::filesystem::path dir = scratch();
    const std::filesystem::path file = dir / "survey.geolabel";
    REQUIRE_FALSE(file_state(file).has_value());        // not there

    write(file, "as it was opened");
    std::optional<FileSeen> opened = file_state(file);
    REQUIRE(opened.has_value());
    REQUIRE(opened->key == file_key(file));
    REQUIRE(opened->size == 16);
    REQUIRE(opened->digest.size() == 64);
    FileSeen seen = *opened;

    // Nothing happened to it.
    REQUIRE(file_state(file, &seen) == seen);
    REQUIRE_FALSE(changed_since(file, seen));

    // Touched, or copied back as it was: the same file, and what is
    // remembered follows its new time.
    move_time_on(file, 5);
    REQUIRE_FALSE(changed_since(file, seen));
    REQUIRE(seen.modified != opened->modified);
    REQUIRE(seen.digest == opened->digest);

    // Saved from somewhere else: other bytes, of the same length even.
    // (At another time than the one remembered: written within one tick
    // of the first write and moved on by the same five seconds, it would
    // have the same size and time, and those are trusted unread.)
    write(file, "as it was 0pened");
    move_time_on(file, 11);
    REQUIRE(changed_since(file, seen));
    // Asked again, the answer is the same: nothing was taken as seen.
    REQUIRE(changed_since(file, seen));

    // Gone: nothing to ask about; the save says what it must.
    std::filesystem::remove(file);
    REQUIRE_FALSE(changed_since(file, seen));
    std::filesystem::remove_all(dir);
}
