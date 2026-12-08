"""The Unicode tables behind raster/optimize_export.cpp, read out of Python.

    ../python/.venv/Scripts/python.exe tests/oracle/make_optimize_export_tables.py

It writes src/raster/optimize_export_tables.h. The planner of output
paths tells two names apart by str.casefold(), and the dialog reads its
"Pyramid levels" box with int(), which takes the digits of every script.
Run this again when the Python app moves to a Python with a newer Unicode
(make_optimize_export_fixtures.py writes the answers the C++ is tested
against).

  kFoldRuns      code points whose casefold is one other code point and is
                 not their lower case, as runs (first, last, how far)
  kFoldFull      code points whose casefold is two or three code points
  kDecimalZeros  the zero of every run of ten decimal digits
"""
import sys
import unicodedata
from pathlib import Path

CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
OUT = CPP / "src" / "raster" / "optimize_export_tables.h"


def code_points():
    for cp in range(sys.maxunicode + 1):
        if not 0xD800 <= cp <= 0xDFFF:
            yield cp


def main():
    runs, full, zeros = [], [], []
    for cp in code_points():
        ch = chr(cp)
        fold = [ord(c) for c in ch.casefold()]
        if ch.casefold() != ch.lower():
            if len(fold) == 1:
                move = fold[0] - cp
                if runs and runs[-1][1] + 1 == cp and runs[-1][2] == move:
                    runs[-1][1] = cp
                else:
                    runs.append([cp, cp, move])
            else:
                full.append((cp, fold + [0] * (3 - len(fold))))
        if unicodedata.decimal(ch, None) == 0:
            assert all(unicodedata.decimal(chr(cp + i), None) == i
                       for i in range(10)), hex(cp)
            zeros.append(cp)
    # Nothing has a decimal value outside those runs of ten.
    covered = {zero + i for zero in zeros for i in range(10)}
    assert all((unicodedata.decimal(chr(cp), None) is not None)
               == (cp in covered) for cp in code_points())

    lines = [
        "#pragma once",
        "",
        "// Written by tests/oracle/make_optimize_export_tables.py from "
        "Python",
        f"// {sys.version_info.major}.{sys.version_info.minor} (Unicode "
        f"{unicodedata.unidata_version}). Not edited by hand.",
        "",
        "#include <cstdint>",
        "",
        "namespace geolabeller::raster::tables {",
        "",
        "// str.casefold() where it is not str.lower(): one code point to",
        "// one other, as runs.",
        "struct FoldRun {",
        "    char32_t first;",
        "    char32_t last;",
        "    std::int32_t move;",
        "};",
        "inline constexpr FoldRun kFoldRuns[] = {",
    ]
    lines += [f"    {{0x{a:04X}, 0x{b:04X}, {move}}}," for a, b, move in runs]
    lines += [
        "};",
        "",
        "// One code point to two or three (a zero ends a short one).",
        "struct FoldFull {",
        "    char32_t from;",
        "    char32_t to[3];",
        "};",
        "inline constexpr FoldFull kFoldFull[] = {",
    ]
    lines += [f"    {{0x{cp:04X}, {{0x{f[0]:04X}, 0x{f[1]:04X}, "
              f"0x{f[2]:04X}}}}}," for cp, f in full]
    lines += [
        "};",
        "",
        "// The zero of every run of ten decimal digits int() reads.",
        "inline constexpr char32_t kDecimalZeros[] = {",
    ]
    row = "   "
    for zero in zeros:
        item = f" 0x{zero:04X},"
        if len(row) + len(item) > 78:
            lines.append(row)
            row = "   "
        row += item
    lines += [row, "};", "", "}  // namespace geolabeller::raster::tables",
              ""]
    OUT.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"{len(runs)} runs, {len(full)} full folds, {len(zeros)} digit "
          f"runs -> {OUT}")


main()
