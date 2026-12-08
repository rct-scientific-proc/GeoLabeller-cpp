"""Expected results for core/python_text, written by Python itself.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_python_text_fixtures.py

It writes tests/fixtures/python_text/cases.json. The file is
committed, so a C++ test run needs no Python; run this again only when
the Python the app ships with changes.

What it writes:
  spaces    every character str.isspace() is true for
  digits    the zero of every run of decimal digits
  strip     texts with str.strip() of each
  casefold  texts with str.casefold() of each - between them every
            character casefold changes
  float     texts with float() of each: the number as its 64 bits in
            hexadecimal, or null where float() raises ValueError
  repr      numbers (as their bits) with repr() of each
  fixed     numbers with a count of places and f"{number:.{places}f}"
  values    JSON values with str() and bool() of each
"""
import json
import math
import random
import struct
import sys
import unicodedata
from pathlib import Path

CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
OUT = CPP / "tests" / "fixtures" / "python_text"
OUT.mkdir(parents=True, exist_ok=True)
rng = random.Random(20261207)


def bits(value: float) -> str:
    return struct.pack(">d", value).hex()


def characters():
    for point in range(0x110000):
        if not 0xD800 <= point <= 0xDFFF:
            yield point


# -- characters ---------------------------------------------

spaces = [point for point in characters() if chr(point).isspace()]
digit_zeros = [point for point in characters()
               if unicodedata.category(chr(point)) == "Nd"
               and unicodedata.decimal(chr(point)) == 0]

# -- strip ---------------------------------------------

PADDING = [chr(point) for point in spaces]
STRIP = ["", " ", "a", " a ", "\ta\n", "a b", "  a  b  ", chr(0xA0) + "a",
         "a" + chr(0x3000), chr(0x2003) + chr(0x85) + "Pier" + chr(0x2028),
         chr(0x1C) + "x" + chr(0x1F), chr(0x200B) + "zero width stays",
         chr(0xFEFF) + "so does a byte order mark", "\x00 nul \x00",
         "é", " é ", "船", chr(0x3000) + "船" + chr(0x3000),
         "".join(PADDING), "".join(PADDING) + "x" + "".join(PADDING),
         "x" + "".join(PADDING) + "y"]
for _ in range(200):
    parts = rng.choices(PADDING + list("ab é船") + [chr(0x200B), chr(0x1F6A2)],
                        k=rng.randrange(0, 9))
    STRIP.append("".join(parts))
strip = [{"text": text, "stripped": text.strip()} for text in STRIP]

# -- casefold ---------------------------------------------

changing = [chr(point) for point in characters()
            if chr(point).casefold() != chr(point)]
CASEFOLD = ["", "Pier", "PIER 7", "Straße", "STRASSE", "ǅ", "İstanbul",
            "ΌΣΟΣ", "ß", "ẞ", "ﬃ", "Ångström", "船", "Zoë", "I", "ı",
            "ΐ", "և", "ᾈ", "ﬓ", chr(0x1E9E), chr(0x10400), chr(0x1E921)]
for start in range(0, len(changing), 60):
    CASEFOLD.append("".join(changing[start:start + 60]))
for _ in range(100):
    CASEFOLD.append("".join(rng.choices(changing + list("abc XYZ 12"),
                                        k=rng.randrange(1, 12))))
casefold = [{"text": text, "folded": text.casefold()} for text in CASEFOLD]

# -- float() ---------------------------------------------

FLOAT = [
    "", " ", ".", "e5", "+", "-", "0", "-0", "+0", "0.0", "-0.0", "1", "1.",
    ".5", "5.", "1.e5", ".e5", "1e5", "1E5", "1e+5", "1e-5", "1e+", "1e-",
    "1e", "1 e5", "- 1", "1,5", "1f", "1d0", "0x10", "0x1p3", "1_0",
    "1_0.0_1e1_0", "._5", "1_.5", "1._5", "1e_5", "1_e5", "_1", "1_", "1__0",
    "1e1_", "1e+_1", " +1.5 ", "+-1", "++1", "--1", "\t1.5\n", "\n", "1\n2",
    "inf", "INF", "Inf", "+inf", "-inf", "infinity", "INFINITY", "-Infinity",
    "infinit", "infinityx", "in f", "nan", "NaN", "NAN", "+nan", "-nan",
    "nan(123)", "nanx", " nan ", " inf ", "i", "n", "1e400", "-1e400",
    "1e-400", "-1e-400", "1e99999999999999999999", "1e-99999999999999999999",
    "0e99999999999999999999", "0.0e-99999999999999999999",
    "9007199254740993", "9007199254740992", "9007199254740991",
    "9007199254740995", "1e23", "8.5e-324", "4.9e-324", "5e-324", "3e-324",
    "2.4703282292062327e-324", "2.4703282292062328e-324",
    "2.47032822920623272e-324", "2.2250738585072014e-308",
    "2.2250738585072011e-308", "2.225073858507201e-308",
    "1.7976931348623157e308", "1.7976931348623158e308",
    "1.7976931348623159e308", "1.797693134862315807e308",
    "179769313486231580793728971405303415079934132710037826936173778980444"
    "968292764750946649017977587207096330286416692887910946555547851940402"
    "630657488671505820681908902000708383676273854845817711531764475730270"
    "069855571366959622842914819860834936475292719074168444365510704342711"
    "559699508093042880177904174497791.9999999999999999999999999999999999",
    "0." + "0" * 400 + "1", "0" * 400 + "1", "1" + "0" * 400,
    "1" + "0" * 308, "1" + "0" * 309, "0." + "0" * 323 + "5",
    "0." + "0" * 323 + "2", "0." + "0" * 323 + "3", "123456789" * 90,
    "0." + "123456789" * 90, "1e0", "1e00000000000000000001",
    "1e+00000000000000000001", "000001.50000", "1.5e0000", "0e0", "-0e0",
    "0.1", "0.2", "0.3", "0.30000000000000004", "1.0000000000000002",
    "1.00000000000000011102230246251565404236316680908203125",
    "1.00000000000000011102230246251565404236316680908203126",
    "1.00000000000000011102230246251565404236316680908203124",
    "１２３.４５", "＋1", "１e２", "٤٥", "৪৫.৫", "1२3", "²", "½", "①",
    "1.5" + chr(0x2003), chr(0x1C) + "1.5", chr(0xA0) + "1.5" + chr(0xA0),
    chr(0x3000) + "1", "1" + chr(0x3000) + "2", "1" + chr(0x200B),
    "1\x005", "\x001", "1\x00", "é", "1é", "−1", "1.5e" + chr(0x0661),
    "1" + chr(0x066B) + "5", "1 ", " 1", "1  ", "1\v", "1\f", "1\r",
    "1e308", "1e309", "-1e309", "12345678901234567890123", "0.1e1",
    "40.5", "-73.25", "179.9999", "-17.0005", "90", "-180",
]
ALPHABET = list("0123456789.eE+-_ ") + ["٣", "７", "inf", "nan", "\t"]
for _ in range(1500):
    FLOAT.append("".join(rng.choices(ALPHABET, k=rng.randrange(1, 12))))
for _ in range(1500):
    digits = "".join(rng.choices("0123456789", k=rng.randrange(1, 40)))
    point = rng.randrange(0, len(digits) + 1)
    text = digits[:point] + "." + digits[point:]
    if rng.random() < 0.6:
        text += f"e{rng.randrange(-340, 320)}"
    FLOAT.append(rng.choice(["", "-", "+"]) + text)
for _ in range(700):
    # A number, and the texts either side of the halfway point above it.
    value = struct.unpack(">d", struct.pack(">Q", rng.getrandbits(64)))[0]
    if not math.isfinite(value):
        continue
    FLOAT.append(repr(value))
    FLOAT.append(f"{value:.30e}")
    FLOAT.append(f"{value:.17g}")

floats = []
seen = set()
for text in FLOAT:
    if text in seen:
        continue
    seen.add(text)
    try:
        value = bits(float(text))
    except ValueError:
        value = None
    floats.append({"text": text, "bits": value})

# -- repr() and fixed places ---------------------------------------------

NUMBERS = [0.0, -0.0, 1.0, -1.0, 1.5, 0.1, 0.2, 0.30000000000000004, 1e15,
           1e16, 9999999999999998.0, 1e17, 123456789012345680.0, 1e22, 1e23,
           1e100, 1.7976931348623157e308, 5e-324, 2.2250738585072014e-308,
           0.001, 0.0001, 0.00012, 0.00001, 0.000015, 1e-7, 1e-10, 1e-300,
           100.0, 1000000.0, 123456.789, 40.7536, -73.9832, 2.5, 1e5, 1.0e21,
           float("inf"), float("-inf"), float("nan"), 12345678.9, 0.5,
           4.35, 2.675, 1.005, 8.0, 41.5, 135.25, 1 / 3, 2 / 3, 1e16 + 2,
           999999999999999.9, 9999999999999999.0, 0.1 + 0.2, 5e-5, 9.5e-5]
NUMBERS += [10.0 ** k for k in range(-20, 30)]
NUMBERS += [-(10.0 ** k) * 1.5 for k in range(-20, 30)]
for _ in range(1200):
    value = struct.unpack(">d", struct.pack(">Q", rng.getrandbits(64)))[0]
    NUMBERS.append(value)
for _ in range(500):
    NUMBERS.append(round(rng.uniform(-1000, 1000), rng.randrange(0, 12)))
reprs = [{"bits": bits(value), "repr": repr(value)} for value in NUMBERS]

FIXED = [(0.125, 2), (0.375, 2), (2.675, 2), (1.005, 2), (-0.004, 2),
         (-0.0, 2), (0.0, 0), (0.5, 0), (1.5, 0), (2.5, 0), (-0.5, 0),
         (1e22, 2), (1e22, 8), (1.7976931348623157e308, 2), (5e-324, 8),
         (5e-324, 330), (0.1, 20), (0.1, 55), (1 / 3, 17), (12.000000005, 8),
         (0.000000005, 8), (-0.000000005, 8), (89.999999995, 8),
         (359.95, 1), (0.25, 1), (0.35, 1), (0.45, 1), (0.05, 1),
         (float("inf"), 2), (float("-inf"), 8), (float("nan"), 2),
         (-float("nan"), 6), (123456789.123456789, 6), (40.7536, 8),
         (-73.9832, 8), (179.9999, 8), (1e-9, 8), (-1e-9, 8), (999.9995, 3),
         (0.9999999999, 8), (9.999999995, 8), (99999999.99999999, 6)]
for _ in range(800):
    value = rng.choice([
        rng.uniform(-180, 180), rng.uniform(-1e6, 1e6),
        round(rng.uniform(-100, 100), rng.randrange(0, 10)),
        rng.randrange(-10 ** 9, 10 ** 9) / 2 ** rng.randrange(1, 12)])
    FIXED.append((value, rng.choice([0, 1, 2, 6, 8])))
fixed = [{"bits": bits(value), "places": places,
          "text": f"{value:.{places}f}"} for value, places in FIXED]

# -- str() and bool() of what JSON holds --------------------------------------

VALUES = [
    None, True, False, 0, 1, -1, 5, 2 ** 53, -(2 ** 63), 2 ** 63 - 1, 0.0,
    -0.0, 2.5, 1e16, 1e-5, 123456789012345680.0, 0.1, 1.0, -1.5, 1e100,
    "", " ", "Pier", "it's", 'say "hi"', "both ' and \"", "back\\slash",
    "tab\tnew\nline\rreturn", "bell" + chr(7) + chr(0) + chr(0x1F) + chr(0x7F),
    "é船" + chr(0x1F6A2), "next line" + chr(0x85) + " no-break" + chr(0xA0)
    + " soft" + chr(0xAD), "zero width" + chr(0x200B) + " private"
    + chr(0xE000) + " not a character" + chr(0xFFFF) + " tag"
    + chr(0xE0001) + " unassigned" + chr(0x378) + chr(0x10FFFF),
    "line separator" + chr(0x2028) + " ideographic space" + chr(0x3000),
    [], {}, [None], [0], [""], [[]], [{}], {"a": None}, {"": 0},
    [1, "a", None, True, False, 2.5, {"k": "v"}, [1, [2, [3]]]],
    {"a": [1], "b": {"c": "d"}, "it's": 'say "hi"', "both ' \"": 1.0},
    ["it's", 'say "hi"', "both ' and \"", "back\\slash", "tab\t", "\n",
     "bell" + chr(7), "é", chr(0x85), chr(0xA0), chr(0xAD), chr(0x200B),
     chr(0xE000), chr(0xFFFF), chr(0xE0001), chr(0x378), chr(0x10FFFF),
     chr(0x2028), chr(0x3000), chr(0x7F), chr(0x80), chr(0xFF), chr(0x100),
     chr(0x1F6A2), " ", ""],
    [0.0, -0.0, 1e16, 1e-5, 5, -5, 1.0, 2 ** 53, 1e22, 1e-7, 0.1],
    {"name": "Pier", "lat": 40.5, "lon": -73.25, "id": 1},
    # Each character below the space, and the three with a letter of
    # their own, inside a list and as a key: only there is a text quoted.
    [chr(point) for point in range(0x20)], ["\r", "\t", "\n", "a\rb\tc\nd"],
    {"\r": "\t", "\n": "\r"},
]
for _ in range(60):
    pool = [chr(point) for point in rng.sample(range(0x80, 0x3000), 12)]
    pool += [chr(rng.randrange(0x10000, 0x110000)) for _ in range(4)]
    VALUES.append(["".join(rng.choices(pool + list("ab'\"\\ "), k=8))])
values = [{"value": value, "str": str(value), "truthy": bool(value)}
          for value in VALUES]

(OUT / "cases.json").write_text(
    json.dumps({"python": sys.version.split()[0],
                "unicode": unicodedata.unidata_version,
                "spaces": spaces, "digit_zeros": digit_zeros, "strip": strip,
                "casefold": casefold, "float": floats, "repr": reprs,
                "fixed": fixed, "values": values},
               ensure_ascii=True, indent=0),
    encoding="utf-8", newline="\n")
print(f"python_text: {len(spaces)} spaces, {len(digit_zeros)} digit runs, "
      f"{len(strip)} strips, {len(casefold)} folds, {len(floats)} floats "
      f"({sum(1 for f in floats if f['bits'] is None)} refused), "
      f"{len(reprs)} reprs, {len(fixed)} fixed, {len(values)} values")
