"""The tables behind core/python_lower.cpp, read out of Python itself.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_lowercase_tables.py

It writes src/core/python_lower_tables.h. The relocation logic compares
path components and file names by str.lower(), so the C++ lower-cases text
as this Python does: run this again when the Python app moves to a Python
with a newer Unicode (make_relocate_fixtures.py writes the expected
answers the C++ is then tested against).

Three tables, each found by asking str.lower():
  kLower       the code points whose lower case is one other code point,
               as runs (first, last, step, how far to move)
  kCased       cased and not case-ignorable, as ranges
  kIgnorable   case-ignorable, as ranges
The last two decide the one rule that looks at context: a capital sigma
at the end of a word becomes a final sigma. U+0130, the only code point
whose lower case is two code points, is written into the C++ by hand.
"""
import sys
import unicodedata
from pathlib import Path

CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
OUT = CPP / "src" / "core" / "python_lower_tables.h"

SIGMA = "Σ"
FINAL = "ς"


def code_points():
    for cp in range(0x110000):
        if not 0xD800 <= cp <= 0xDFFF:
            yield cp


def lower_runs() -> list:
    single = {}
    for cp in code_points():
        low = chr(cp).lower()
        if low == chr(cp) or cp == 0x3A3:
            continue                    # the sigma is decided by context
        if len(low) != 1:
            if cp != 0x130:
                raise SystemExit(f"U+{cp:04X} lower-cases to {len(low)} "
                                 "code points: the C++ knows only U+0130")
            continue
        single[cp] = ord(low)
    items = sorted(single.items())
    runs = []
    i = 0
    while i < len(items):
        cp, low = items[i]
        delta = low - cp
        best = (cp, cp, 1)
        for step in (1, 2):
            j, last = i, cp
            while (j + 1 < len(items) and items[j + 1][0] == last + step
                   and items[j + 1][1] - items[j + 1][0] == delta):
                j += 1
                last = items[j][0]
            # A run of every second code point must not step over one
            # that has a mapping of its own.
            if step == 2 and any(x in single for x in range(cp + 1, last, 2)):
                continue
            if (last - cp) // step > (best[1] - best[0]) // best[2]:
                best = (cp, last, step)
        runs.append((best[0], best[1], best[2], delta))
        i += (best[1] - best[0]) // best[2] + 1
    return runs


def cased(cp: int) -> bool:
    """Cased and not case-ignorable: a sigma after it is a final one."""
    return (chr(cp) + SIGMA).lower()[-1] == FINAL


def ignorable(cp: int) -> bool:
    """Case-ignorable: looked through when the sigma's word is read."""
    return ("a" + chr(cp) + SIGMA).lower()[-1] == FINAL and not cased(cp)


def ranges_of(predicate) -> list:
    out = []
    start = None
    previous = None
    for cp in code_points():
        hit = predicate(cp)
        if start is not None and (not hit or cp != previous + 1):
            out.append((start, previous))
            start = None
        if hit and start is None:
            start = cp
        previous = cp
    if start is not None:
        out.append((start, previous))
    return out


def rows(items: list) -> str:
    """The items on indented lines of at most 80 columns."""
    lines = ["   "]
    for item in items:
        if len(lines[-1]) + 1 + len(item) > 80:
            lines.append("   ")
        lines[-1] += " " + item
    return "\n".join(lines)


def main():
    lower = lower_runs()
    cased_ranges = ranges_of(cased)
    ignorable_ranges = ranges_of(ignorable)
    version = ".".join(str(n) for n in sys.version_info[:3])
    unicode = unicodedata.unidata_version
    text = f"""#pragma once

// Written by tests/oracle/make_lowercase_tables.py from Python {version}
// (Unicode {unicode}). Not edited by hand: run the script again.

#include <cstdint>

namespace geolabeller::lower_tables {{

// Code points first, first + step, ... last each move by ``delta``.
struct LowerRun {{
    char32_t first;
    char32_t last;
    std::uint8_t step;
    std::int32_t delta;
}};

struct Range {{
    char32_t first;
    char32_t last;
}};

inline constexpr LowerRun kLower[] = {{
{rows([f"{{0x{a:X}, 0x{b:X}, {s}, {d}}}," for a, b, s, d in lower])}
}};

// Cased, and not case-ignorable.
inline constexpr Range kCased[] = {{
{rows([f"{{0x{a:X}, 0x{b:X}}}," for a, b in cased_ranges])}
}};

inline constexpr Range kIgnorable[] = {{
{rows([f"{{0x{a:X}, 0x{b:X}}}," for a, b in ignorable_ranges])}
}};

}}  // namespace geolabeller::lower_tables
"""
    OUT.write_text(text, encoding="utf-8", newline="\n")
    print(f"{OUT.name}: {len(lower)} runs, {len(cased_ranges)} cased and "
          f"{len(ignorable_ranges)} case-ignorable ranges")


if __name__ == "__main__":
    main()
