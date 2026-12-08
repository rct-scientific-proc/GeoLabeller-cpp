#pragma once

// Reading a typed latitude / longitude: the text side of Go to
// Coordinates and Add Waypoint (the Python app's app/goto_location.py; the
// dialogs are not here).
//
// Coordinates are copied out of spreadsheets, mapping sites and field
// notebooks, so the usual spellings are all read: decimal degrees
// ("40.7536, -73.9832"), hemisphere letters or words on either side
// ("40.7536N 73.9832W", "N40 W73", "North 40, West 73"), the words Lat and
// Lon, and degrees / minutes / seconds ("40 45 12.9 N, 73 58 59.5 W").

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/geo.h"

namespace geolabeller {

// Web Mercator has no pixels past this latitude: the dialogs refuse a
// place beyond it.
inline constexpr double kGotoMaxLatitude = 85.05112878;

// One coordinate's tokens: its numbers as typed ("-73", ".5") and its
// mark, a hemisphere letter (N S E W) or an axis word (LAT, LON).
using CoordinateGroup = std::vector<std::string>;

// The text as two token groups, one per coordinate; nullopt when it does
// not come apart into two.
std::optional<std::vector<CoordinateGroup>> tokenise_coordinates(
    std::string_view text);

// True for a token that is a number, not a letter or an axis word.
bool is_number_token(std::string_view token);

struct CoordinateValue {
    double degrees = 0.0;
    // The hemisphere letter, else the axis word, else empty.
    std::string mark;
};

// One token group as degrees: one to three numbers (degrees, minutes,
// seconds), negative for S and W and for a minus on the degrees. nullopt
// for no number, more than three, or a minus on the minutes or seconds.
std::optional<CoordinateValue> group_to_degrees(const CoordinateGroup& group);

// The place the text names, or nullopt when it cannot be understood.
// Latitude comes first unless the marks say otherwise; two latitudes, two
// longitudes, or a place off the globe are refused rather than guessed.
std::optional<LatLon> parse_lat_lon(std::string_view text);

// A place the way the dialog echoes it back: "40.753600° N, 73.983200° W".
std::string format_lat_lon(LatLon place);

}  // namespace geolabeller
