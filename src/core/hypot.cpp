#include "core/hypot.h"

#include <cfloat>
#include <cmath>

namespace geolabeller {

namespace {

// A sum or a product with nothing lost: the rounded value, and what the
// rounding dropped.
struct TwoPart {
    double hi;
    double lo;
};

// a + b, for |a| >= |b|.
TwoPart exact_sum(double a, double b) {
    const double x = a + b;
    const double y = (a - x) + b;
    return {x, y};
}

TwoPart exact_product(double x, double y) {
    const double z = x * y;
    const double zz = std::fma(x, y, -z);
    return {z, zz};
}

// CPython's vector_norm (Modules/mathmodule.c) for two values: both scaled
// by a power of two so the larger is in 0.5..1, squared and summed without
// rounding error, the root taken and then corrected once from what the
// root's own square leaves over.
double norm(double first, double second, double largest) {
    int exponent = 0;
    (void)std::frexp(largest, &exponent);
    if (exponent < -1023) {
        // Subnormal: the scale below would overflow. Made normal first.
        return DBL_MIN *
               norm(first / DBL_MIN, second / DBL_MIN, largest / DBL_MIN);
    }
    const double scale = std::ldexp(1.0, -exponent);
    double sum = 1.0;
    double product_lost = 0.0;
    double sum_lost = 0.0;
    const double values[2] = {first, second};
    for (const double value : values) {
        const double x = value * scale;
        const TwoPart square = exact_product(x, x);
        const TwoPart total = exact_sum(sum, square.hi);
        sum = total.hi;
        product_lost += square.lo;
        sum_lost += total.lo;
    }
    double h = std::sqrt(sum - 1.0 + (product_lost + sum_lost));
    const TwoPart square = exact_product(-h, h);
    const TwoPart total = exact_sum(sum, square.hi);
    sum = total.hi;
    product_lost += square.lo;
    sum_lost += total.lo;
    const double left_over = sum - 1.0 + (product_lost + sum_lost);
    h += left_over / (2.0 * h);
    return h / scale;
}

}  // namespace

double python_hypot(double x, double y) {
    const double first = std::fabs(x);
    const double second = std::fabs(y);
    const bool not_a_number = std::isnan(first) || std::isnan(second);
    double largest = 0.0;
    if (first > largest) largest = first;
    if (second > largest) largest = second;
    // An infinite side wins over one that is no number, as in Python.
    if (std::isinf(largest)) return largest;
    if (not_a_number) return std::nan("");
    if (largest == 0.0) return largest;
    return norm(first, second, largest);
}

}  // namespace geolabeller
