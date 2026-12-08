#pragma once

// Python's own handling of text, for the places where a port has to give
// the Python app's answer and the C++ library's would differ: what
// str.strip() takes off (white space of every script, not only ASCII's),
// str.casefold(), what float() and int() read (digits of every script,
// underscores between digits), and how str() spells a number.
//
// The tables are Python 3.14's (Unicode 16), written out by
// tests/oracle/make_text_tables.py.

#include <cstdint>
#include <optional>
#include <stdexcept>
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

// f"{value:,}" of a whole number: "4,800", "-1,234,567".
std::string python_grouped(std::int64_t value);

// f"{value:.{digits}%}": the value times 100, as python_fixed, then "%".
std::string python_percent(double value, int digits);

// -- values read from JSON ---------------------------------------------------

// bool(value): false for null, false, zero, "" and an empty list or
// object.
bool python_truthy(const Json& value);

// str(value): a text as it is, a number as Python spells it, True, False,
// None, and a list or an object with the repr() of what it holds (quotes,
// escapes for what cannot be printed).
std::string python_str(const Json& value);

// repr(text): the text in quotes, with escapes for what cannot be printed.
std::string python_repr(std::string_view text);

// Python raised OverflowError: int() of an infinite float. what() is
// Python's message.
class PythonOverflowError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// float(value): a number as a float, True and False as 1.0 and 0.0, a
// text by python_float; nullopt where Python raises TypeError or
// ValueError (null, a list, an object, a text that spells no number).
// (Python also raises OverflowError for an integer too large for a float;
// python_json_load has already made such an integer an infinite float.)
std::optional<double> python_float_of(const Json& value);

// int(value): a whole number as it is, a float cut toward zero, True and
// False as 1 and 0, a text that spells a whole number in base 10 (white
// space around it, a sign, digits of any script, single underscores
// between digits). nullopt where Python raises TypeError or ValueError (a
// NaN among them) - and, unlike Python, whose integers are unbounded, for
// a number beyond 64 bits. Throws PythonOverflowError for an infinite
// float, as Python does.
std::optional<std::int64_t> python_int_of(const Json& value);

}  // namespace geolabeller
