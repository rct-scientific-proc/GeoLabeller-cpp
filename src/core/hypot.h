#pragma once

namespace geolabeller {

// Python's math.hypot(x, y): the length of (x, y), rounded correctly in
// nearly every case. The C runtime's std::hypot is not the same function -
// the two differ in the last digit for about one pair in six - and a
// distance decides which label is nearest, which pair is listed first and
// whether a label is within the distance at all. Wherever the Python app
// says math.hypot, the port says this.
double python_hypot(double x, double y);

}  // namespace geolabeller
