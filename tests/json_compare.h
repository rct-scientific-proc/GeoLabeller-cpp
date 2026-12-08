#pragma once

// Comparing what this program wrote with what the Python app wrote.
//
// Everything must be the same - the same fields in the same order, the
// same values of the same kind - except the numbers each program computes
// for itself from the georeferencing (corners, distances, the ground place
// of a label that had none). Those come out of two builds of PROJ and may
// differ in the last digits; they are compared within a tolerance.

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "core/json.h"

namespace geolabeller::testing {

struct CompareOptions {
    // Label pixel positions within a relative 1e-12 instead of exactly
    // (for results that went through one more multiply and divide).
    bool loose_pixels = false;
    // unique_id / object_id not compared (made up on load, at random).
    bool skip_identifiers = false;
    // Whole numbers and floats of the same value count as the same.
    bool any_number_kind = false;
};

inline std::string read_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    std::string text = buffer.str();
    // Line endings are not the point of any comparison here.
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if (c != '\r') out += c;
    }
    return out;
}

inline Json read_json(const std::string& path) {
    return Json::parse(read_text(path));
}

inline double tolerance_for(const std::string& key, const std::string& parent,
                            const CompareOptions& options) {
    if (key == "geodesic_distance" || key == "geodesic_width_m" ||
        key == "geodesic_height_m") {
        return 0.0015;                  // metres, written to 3 decimals
    }
    if (key == "lat" || key == "lon") {
        (void)parent;
        return 1e-10;                   // degrees: a hundredth of a millimetre
    }
    if (options.loose_pixels && (key == "pixel_x" || key == "pixel_y")) {
        return 1e-12;
    }
    return 0.0;
}

// Every difference between ``mine`` and ``theirs``, one line each. Where a
// number is within its tolerance, ``mine`` takes theirs, so a text
// comparison afterwards sees only real differences.
inline void compare(Json& mine, const Json& theirs,
                    const CompareOptions& options,
                    std::vector<std::string>& differences,
                    const std::string& at = "", const std::string& key = "",
                    const std::string& parent = "") {
    if (options.skip_identifiers &&
        (key == "unique_id" || key == "object_id")) {
        mine = theirs;
        return;
    }
    if (mine.is_object() && theirs.is_object()) {
        std::vector<std::string> my_keys;
        std::vector<std::string> their_keys;
        for (const auto& item : mine.items()) my_keys.push_back(item.key());
        for (const auto& item : theirs.items()) {
            their_keys.push_back(item.key());
        }
        if (my_keys != their_keys) {
            std::string a;
            std::string b;
            for (const auto& k : my_keys) a += k + " ";
            for (const auto& k : their_keys) b += k + " ";
            differences.push_back(at + ": fields [" + a + "] != [" + b + "]");
        }
        for (const std::string& k : my_keys) {
            if (theirs.contains(k)) {
                compare(mine[k], theirs[k], options, differences,
                        at + "/" + k, k, key);
            }
        }
        return;
    }
    if (mine.is_array() && theirs.is_array()) {
        if (mine.size() != theirs.size()) {
            differences.push_back(at + ": " + std::to_string(mine.size()) +
                                  " items != " +
                                  std::to_string(theirs.size()));
            return;
        }
        for (size_t i = 0; i < mine.size(); ++i) {
            compare(mine[i], theirs[i], options, differences,
                    at + "/" + std::to_string(i), key, parent);
        }
        return;
    }
    if (mine.is_number() && theirs.is_number() && !mine.is_boolean() &&
        !theirs.is_boolean()) {
        const bool same_kind = mine.is_number_float() ==
                               theirs.is_number_float();
        const double a = mine.get<double>();
        const double b = theirs.get<double>();
        const double tolerance = tolerance_for(key, parent, options);
        const double scale = (key == "pixel_x" || key == "pixel_y")
                                 ? std::max(1.0, std::abs(b))
                                 : 1.0;
        const bool close = a == b || std::abs(a - b) <= tolerance * scale;
        if (!close || (!same_kind && !options.any_number_kind &&
                       key != "affine_coeffs")) {
            differences.push_back(at + ": " + mine.dump() + " != " +
                                  theirs.dump());
        } else {
            mine = theirs;
        }
        return;
    }
    if (mine != theirs) {
        differences.push_back(at + ": " + mine.dump() + " != " +
                              theirs.dump());
    }
}

inline std::string joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) out += line + "\n";
    return out;
}

}  // namespace geolabeller::testing
