"""The Unicode tables two C++ files are compiled with, written by Python.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_text_tables.py

It writes three headers under src/core/ (they are committed; run this
again only when the Python the app ships with changes its Unicode data,
its codecs or its XML parser):

  python_text_tables.h   str.casefold() for every character it changes,
                         the zero of every script's decimal digits, and
                         the characters repr() escapes - what
                         core/python_text.cpp answers from
  xml_name_tables.h      which characters past ASCII may start a name and
                         which may continue one, as the XML parser under
                         xml.etree (expat) has them - found by asking it,
                         character by character; core/xml_reader.cpp
                         answers from these
  xml_encoding_tables.h  the eight-bit encodings an XML declaration may
                         name (windows-1252, iso-8859-15 ...): the
                         character of each byte, as Python's codecs give
                         it to the parser
"""
import encodings
import encodings.aliases
import pkgutil
import sys
import textwrap
import unicodedata
import xml.etree.ElementTree as ET
from pathlib import Path
from xml.parsers import expat

CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
CORE = CPP / "src" / "core"
SOURCE = (f"Python {sys.version.split()[0]} (Unicode "
          f"{unicodedata.unidata_version}, {expat.EXPAT_VERSION})")


def characters():
    for point in range(0x110000):
        if not 0xD800 <= point <= 0xDFFF:
            yield point


def rows(items, per_line):
    lines = []
    for start in range(0, len(items), per_line):
        lines.append("    " + " ".join(items[start:start + per_line]))
    return "\n".join(lines)


def ranges(points):
    out = []
    for point in points:
        if out and out[-1][1] == point - 1:
            out[-1][1] = point
        else:
            out.append([point, point])
    return [f"{{0x{a:X}, 0x{b:X}}}," for a, b in out]


# -- str.casefold() and decimal digits ---------------------------------

folds = []
for point in characters():
    folded = chr(point).casefold()
    if folded != chr(point):
        targets = ", ".join(f"0x{ord(c):X}" for c in folded)
        folds.append(f"{{0x{point:X}, {{{targets}}}}},")
zeros = [f"0x{point:X}," for point in characters()
         if unicodedata.category(chr(point)) == "Nd"
         and unicodedata.decimal(chr(point)) == 0]
for text in zeros:
    zero = int(text.rstrip(","), 16)
    assert all(unicodedata.decimal(chr(zero + k)) == k for k in range(10))
unprintable = ranges(point for point in characters()
                     if point >= 0x80 and not chr(point).isprintable())

(CORE / "python_text_tables.h").write_text(f"""#pragma once

// Written by cpp/tests/oracle/make_text_tables.py from
// {SOURCE}.
// Not edited by hand: run the script again when the Python app's Unicode
// data changes.

namespace geolabeller::python_tables {{

// str.casefold(): a character and the one to three it becomes. Sorted by
// the character; one that is not here folds to itself.
struct CaseFold {{
    char32_t from;
    char32_t to[3];
}};

inline constexpr CaseFold kCaseFolds[] = {{
{rows(folds, 2)}
}};

// The zero of each run of ten decimal digits (Unicode category Nd), in
// rising order: the digits Python's float(), int() and \\d read.
inline constexpr char32_t kDecimalZeros[] = {{
{rows(zeros, 8)}
}};

// The characters past ASCII that repr() writes as an escape, the ones
// str.isprintable() is false for: the first and last of each run, in
// rising order. The halves of a surrogate pair are not listed.
struct Run {{
    char32_t first;
    char32_t last;
}};

inline constexpr Run kUnprintable[] = {{
{rows(unprintable, 4)}
}};

}}  // namespace geolabeller::python_tables
""", encoding="utf-8", newline="\n")


# -- XML names ---------------------------------------------

def parses(document: bytes) -> bool:
    try:
        ET.fromstring(document)
    except ET.ParseError:
        return False
    return True


starts, continues = [], []
for point in range(0x80, 0x10000):
    if 0xD800 <= point <= 0xDFFF:
        continue
    character = chr(point).encode("utf-8")
    if parses(b"<" + character + b"/>"):
        starts.append(point)
    elif parses(b"<a" + character + b"/>"):
        continues.append(point)
# Past the sixteen-bit characters nothing is a name character.
assert not parses("<a\U00020000/>".encode("utf-8"))
assert not parses("<\U0001D400/>".encode("utf-8"))

(CORE / "xml_name_tables.h").write_text(f"""#pragma once

// Written by cpp/tests/oracle/make_text_tables.py from
// {SOURCE}.
// Not edited by hand. The XML parser the Python app reads GPX with keeps
// the name characters of XML 1.0's fourth edition; these are its answers,
// asked character by character.

namespace geolabeller::xml_tables {{

struct Range {{
    char32_t first;
    char32_t last;
}};

// Characters past ASCII that may start a name.
inline constexpr Range kNameStart[] = {{
{rows(ranges(starts), 4)}
}};

// Characters past ASCII that may continue a name but not start one.
inline constexpr Range kNameOnly[] = {{
{rows(ranges(continues), 4)}
}};

}}  // namespace geolabeller::xml_tables
""", encoding="utf-8", newline="\n")


# -- eight-bit encodings an XML declaration may name -------------------

# The parser knows UTF-8, UTF-16, ISO-8859-1 and US-ASCII itself; for any
# other declared name it asks Python for the character of each of the 256
# bytes. Every name Python has a codec under is tried here in a document
# of its own. Left out: the names that stand for "this machine's code
# page", which are no fixed table, and the codecs that are a notation
# rather than a table of characters (the escapes, and HZ with its "~").
LEFT_OUT = {"mbcs", "ansi", "dbcs", "oem", "unicode_escape",
            "raw_unicode_escape", "hz", "hz_gb", "hz_gb_2312", "hzgb"}
candidates = set(encodings.aliases.aliases) | set(
    encodings.aliases.aliases.values()) | {
    module.name for module in pkgutil.iter_modules(encodings.__path__)}
candidates = sorted(
    name for name in candidates
    if name not in LEFT_OUT and not name.startswith("_")
    and all(c.isalnum() or c in "._" for c in name))

pages, page_of, names = [], {}, []
for name in candidates:
    document = (f'<?xml version="1.0" encoding="{name}"?><a/>'
                .encode("ascii"))
    try:
        ET.fromstring(document)
    except ET.ParseError as error:
        if str(error).startswith("unknown encoding"):
            names.append((name, -1))        # a table the parser refuses
        continue
    except (LookupError, ValueError):
        continue                            # not a ParseError: no sentence
    table = bytes(range(256)).decode(name, "replace")
    assert len(table) == 256, name
    assert all(ord(table[i]) == i for i in range(128)), name
    high = tuple(0xFFFF if c == "�" else ord(c) for c in table[128:])
    assert all(point <= 0xFFFF for point in high), name
    if high not in page_of:
        page_of[high] = len(pages)
        pages.append(high)
    names.append((name, page_of[high]))

page_rows = []
for index, high in enumerate(pages):
    known = ", ".join(n for n, page in names if page == index)
    comment = textwrap.fill(known, 72, initial_indent="    // ",
                            subsequent_indent="    // ")
    cells = rows([f"0x{point:04X}," for point in high], 8)
    page_rows.append(f"{comment}\n    {{{{\n{cells}\n    }}}},")
name_rows = rows([f'{{"{name}", {page}}},' for name, page in names], 2)

(CORE / "xml_encoding_tables.h").write_text(f"""#pragma once

// Written by cpp/tests/oracle/make_text_tables.py from
// {SOURCE}.
// Not edited by hand. The eight-bit encodings an XML declaration may name
// beyond the four the parser knows itself: for each, the character of
// every byte from 0x80 up (the bytes below are ASCII in all of them).

namespace geolabeller::xml_tables {{

// 0xFFFF: the byte is no character in this encoding.
struct CodePage {{
    char16_t high[128];
}};

inline constexpr CodePage kCodePages[] = {{
{chr(10).join(page_rows)}
}};

// A name as Python files it (lower case, "_" for any run of punctuation)
// and its page; -1 for a table the parser will not take ("unknown
// encoding"). Sorted by name.
struct CodePageName {{
    const char* name;
    int page;
}};

inline constexpr CodePageName kCodePageNames[] = {{
{name_rows}
}};

}}  // namespace geolabeller::xml_tables
""", encoding="utf-8", newline="\n")

print("case folds:", len(folds), "| digit zeros:", len(zeros),
      "| unprintable:", len(unprintable), "runs",
      "| name start:", len(ranges(starts)), "ranges | name only:",
      len(ranges(continues)), "ranges | code pages:", len(pages),
      "under", len(names), "names")
