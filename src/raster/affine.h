#pragma once

// A pixel-to-map transform, and the arithmetic the Python app does with
// one (the affine package's), operation for operation: a window's place
// is worked out from these numbers and has to come out the same.

#include <array>
#include <cmath>
#include <optional>

namespace geolabeller::raster {

// Pixel to map coordinates: x = a*col + b*row + c, y = d*col + e*row + f,
// held as (a, b, c, d, e, f).
using Affine = std::array<double, 6>;

inline constexpr Affine kIdentityAffine = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};

// transform * (column, row)
inline void affine_apply(const Affine& t, double column, double row,
                         double& x, double& y) {
    x = column * t[0] + row * t[1] + t[2];
    y = column * t[3] + row * t[4] + t[5];
}

// s * o: ``o`` first, then ``s``.
inline Affine affine_times(const Affine& s, const Affine& o) {
    return {s[0] * o[0] + s[1] * o[3],
            s[0] * o[1] + s[1] * o[4],
            s[0] * o[2] + s[1] * o[5] + s[2],
            s[3] * o[0] + s[4] * o[3],
            s[3] * o[1] + s[4] * o[4],
            s[3] * o[2] + s[4] * o[5] + s[5]};
}

inline Affine affine_translation(double x, double y) {
    return {1.0, 0.0, x, 0.0, 1.0, y};
}

// Every number within ``precision`` of the other's.
inline bool affine_almost_equals(const Affine& a, const Affine& b,
                                 double precision = 1e-5) {
    for (size_t i = 0; i < a.size(); ++i) {
        if (!(std::abs(a[i] - b[i]) < precision)) return false;
    }
    return true;
}

// Map to pixel coordinates; nullopt for a transform that folds the image
// onto a line or a point.
inline std::optional<Affine> affine_inverse(const Affine& t) {
    const double determinant = t[0] * t[4] - t[1] * t[3];
    if (determinant == 0.0) return std::nullopt;
    const double idet = 1.0 / determinant;
    const double ra = t[4] * idet;
    const double rb = -t[1] * idet;
    const double rd = -t[3] * idet;
    const double re = t[0] * idet;
    return Affine{ra, rb, -t[2] * ra - t[5] * rb,
                  rd, re, -t[2] * rd - t[5] * re};
}

}  // namespace geolabeller::raster
