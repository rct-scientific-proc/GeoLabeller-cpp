#pragma once

// Python's own handling of text, for the places where a port has to give
// the Python app's answer and the C++ library's would differ: what
// str.strip() takes off (white space of every script, not only ASCII's),
// str.casefold(), what float() and int() read (digits of every script,
// underscores between digits), and how str() spells a number.
//
// The tables are Python 3.14's (Unicode 16), written out by
// tests/oracle/make_text_tables.py.

#include <optional>
#include <string>
#include <string_view>

#include "core/json.h"

namespace geolabeller {

// -- characters -------------------------------------------------------------

// The characters of UTF-8 text. A byte that is not part of a well-formed
// character comes out as U+FFFD, one for each such byte.
std::u32string code_points(std::string_view text);
void append_utf8(std::string& out, char32_t character);
std::string utf8(std::u32string_view characters);

// str.isspace() of one character.
bool python_is_space(char32_t character);

// 0-9 for a decimal digit of any script ("5", Arabic-Indic, full-width
// ...), else -1.
int python_decimal_digit(char32_t character);

// -- str methods --------------------------------------------------------------

// text.strip()
std::string python_strip(std::string_view text);

// text.casefold(): what two names are compared by when letter case is
// not to matter.
std::string python_casefold(std::string_view text);

// -- numbers ------------------------------------------------------------------

// The text float() and int() work on: every decimal digit as its ASCII
// digit and every white-space character past ASCII as a space; any other
// character past ASCII as "?", which no number holds.
std::string python_number_text(std::string_view text);

// float(text), or nullopt where Python raises ValueError. "1e400" is
// infinity and "nan" a NaN, as there.
std::optional<double> python_float(std::string_view text);

// repr(value) and str(value) of a float: the shortest digits that read
// back the same, "1e+16" from sixteen whole digits on and "1e-05" below
// 0.0001, ".0" on a whole number.
std::string python_float_repr(double value);

// f"{value:.{digits}f}": the number's exact value to that many places,
// a tie to the even digit; "nan", "inf" and "-inf" as Python spells them.
std::string python_fixed(double value, int digits);

// -- values read from JSON ---------------------------------------------------

// bool(value): false for null, false, zero, "" and an empty list or
// object.
bool python_truthy(const Json& value);

// str(value). Exact for text, numbers, true, false and null. A list or
// an object is spelled as Python spells it, except that a character past
// ASCII inside a text is written as it is (Python escapes the unprintable
// ones).
std::string python_str(const Json& value);

}  // namespace geolabeller
