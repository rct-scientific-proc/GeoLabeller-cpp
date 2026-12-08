// Where Import Options and Clean Close Labels keep what the user chose.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/tool_settings.h"

using namespace geolabeller;
using Catch::Approx;

TEST_CASE("Import Options start as the Python app's and are remembered",
          "[tool_settings]") {
    Settings settings;      // in memory: never the user's
    DuplicateOptions options = import_options(settings);
    REQUIRE(options.policy == kDefaultDuplicatePolicy);
    REQUIRE(options.distance_px == Approx(kDefaultDuplicateDistancePx));

    options.policy = kAskDuplicates;
    options.distance_px = 25.5;
    remember_import_options(settings, options);
    const DuplicateOptions back = import_options(settings);
    REQUIRE(back.policy == kAskDuplicates);
    REQUIRE(back.distance_px == Approx(25.5));

    // What is stored is read with care: a policy nobody knows is the
    // default, a distance out of range is brought within it.
    settings.set_text("import/duplicate_policy", "whichever");
    settings.set_number("import/duplicate_px", 1e9);
    const DuplicateOptions checked = import_options(settings);
    REQUIRE(checked.policy == kDefaultDuplicatePolicy);
    REQUIRE(checked.distance_px == Approx(kMaxDuplicateDistancePx));
}

TEST_CASE("Clean Close Labels starts at the Import Options distance",
          "[tool_settings]") {
    Settings settings;
    CloseLabelOptions options = close_label_options(settings);
    REQUIRE(options.distance_px == Approx(kDefaultDuplicateDistancePx));
    REQUIRE(options.classes == kAnyClasses);
    REQUIRE(options.include_linked);
    REQUIRE(options.chip_px == kDefaultCloseLabelChipPx);

    // Until the window has kept a distance of its own, it follows the
    // Import Options one.
    DuplicateOptions imports;
    imports.distance_px = 40.0;
    remember_import_options(settings, imports);
    REQUIRE(close_label_options(settings).distance_px == Approx(40.0));

    options.distance_px = 7.5;
    options.classes = kDifferentClasses;
    options.include_linked = false;
    options.chip_px = 224;
    remember_close_label_options(settings, options);
    const CloseLabelOptions back = close_label_options(settings);
    REQUIRE(back.distance_px == Approx(7.5));
    REQUIRE(back.classes == kDifferentClasses);
    REQUIRE_FALSE(back.include_linked);
    REQUIRE(back.chip_px == 224);
    // And no longer follows Import Options.
    imports.distance_px = 90.0;
    remember_import_options(settings, imports);
    REQUIRE(close_label_options(settings).distance_px == Approx(7.5));

    // A snippet size that is not on the list is the default one.
    settings.set_number("clean/chip_px", 100.5);
    REQUIRE(close_label_options(settings).chip_px == kDefaultCloseLabelChipPx);
    settings.set_text("clean/classes", "some");
    REQUIRE(close_label_options(settings).classes == kAnyClasses);
}
