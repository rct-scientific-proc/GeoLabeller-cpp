#pragma once

// How a group's imagery is drawn: which bands, the stretch that turns
// 16-bit and floating-point values into display bytes, and brightness,
// contrast and gamma per channel. Display only: nothing measured, stored
// or exported goes through these.
//
// Settings belong to a project group and are inherited by its sub-groups
// unless they set their own (resolve). Saved in the project under
// "display_settings", keyed by group path.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/json.h"

namespace geolabeller {

struct ChannelAdjust {
    int brightness = 0;         // -100 .. 100
    int contrast = 0;           // -100 .. 100
    double gamma = 1.0;         // 0.2 .. 5.0
    bool hidden = false;        // drawn as exactly zero; the sliders kept

    bool is_identity() const;
    ChannelAdjust clamped() const;
    // This channel's lookup table: display byte in, display byte out.
    std::array<std::uint8_t, 256> table() const;

    Json to_json() const;
    static ChannelAdjust from_json(const Json& data);
    bool operator==(const ChannelAdjust&) const = default;
};

struct Stretch {
    enum class Kind { Percentile, Range };
    Kind kind = Kind::Percentile;
    double low = 2.0;           // percentiles of each band, or values
    double high = 98.0;

    bool is_default() const { return *this == Stretch{}; }
    // Percentiles to a tenth within 0..100, low below high; a window that
    // is no window at all falls back to the default.
    Stretch clamped() const;
    std::string describe() const;

    Json to_json() const;
    static Stretch from_json(const Json& data);
    bool operator==(const Stretch&) const = default;
};

struct DisplaySettings {
    enum class Mode { Rgb, Single };
    Mode mode = Mode::Rgb;
    // Rgb: the 1-based bands for red, green, blue; unset = the file's own
    // first three.
    std::optional<std::array<int, 3>> bands;
    int band = 1;               // Single: the band drawn as grey
    std::array<ChannelAdjust, 3> channels{};
    Stretch stretch{};
    // The file's own colour table: unset draws through it, false draws
    // the values as grey instead.
    std::optional<bool> palette;

    bool is_default() const { return *this == DisplaySettings{}; }

    // The three 1-based source bands for red, green and blue, for a file
    // of ``count`` bands. A band the file does not have falls back to its
    // last one.
    std::array<int, 3> source_bands(int count) const;

    // True when switching between the two needs the pixels read again
    // (other bands, another stretch, the colour table on or off), not
    // just another lookup table.
    bool same_read(const DisplaySettings& other) const;

    // The three lookup tables (red, green, blue); nullopt when nothing is
    // adjusted, so callers skip the work.
    std::optional<std::array<std::array<std::uint8_t, 256>, 3>> lut() const;

    Json to_json() const;
    static DisplaySettings from_json(const Json& data);
    bool operator==(const DisplaySettings&) const = default;
};

// Brightness and contrast that stretch a band's 2-98 percentile window of
// display values over 0..255 (gamma back to 1). ``histogram``: 256 counts.
ChannelAdjust auto_adjust(const std::array<double, 256>& histogram);

using DisplayByGroup = std::map<std::string, DisplaySettings>;

// The settings that apply to ``group_path``: its own, else the nearest
// ancestor's, else the default.
const DisplaySettings& resolve(const DisplayByGroup& by_group,
                               std::string_view group_path);

// ``group_path`` as it reads once the groups of ``moves`` - (old path, new
// path) each - are where they were dragged to; nullopt when it is at or
// under none of them. Where two apply, the deeper one does.
std::optional<std::string> moved_path(
    std::string_view group_path,
    const std::vector<std::pair<std::string, std::string>>& moves);

// Groups were dragged elsewhere in the tree: every entry at or under a
// moved group's old path goes to the same place under its new path. True
// when anything changed. ``still_filed(path)`` says whether images are
// still filed at or under an old path; its entry then stays there as well.
// An entry already at the destination stays, and the one that came is
// dropped. For whatever the project keeps by group path: ``by_group`` is a
// std::map from a group path to it.
template <typename ByGroup>
bool move_groups(
    ByGroup& by_group,
    const std::vector<std::pair<std::string, std::string>>& moves,
    const std::function<bool(const std::string&)>& still_filed = {}) {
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

// The "display_settings" entry of a project file, parsed. Tolerant:
// anything unreadable is the default.
DisplayByGroup display_settings_from_json(const Json& data);

}  // namespace geolabeller
