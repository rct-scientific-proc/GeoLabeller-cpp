#include <cstdlib>
#include <filesystem>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "core/paths.h"
#include "core/platform.h"
#include "core/sha256.h"
#include "core/version.h"

using namespace geolabeller;

TEST_CASE("SHA-256 matches the published test vectors", "[core]") {
    // FIPS 180-4 examples. The Python app's hashlib.sha256 gives the same.
    CHECK(sha256_hex("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256_hex("") ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

TEST_CASE("SHA-256 hashes the UTF-8 bytes of a name", "[core]") {
    // hashlib.sha256("Schiff über".encode("utf-8")).hexdigest()
    const std::string name = "Schiff \xc3\xbc" "ber";
    CHECK(sha256_hex(name).size() == 64);
    CHECK(sha256_hex(name) != sha256_hex("Schiff uber"));
}

TEST_CASE("A path survives the trip through UTF-8", "[core]") {
    // "Åland/été/船.tif": outside every single ANSI code page.
    const std::string text =
        "\xc3\x85land/\xc3\xa9t\xc3\xa9/\xe8\x88\xb9.tif";
    const std::filesystem::path path = from_utf8(text);
    CHECK(to_utf8(path) == text);
    CHECK(path.filename() == from_utf8("\xe8\x88\xb9.tif"));
    CHECK(path.wstring().size() == 15);     // characters, not bytes
}

TEST_CASE("The executable's folder holds the PROJ and GDAL data", "[core]") {
    const std::filesystem::path here = executable_dir();
    REQUIRE(std::filesystem::is_directory(here));
    CHECK(std::filesystem::exists(here / "share" / "proj" / "proj.db"));
    CHECK(std::filesystem::is_directory(here / "share" / "gdal"));
}

TEST_CASE("The operating system is named with its build", "[core]") {
    const std::string system = operating_system();
#ifdef _WIN32
    CHECK(system.rfind("Windows", 0) == 0);
#else
    CHECK(system.find("Linux") != std::string::npos);
#endif
    CHECK(system.find('(') != std::string::npos);
    CHECK(system.find("0.0.0") == std::string::npos);
}

TEST_CASE("The settings folder can be pointed elsewhere", "[core]") {
    // A test run must never read or write the user's own settings.
    const std::filesystem::path elsewhere =
        std::filesystem::temp_directory_path() / "geolabeller-test-settings";
    REQUIRE(set_environment("GEOLABELLER_SETTINGS_DIR", elsewhere));
    CHECK(settings_dir() == elsewhere);
    REQUIRE(set_environment("GEOLABELLER_SETTINGS_DIR", {}));
    CHECK(settings_dir() != elsewhere);
    CHECK(settings_dir().filename() == "GeoLabellerCpp");
}

TEST_CASE("The version is the project's", "[core]") {
    const std::string version = geolabeller::version();
    CHECK_FALSE(version.empty());
    CHECK(version.find('.') != std::string::npos);
    // Its own name, beside the Python app's "GeoLabeller v3.0.0".
    CHECK(geolabeller::app_title() == "GeoLabeller Slim v" + version);
}
