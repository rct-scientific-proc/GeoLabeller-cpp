#include "core/detection_settings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <optional>
#include <set>

#include "core/python_text.h"

namespace geolabeller::detection {

namespace {

// Python's max(a, b) and min(a, b): the first unless the second is more
// (less) - so a NaN first stays.
double python_max(double a, double b) { return b > a ? b : a; }
double python_min(double a, double b) { return b < a ? b : a; }

// [int(v) for v in value]: the items of a list, the characters of a text,
// the keys of an object; nullopt where Python raises TypeError or
// ValueError.
std::optional<std::vector<std::int64_t>> whole_numbers(const Json& value) {
    std::vector<Json> items;
    if (value.is_array()) {
        items.assign(value.begin(), value.end());
    } else if (value.is_string()) {
        for (const char32_t c : code_points(value.get_ref<const std::string&>())) {
            items.emplace_back(utf8(std::u32string(1, c)));
        }
    } else if (value.is_object()) {
        for (const auto& item : value.items()) items.emplace_back(item.key());
    } else {
        return std::nullopt;
    }
    std::vector<std::int64_t> out;
    for (const Json& item : items) {
        const std::optional<std::int64_t> number = python_int_of(item);
        if (!number) return std::nullopt;
        out.push_back(*number);
    }
    return out;
}

// A remembered yes or no (session._strict_bool): true, false, 1, 0, and
// "true" or "false" in any case; nullopt for anything else (2026-12-10:
// "false" was read as true).
std::optional<bool> strict_bool(const Json& value) {
    if (value.is_boolean()) return value.get<bool>();
    if (value.is_number()) {
        const double number = value.get<double>();
        if (number == 0.0) return false;
        if (number == 1.0) return true;
        return std::nullopt;
    }
    if (value.is_string()) {
        std::string text = value.get<std::string>();
        for (char& c : text) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (text == "true") return true;
        if (text == "false") return false;
    }
    return std::nullopt;
}

}  // namespace

SnippetSpec Settings::spec() const { return SnippetSpec(metres, pixels); }

std::array<double, 3> Settings::shares() const {
    const auto total = static_cast<double>(split[0] + split[1] + split[2]);
    return {static_cast<double>(split[0]) / total,
            static_cast<double>(split[1]) / total,
            static_cast<double>(split[2]) / total};
}

Json Settings::to_dict() const {
    Json out = Json::object();
    out["metres"] = metres;
    out["pixels"] = pixels;
    out["left_out"] = left_out;
    out["split"] = Json::array({split[0], split[1], split[2]});
    out["ratio"] = ratio;
    out["batch"] = batch;
    out["epochs"] = epochs;
    out["mining"] = mining;
    out["second_look"] = second_look;
    out["views"] = views;
    out["threshold"] = threshold;
    out["seed"] = seed;
    return out;
}

Settings Settings::from_dict(const Json& data) {
    Settings out;
    if (!data.is_object()) return out;
    std::vector<std::int64_t> split(out.split.begin(), out.split.end());
    // A snippet size an int cannot hold (Python's are unbounded): taken as
    // one the spec refuses.
    bool pixels_beyond = false;
    const auto whole = [](const Json& value, std::int64_t& field) {
        if (const std::optional<std::int64_t> number = python_int_of(value)) {
            field = *number;
        }
    };
    const auto real = [](const Json& value, double& field) {
        if (const std::optional<double> number = python_float_of(value)) {
            field = *number;
        }
    };
    for (const auto& item : data.items()) {
        const std::string& key = item.key();
        const Json& value = item.value();
        // An infinite number for a whole one leaves the setting at its
        // default (the Python app's OverflowError escaped until
        // 2026-12-09); keys that are not settings are passed over.
        try {
            if (key == "metres") {
                real(value, out.metres);
            } else if (key == "pixels") {
                if (const std::optional<std::int64_t> number = python_int_of(value)) {
                    pixels_beyond = *number > std::numeric_limits<int>::max() ||
                                    *number < std::numeric_limits<int>::min();
                    if (!pixels_beyond) out.pixels = static_cast<int>(*number);
                }
            } else if (key == "left_out") {
                if (value.is_array()) {
                    out.left_out.clear();
                    for (const Json& name : value) out.left_out.push_back(python_str(name));
                }
            } else if (key == "split") {
                if (std::optional<std::vector<std::int64_t>> parts = whole_numbers(value)) {
                    split = std::move(*parts);
                }
            } else if (key == "ratio") {
                real(value, out.ratio);
            } else if (key == "batch") {
                whole(value, out.batch);
            } else if (key == "epochs") {
                whole(value, out.epochs);
            } else if (key == "mining") {
                whole(value, out.mining);
            } else if (key == "second_look") {
                if (const std::optional<bool> answer = strict_bool(value)) {
                    out.second_look = *answer;
                }
            } else if (key == "views") {
                whole(value, out.views);
            } else if (key == "threshold") {
                real(value, out.threshold);
            } else if (key == "seed") {
                whole(value, out.seed);
            }
        } catch (const PythonOverflowError&) {
            continue;
        }
    }
    if (pixels_beyond || !std::isfinite(out.metres) || !(out.metres > 0.0) ||
        !(out.pixels > 0)) {
        return Settings();
    }
    // Three shares of 0..100 summing to 100, the first above 0 (a share
    // past 100 makes the sum past it).
    const bool split_fine =
        split.size() == 3 && split[0] > 0 &&
        std::all_of(split.begin(), split.end(),
                    [](std::int64_t s) { return s >= 0 && s <= 100; }) &&
        split[0] + split[1] + split[2] == 100;
    if (split_fine) {
        out.split = {split[0], split[1], split[2]};
    } else {
        out.split = {70, 15, 15};
    }
    if (out.views != 1 && out.views != 2 && out.views != 8) {
        out.views = kSecondLookViews;
    }
    out.mining = std::min<std::int64_t>(std::max<std::int64_t>(out.mining, 0), 5);
    const Settings defaults;
    if (std::isnan(out.ratio)) out.ratio = defaults.ratio;
    if (std::isnan(out.threshold)) out.threshold = defaults.threshold;
    if (out.seed < 0) out.seed = defaults.seed;
    out.ratio = python_min(python_max(out.ratio, 1.0), 100.0);
    out.batch = std::min<std::int64_t>(std::max<std::int64_t>(out.batch, 8), 4096);
    out.epochs = std::min<std::int64_t>(std::max<std::int64_t>(out.epochs, 1), 1000);
    out.threshold = python_min(python_max(out.threshold, 0.05), 0.99);
    return out;
}

// -- the project -----------------------------------------------------------------------

std::map<std::string, std::int64_t> class_counts(const Project& project) {
    std::map<std::string, std::int64_t> counts;
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            if (label.review != kReviewRejected) ++counts[label.class_name];
        }
    }
    return counts;
}

std::vector<std::string> class_order(const Project& project) {
    std::vector<std::string> out = project.classes;
    const std::set<std::string> known(project.classes.begin(),
                                      project.classes.end());
    // The map is sorted by name already: Python's sorted() of the rest.
    for (const auto& [name, count] : class_counts(project)) {
        if (known.count(name) == 0) out.push_back(name);
    }
    return out;
}

std::vector<std::string> taught_classes(const Project& project,
                                        const Settings& settings) {
    const std::map<std::string, std::int64_t> counts = class_counts(project);
    std::vector<std::string> out;
    for (const std::string& name : class_order(project)) {
        const auto found = counts.find(name);
        if (found == counts.end() || found->second < kMinLabels) continue;
        if (std::find(settings.left_out.begin(), settings.left_out.end(), name) !=
            settings.left_out.end()) {
            continue;
        }
        out.push_back(name);
    }
    return out;
}

bool is_complete(const ImageEntry& image, const Notes& notes) {
    if (image.hard_negative_source) return true;
    return std::any_of(image.labels.begin(), image.labels.end(),
                       [&](const Label& label) {
                           return notes.imported.count(label.id) == 0;
                       });
}

bool needs_scan(const ImageEntry& image, const Notes& notes) {
    if (image.hard_negative_source) return false;
    return image.labels.empty() || !is_complete(image, notes);
}

double square_px(const PerAxis& scale, const SnippetSpec& spec) {
    // max(scale[0], 1e-9): a NaN scale stays NaN.
    return static_cast<double>(spec.pixels) / python_max(scale.x, 1e-9);
}

}  // namespace geolabeller::detection
