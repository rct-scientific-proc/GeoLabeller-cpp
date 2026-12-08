#pragma once

#include <string>

namespace geolabeller {

// Python's round(value, digits): the nearest decimal with that many
// places to the number's exact value. Not the same as scaling, rounding
// and scaling back - round(5.55, 1) is 5.5, because 5.55 is stored a
// little below it. Values written to a file are rounded this way so both
// programs write the same digits.
double round_decimal(double value, int digits);

// Python's f"{value:.{digits}f}".
std::string fixed(double value, int digits);

// Python's f"{value:g}" (six significant digits, no trailing zeros).
std::string general(double value);

}  // namespace geolabeller
