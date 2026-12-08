#include "core/display_settings.h"

#include "core/numbers.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace geolabeller {

namespace {

constexpr double kContrastBase = 8.0;
constexpr double kBrightnessStep = 1.27;

// Python's round(): halves go to the even neighbour.
double round_half_even(double value) { return std::nearbyint(value); }

double round_to(double value, int digits) {
    return round_decimal(value, digits);
}

// A JSON number, or a text that spells one (float("2.5")).
std::optional<double> as_number(const Json& value) {
    if (value.is_boolean()) return value.get<bool>() ? 1.0 : 0.0;
    if (value.is_number()) return value.get<double>();
    if (value.is_string()) {
        const std::string& text = value.get_ref<const std::string&>();
        char* end = nullptr;
        const double number = std::strtod(text.c_str(), &end);
        if (end != text.c_str() && *end == '\0') return number;
    }
    return std::nullopt;
}

}  // namespace

// -- ChannelAdjust -----------------------------------------------------------

bool ChannelAdjust::is_identity() const {
    return !hidden && brightness == 0 && contrast == 0 &&
           std::abs(gamma - 1.0) < 1e-9;
}

ChannelAdjust ChannelAdjust::clamped() const {
    ChannelAdjust out;
    out.brightness = std::clamp(brightness, -100, 100);
    out.contrast = std::clamp(contrast, -100, 100);
    out.gamma = round_to(std::clamp(gamma, 0.2, 5.0), 2);
    out.hidden = hidden;
    return out;
}

std::array<std::uint8_t, 256> ChannelAdjust::table() const {
    std::array<std::uint8_t, 256> out{};
    if (hidden) return out;
    const double gain = std::pow(kContrastBase, contrast / 100.0);
    for (int i = 0; i < 256; ++i) {
        // Brightness first, then contrast around mid-grey: a dim picture
        // is lifted into the middle and then spread.
        double value = i + brightness * kBrightnessStep;
        value = (value - 128.0) * gain + 128.0;
        value = std::clamp(value, 0.0, 255.0) / 255.0;
        if (std::abs(gamma - 1.0) > 1e-9) {
            value = std::pow(value, 1.0 / gamma);
        }
        out[static_cast<size_t>(i)] =
            static_cast<std::uint8_t>(round_half_even(value * 255.0));
    }
    return out;
}

Json ChannelAdjust::to_json() const {
    Json data = Json::object();
    data["brightness"] = brightness;
    data["contrast"] = contrast;
    data["gamma"] = gamma;
    if (hidden) data["hidden"] = true;
    return data;
}

ChannelAdjust ChannelAdjust::from_json(const Json& data) {
    if (!data.is_object()) return {};
    const auto number = [&](const char* key, double fallback)
        -> std::optional<double> {
        const auto found = data.find(key);
        if (found == data.end()) return fallback;
        return as_number(*found);
    };
    const auto brightness = number("brightness", 0.0);
    const auto contrast = number("contrast", 0.0);
    const auto gamma = number("gamma", 1.0);
    if (!brightness || !contrast || !gamma) return {};
    if (!std::isfinite(*brightness) || !std::isfinite(*contrast) ||
        !std::isfinite(*gamma)) {
        return {};
    }
    ChannelAdjust out;
    out.brightness = static_cast<int>(
        round_half_even(std::clamp(*brightness, -100.0, 100.0)));
    out.contrast = static_cast<int>(
        round_half_even(std::clamp(*contrast, -100.0, 100.0)));
    out.gamma = round_to(std::clamp(*gamma, 0.2, 5.0), 2);
    const auto hidden = data.find("hidden");
    out.hidden = hidden != data.end() && hidden->is_boolean() &&
                 hidden->get<bool>();
    return out;
}

// -- Stretch -------------------------------------------------------------------

Stretch Stretch::clamped() const {
    if (!std::isfinite(low) || !std::isfinite(high)) return {};
    if (kind == Kind::Range) {
        return high > low ? Stretch{Kind::Range, low, high} : Stretch{};
    }
    const double lo = round_to(std::clamp(low, 0.0, 100.0), 1);
    const double hi = round_to(std::clamp(high, 0.0, 100.0), 1);
    if (hi <= lo) return {};
    return Stretch{Kind::Percentile, lo, hi};
}

std::string Stretch::describe() const {
    return (kind == Kind::Range ? "values " : "percentiles ") + general(low) +
           " to " + general(high);
}

Json Stretch::to_json() const {
    Json data = Json::object();
    data["kind"] = kind == Kind::Range ? "range" : "percentile";
    data["low"] = low;
    data["high"] = high;
    return data;
}

Stretch Stretch::from_json(const Json& data) {
    if (!data.is_object()) return {};
    const auto kind = data.find("kind");
    if (kind == data.end() || !kind->is_string()) return {};
    const std::string& name = kind->get_ref<const std::string&>();
    if (name != "percentile" && name != "range") return {};
    const auto low = data.find("low");
    const auto high = data.find("high");
    if (low == data.end() || high == data.end()) return {};
    const auto lo = as_number(*low);
    const auto hi = as_number(*high);
    if (!lo || !hi) return {};
    return Stretch{name == "range" ? Kind::Range : Kind::Percentile, *lo, *hi}
        .clamped();
}

// -- DisplaySettings -----------------------------------------------------------

std::array<int, 3> DisplaySettings::source_bands(int count) const {
    count = std::max(1, count);
    if (mode == Mode::Single) {
        const int b = std::clamp(band, 1, count);
        return {b, b, b};
    }
    if (!bands) return count >= 3 ? std::array<int, 3>{1, 2, 3}
                                  : std::array<int, 3>{1, 1, 1};
    return {std::clamp((*bands)[0], 1, count), std::clamp((*bands)[1], 1, count),
            std::clamp((*bands)[2], 1, count)};
}

bool DisplaySettings::same_read(const DisplaySettings& other) const {
    if (mode != other.mode || !(stretch == other.stretch) ||
        palette != other.palette) {
        return false;
    }
    return mode == Mode::Single ? band == other.band : bands == other.bands;
}

std::optional<std::array<std::array<std::uint8_t, 256>, 3>>
DisplaySettings::lut() const {
    if (mode == Mode::Single) {
        if (channels[0].is_identity()) return std::nullopt;
        const auto table = channels[0].table();
        return std::array<std::array<std::uint8_t, 256>, 3>{table, table,
                                                            table};
    }
    if (channels[0].is_identity() && channels[1].is_identity() &&
        channels[2].is_identity()) {
        return std::nullopt;
    }
    return std::array<std::array<std::uint8_t, 256>, 3>{
        channels[0].table(), channels[1].table(), channels[2].table()};
}

Json DisplaySettings::to_json() const {
    Json data = Json::object();
    data["mode"] = mode == Mode::Single ? "single" : "rgb";
    if (mode == Mode::Single) {
        data["band"] = band;
        data["channels"] = Json::array({channels[0].to_json()});
    } else {
        if (bands) data["bands"] = *bands;
        Json list = Json::array();
        for (const ChannelAdjust& channel : channels) {
            list.push_back(channel.to_json());
        }
        data["channels"] = std::move(list);
    }
    if (!stretch.is_default()) data["stretch"] = stretch.to_json();
    if (palette) data["palette"] = *palette;
    return data;
}

DisplaySettings DisplaySettings::from_json(const Json& data) {
    DisplaySettings out;
    if (!data.is_object()) return out;
    const auto mode = data.find("mode");
    if (mode != data.end() && mode->is_string() &&
        mode->get_ref<const std::string&>() == "single") {
        out.mode = Mode::Single;
    }
    const auto raw = data.find("channels");
    if (raw != data.end() && raw->is_array()) {
        for (size_t i = 0; i < raw->size() && i < 3; ++i) {
            out.channels[i] = ChannelAdjust::from_json((*raw)[i]);
        }
    }
    const auto band = data.find("band");
    if (band != data.end()) {
        if (const auto number = as_number(*band);
            number && std::isfinite(*number)) {
            out.band = std::max(1, static_cast<int>(*number));
        }
    }
    const auto bands = data.find("bands");
    if (bands != data.end() && bands->is_array() && bands->size() == 3) {
        std::array<int, 3> chosen{};
        bool good = true;
        for (size_t i = 0; i < 3; ++i) {
            const auto number = as_number((*bands)[i]);
            if (!number || !std::isfinite(*number)) {
                good = false;
                break;
            }
            chosen[i] = std::max(1, static_cast<int>(*number));
        }
        if (good) out.bands = chosen;
    }
    if (out.mode == Mode::Single) {
        // One channel: hiding it would only blank the image.
        out.channels[0].hidden = false;
        out.channels[1] = {};
        out.channels[2] = {};
        out.bands.reset();
    }
    const auto stretch = data.find("stretch");
    if (stretch != data.end()) out.stretch = Stretch::from_json(*stretch);
    const auto palette = data.find("palette");
    if (palette != data.end() && !palette->is_null()) {
        // bool(value), as Python has it.
        if (palette->is_boolean()) {
            out.palette = palette->get<bool>();
        } else if (palette->is_number()) {
            out.palette = palette->get<double>() != 0.0;
        } else if (palette->is_string()) {
            out.palette = !palette->get_ref<const std::string&>().empty();
        } else {
            out.palette = !palette->empty();
        }
    }
    return out;
}

ChannelAdjust auto_adjust(const std::array<double, 256>& histogram) {
    double total = 0.0;
    for (const double count : histogram) total += count;
    if (total <= 0.0) return {};
    // numpy.searchsorted(cumulative, q): the first place whose cumulative
    // share reaches q.
    const auto place = [&](double share) {
        double running = 0.0;
        for (int i = 0; i < 256; ++i) {
            running += histogram[static_cast<size_t>(i)];
            if (running / total >= share) return i;
        }
        return 256;
    };
    const int low = place(0.02);
    const int high = place(0.98);
    if (high <= low) return {};
    double gain = 255.0 / (high - low);
    double contrast = 100.0 * std::log(gain) / std::log(kContrastBase);
    contrast = std::clamp(contrast, -100.0, 100.0);
    gain = std::pow(kContrastBase, round_half_even(contrast) / 100.0);
    // Place the window's low end at 0: (low + shift - 128) * gain + 128 = 0.
    const double shift = 128.0 - 128.0 / gain - low;
    const double brightness =
        std::clamp(shift / kBrightnessStep, -100.0, 100.0);
    ChannelAdjust out;
    out.brightness = static_cast<int>(round_half_even(brightness));
    out.contrast = static_cast<int>(round_half_even(contrast));
    out.gamma = 1.0;
    return out.clamped();
}

// -- groups ----------------------------------------------------------------------

const DisplaySettings& resolve(const DisplayByGroup& by_group,
                               std::string_view group_path) {
    static const DisplaySettings fallback{};
    while (!group_path.empty() && group_path.front() == '/') {
        group_path.remove_prefix(1);
    }
    while (!group_path.empty() && group_path.back() == '/') {
        group_path.remove_suffix(1);
    }
    std::string path(group_path);
    for (;;) {
        const auto found = by_group.find(path);
        if (found != by_group.end()) return found->second;
        if (path.empty()) return fallback;
        const size_t cut = path.find_last_of('/');
        path = cut == std::string::npos ? std::string() : path.substr(0, cut);
    }
}

std::optional<std::string> moved_path(
    std::string_view group_path,
    const std::vector<std::pair<std::string, std::string>>& moves) {
    const std::pair<std::string, std::string>* best = nullptr;
    for (const auto& move : moves) {
        const std::string& old = move.first;
        const bool at = group_path == old;
        const bool under = group_path.size() > old.size() &&
                           group_path.substr(0, old.size()) == old &&
                           group_path[old.size()] == '/';
        if ((at || under) &&
            (best == nullptr || old.size() > best->first.size())) {
            best = &move;
        }
    }
    if (best == nullptr) return std::nullopt;
    return best->second + std::string(group_path.substr(best->first.size()));
}

bool move_groups(
    DisplayByGroup& by_group,
    const std::vector<std::pair<std::string, std::string>>& moves,
    const std::function<bool(const std::string&)>& still_filed) {
    bool changed = false;
    std::vector<std::string> keys;
    for (const auto& entry : by_group) keys.push_back(entry.first);
    for (const std::string& key : keys) {
        const auto target = moved_path(key, moves);
        if (!target || *target == key) continue;
        if (by_group.find(*target) == by_group.end()) {
            by_group[*target] = by_group[key];
            changed = true;
        }
        if (!still_filed || !still_filed(key)) {
            by_group.erase(key);
            changed = true;
        }
    }
    return changed;
}

DisplayByGroup display_settings_from_json(const Json& data) {
    DisplayByGroup out;
    if (!data.is_object()) return out;
    for (const auto& [group, value] : data.items()) {
        out[group] = DisplaySettings::from_json(value);
    }
    return out;
}

}  // namespace geolabeller
