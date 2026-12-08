#include "core/numbers.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace geolabeller {

std::string fixed(double value, int digits) {
    char text[352];
    std::snprintf(text, sizeof text, "%.*f", digits, value);
    return text;
}

double round_decimal(double value, int digits) {
    if (!std::isfinite(value)) return value;
    // The C runtime prints the exact value correctly rounded, which is
    // what Python's round does.
    return std::strtod(fixed(value, digits).c_str(), nullptr);
}

std::string general(double value) {
    char text[64];
    std::snprintf(text, sizeof text, "%g", value);
    return text;
}

}  // namespace geolabeller
