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

double python_floordiv(double a, double b) {
    double mod = std::fmod(a, b);
    double div = (a - mod) / b;
    if (mod != 0.0 && (b < 0.0) != (mod < 0.0)) div -= 1.0;
    if (div != 0.0) {
        double whole = std::floor(div);
        if (div - whole > 0.5) whole += 1.0;
        return whole;
    }
    return std::copysign(0.0, a / b);
}

}  // namespace geolabeller
