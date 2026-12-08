#include "core/tool_settings.h"

#include <cmath>

namespace geolabeller {

namespace {

constexpr const char* kPolicyKey = "import/duplicate_policy";
constexpr const char* kDuplicateDistanceKey = "import/duplicate_px";

constexpr const char* kCleanDistanceKey = "clean/distance_px";
constexpr const char* kCleanClassesKey = "clean/classes";
constexpr const char* kCleanLinkedKey = "clean/include_linked";
constexpr const char* kCleanChipKey = "clean/chip_px";

}  // namespace

DuplicateOptions import_options(const Settings& settings) {
    DuplicateOptions options;
    options.policy = settings.text(kPolicyKey, kDefaultDuplicatePolicy);
    options.distance_px =
        settings.number(kDuplicateDistanceKey, kDefaultDuplicateDistancePx);
    return options.checked();
}

void remember_import_options(Settings& settings,
                             const DuplicateOptions& options) {
    const DuplicateOptions checked = options.checked();
    settings.set_text(kPolicyKey, checked.policy);
    settings.set_number(kDuplicateDistanceKey, checked.distance_px);
}

CloseLabelOptions close_label_options(const Settings& settings) {
    CloseLabelOptions options = close_label_defaults(import_options(settings));
    options.distance_px =
        settings.number(kCleanDistanceKey, options.distance_px);
    options.classes = settings.text(kCleanClassesKey, kAnyClasses);
    options.include_linked = settings.flag(kCleanLinkedKey, true);
    const double chip = settings.number(kCleanChipKey, kDefaultCloseLabelChipPx);
    // A size that is no whole number is none of the sizes on the list.
    options.chip_px = std::isfinite(chip) && chip == std::floor(chip) &&
                              std::fabs(chip) < 1e6
                          ? static_cast<int>(chip)
                          : 0;
    return options.checked();
}

void remember_close_label_options(Settings& settings,
                                  const CloseLabelOptions& options) {
    const CloseLabelOptions checked = options.checked();
    settings.set_number(kCleanDistanceKey, checked.distance_px);
    settings.set_text(kCleanClassesKey, checked.classes);
    settings.set_flag(kCleanLinkedKey, checked.include_linked);
    settings.set_number(kCleanChipKey, checked.chip_px);
}

}  // namespace geolabeller
