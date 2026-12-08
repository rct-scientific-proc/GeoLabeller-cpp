"""Expected results for the C++ coordinate reader, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_goto_location_fixtures.py

It writes tests/fixtures/goto_location/cases.json. The file is
committed, so a C++ test run needs no Python; run this again only when
app/goto_location.py changes what it reads.

What it writes:
  parse    typed texts - the spellings people use, the app's own test
           cases, generated mixtures and plain garbage - each with what
           _tokenise, _to_degrees and parse_lat_lon make of it
  format   positions with format_lat_lon's text

A number is written as JSON writes it (the shortest digits that read back
the same), or as "nan", "inf", "-inf".
"""
import json
import math
import os
import random
import sys
import tempfile
import unicodedata
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from app import goto_location as G                          # noqa: E402

OUT = CPP / "tests" / "fixtures" / "goto_location"
OUT.mkdir(parents=True, exist_ok=True)
rng = random.Random(20261207)


def number(value):
    if value != value:
        return "nan"
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    return value


# -- the texts ---------------------------------------------

DEGREE = chr(0xB0)
ORDINAL = chr(0xBA)
PRIME = chr(0x2032)
DOUBLE_PRIME = chr(0x2033)
CURLY = chr(0x2019)
CURLY_DOUBLE = chr(0x201D)
MINUSES = [chr(c) for c in (0x2010, 0x2011, 0x2012, 0x2013, 0x2014, 0x2015,
                            0x2212, 0xFE58, 0xFE63, 0xFF0D)]
SPACES = [" ", "  ", "\t", "\n", chr(0xA0), chr(0x2009), chr(0x3000), ""]
# Every character whose capital form holds one of A-Z without being one
# of a-z: the sharp s, the dotless i, the long s, the ligatures ...
CAPITALS = [chr(c) for c in range(0x80, 0x110000)
            if not 0xD800 <= c <= 0xDFFF
            and any("A" <= u <= "Z" for u in chr(c).upper())]
# The zero of every script's digits.
ZEROS = [c for c in range(0x110000)
         if unicodedata.category(chr(c)) == "Nd"
         and unicodedata.decimal(chr(c)) == 0]

HAND = [
    # The spellings the dialog's tooltip gives, and near relations.
    "40.7536, -73.9832", "40.7536N 73.9832W", "40 45 12.9 N, 73 58 59.5 W",
    "40.7536 -73.9832", "40.7536,-73.9832", "  40.7536 ,  -73.9832  ",
    "N40 W73", "N40.5 W73.25", "40N 73W", "40n 73w", "W73.98, N40.75",
    "73.98W 40.75N", "E 12.5 N 41.9", "S33.8688 E151.2093",
    "40 45 12 73 58 59", "40 45 73 58", "40 45 12 N 73 58 59 W",
    f"40{DEGREE}45{PRIME}12.9{DOUBLE_PRIME}N 73{DEGREE}58{PRIME}59.5"
    f"{DOUBLE_PRIME}W",
    f"40{DEGREE} 45' 12.9\" N, 73{DEGREE} 58' 59.5\" W",
    f"40{ORDINAL}45{CURLY}12{CURLY_DOUBLE} N 73{ORDINAL}58{CURLY}59"
    f"{CURLY_DOUBLE} W",
    "Lat: 51.5, Lon: -0.12", "lat 51.5 lon -0.12", "Lon 10, Lat 45",
    "Latitude 51.5 Longitude -0.12", "LONG -0.12 LAT 51.5",
    "latitude: 51.5; longitude: -0.12", "Lat 51 30 0 Lon 0 7 39",
    "North 40 West 73", "40 north, 73 west", "south 33.87 east 151.21",
    "40.5 North 73.25 West", "NORTH40 WEST73",
    # Signs.
    "-0 7 39, 51 30 0", "-0.0 -0.0", "0 0", "+40.5 +73.25", "-40.5 -73.25",
    "40.5 - 73.25", "--40 73", "+-40 73", "-+40 73", "40 -", "- 40 73",
    "40 73-", "4-0 73", "40-73", "-.5 .5", "+.5 -.5", "-. 5",
    # Decimal points.
    ".98 .5", "0.98 .5", "40. 73.", "40.. 73", "1.2.3 4", "1.2.3.4",
    ". 5", "40 .", "..5 1", "5. .5", "1.5.6 7.8.9",
    # Counts that do not come to two coordinates.
    "", " ", "\t\n", "40", "40.5", "40 50 60", "1 2 3 4 5", "1 2 3 4 5 6",
    "1 2 3 4 5 6 7", "1 2 3 4 5 6 7 8", "1,2,3", "1,,2", ",1,2", "1,2,",
    ",", ",,", "1,", ",1", "1 2,3 4", "1 2 3,4", "1,2 3 4", "1 2 3 4,5",
    "1 2 3 4 , 5 6 7 8", "N", "N S", "N,E", "N 40", "40 N", "N 40 E",
    # Letters that disagree, repeat or stand in odd places.
    "40N 75N", "40E 75W", "40S 75S", "N40 N75", "Lat 40 Lat 75",
    "Lon 40 Lon 75", "Lat 40 N 75", "N 40 Lat 75", "Lat 40 E 75",
    "N40 E75 S10", "40N 75W 10", "40 N 75 W 10 S", "N N 40 E 75",
    "40 N N 75 E", "NE 40 75", "40 NE 75", "N40E75", "40N75W", "N40,E75",
    "40N,75W", "N 40 30 E 75 15", "40 30 N 75 15 W", "N 40 30 15.5 W 75 "
    "15 30.25", "40 N 30 75 W", "N 1 2 3 4 E 5", "Lat N 40 Lon W 75",
    "Lat 40 N Lon 75 W", "Lat 40 Lon", "Lat Lon 40 75", "Lat , Lon",
    "W 40 Lat 75", "LatLon 40 75", "Lat40 Lon75", "40Lat 75Lon",
    "Lat40Lon75", "lat=40 lon=75", "lat:40,lon:75", "LAT -40 LONG +75",
    # Words that only look like the words.
    "Lon: -0.12, Lat: 51.5", "LONDON 51.5 -0.12", "NORTHERN 40 WESTERN 73",
    "40 EASTING 73", "NEWS 40 73", "SW 40 73", "S W 40 73", "WEST40 EAST73",
    "LATITUDES 40 LONGITUDES 73", "LATI 40 LONGI 73", "LA 40 LO 73",
    "40 e 73", "1e5 2", "1E5 2E3", "40x73", "40 by 73", "40 and 73",
    "north40south50", "40NORTH 73WEST", "40 n. 73 w.", "N. 40 W. 73",
    "lon lat", "Longitude -73.98 Latitude 40.75",
    # The range a position must fall in.
    "90 180", "-90 -180", "90.0000001 0", "0 180.0000001", "-90.1 0",
    "0 -180.1", "91 0", "0 181", "89.99999999 179.99999999", "100 50",
    "50 100", "E100 N50", "N50 E100", "100N 50E", "50E 100N", "180 90",
    "0 0", "85.05112878 0", "90 60 0 0", "40 60 73 60", "40 61 73 0",
    "40 -30 73 0", "40 30 -5 73 0 0", "-40 30 15 -73 15 30",
    "40 30 15 S 73 15 30 W", "-40 30 15 S 73 15 30 E", "S -40 W -73",
    # Numbers float() reads in its own way.
    "9" * 400 + " 1", "1 " + "9" * 400, "0." + "0" * 400 + "1 2",
    "0" * 50 + "40.5 " + "0" * 50 + "73.25", "40.5" + "0" * 400 + " 73",
    "4" + "0" * 20 + " 73", "1" + "0" * 308 + " 1", "1" + "0" * 309 + " 1",
    "40 30 " + "9" * 400 + " 73 0 0",
    # Other punctuation between the numbers.
    "40.5;73.25", "40.5/73.25", "40.5|73.25", "(40.5, 73.25)",
    "[40.5 73.25]", "{40.5,73.25}", "40.5:73.25", "40:30:15 73:15:30",
    "40d30m15s 73d15m30s", "40.5\n73.25", "40.5\r\n-73.25", "40.5\t-73.25",
    "40,5 73,25", "40,5, 73,25", "1.000,5 2", "40_5 73_25", "4_0 7_3",
    "geo:40.5,-73.25", "https://maps.example/?q=40.5,-73.25",
    "POINT(-73.25 40.5)", "40.5N, 73.25W (approx)", "abc", "hello world",
    "N/A", "none", "null", "-", "+", ".", "..", "NaN NaN", "inf inf",
    "nan, nan", "Infinity -Infinity", "0x10 0x20", "1e 2e", "#40 #73",
    "40% 73%", "40 73 !", "?", "'\"", f"{DEGREE}{PRIME}{DOUBLE_PRIME}",
    f"40{DEGREE}N", f"{DEGREE}40 {DEGREE}73",
]

# The minus a text editor puts for a hyphen, on either number.
for mark in MINUSES:
    HAND += [f"40.5 {mark}73.25", f"{mark}40.5, {mark}73.25",
             f"{mark}0 7 39 51 30 0", f"40{mark}73", f"N40 {mark}73"]
# The capitals: each beside a number, between two, and inside a word.
for letter in CAPITALS:
    HAND += [f"40{letter} 73", f"{letter}40 73", f"40 {letter} 73 W",
             f"40 {letter}{letter} 73", f"N{letter} 40 73",
             f"40 la{letter} 73", f"{letter}outh 40 east 73"]
# Every script's digits: once as a pair of plain decimals, once mixed
# with ASCII and marks.
for zero in ZEROS:
    d = [chr(zero + k) for k in range(10)]
    HAND += [f"{d[4]}{d[0]}.{d[7]}{d[5]}, -{d[7]}{d[3]}.{d[9]}{d[8]}",
             f"{d[1]}{d[2]} {d[3]}{d[4]} {d[5]}{d[6]}.{d[7]} N "
             f"{d[8]}9 {d[0]}1 2{d[9]} W"]
# White space of other scripts, where a space would stand.
for space in SPACES:
    HAND += [f"40.5{space},{space}-73.25", f"N{space}40{space}W{space}73",
             f"{space}40{space}30{space}73{space}15{space}"]


def typed_number():
    """A number the way people type one."""
    kind = rng.randrange(10)
    whole = str(rng.choice([0, 1, 7, 40, 73, 89, 90, 91, 120, 179, 180,
                            181, 359, rng.randrange(0, 200)]))
    fraction = "".join(rng.choice("0123456789")
                       for _ in range(rng.randrange(1, 9)))
    sign = rng.choice(["", "", "", "-", "-", "+"] + MINUSES[:2])
    if kind < 4:
        text = whole
    elif kind < 8:
        text = f"{whole}.{fraction}"
    elif kind == 8:
        text = f".{fraction}"
    else:
        text = f"{whole}."
    return sign + text


WORDS = ["N", "S", "E", "W", "n", "s", "e", "w", "North", "south", "EAST",
         "West", "Lat", "lon", "LATITUDE", "Long", "longitude", "Lon:",
         "lat=", "NE", "X", "deg", "", "", "", ""]
JOINS = [" ", " ", " ", ", ", ",", "  ", "\t", "; ", DEGREE, DEGREE + " ",
         "' ", '" ', PRIME, "", "/", chr(0xA0)]


def mixture():
    """Numbers, words and separators in no particular order."""
    parts = []
    for _ in range(rng.randrange(1, 9)):
        roll = rng.random()
        if roll < 0.6:
            parts.append(typed_number())
        elif roll < 0.9:
            parts.append(rng.choice(WORDS))
        else:
            parts.append(rng.choice([",", ",", ";", "(", ")", "abc", "?"]))
        parts.append(rng.choice(JOINS))
    return "".join(parts)


def well_formed():
    """A position spelled one of the usual ways, with noise in the spaces."""
    lat = rng.uniform(-95.0, 95.0)
    lon = rng.uniform(-190.0, 190.0)
    style = rng.randrange(6)
    gap = rng.choice([" ", ", ", ",", "  ", " , ", "\t"])
    if style == 0:
        return f"{lat:.{rng.randrange(0, 9)}f}{gap}{lon:.{rng.randrange(0, 9)}f}"
    ns, ew = ("S" if lat < 0 else "N"), ("W" if lon < 0 else "E")
    if style == 1:
        return f"{abs(lat):.5f}{ns}{gap}{abs(lon):.5f}{ew}"
    if style == 2:
        return f"{ew}{abs(lon):.4f}{gap}{ns}{abs(lat):.4f}"

    def dms(value):
        value = abs(value)
        degrees = int(value)
        minutes = int((value - degrees) * 60)
        seconds = (value - degrees - minutes / 60) * 3600
        return degrees, minutes, seconds
    a, b = dms(lat), dms(lon)
    if style == 3:
        return (f"{a[0]} {a[1]} {a[2]:.2f} {ns}{gap}"
                f"{b[0]} {b[1]} {b[2]:.2f} {ew}")
    if style == 4:
        return (f"{a[0]}{DEGREE}{a[1]}{PRIME}{a[2]:.1f}{DOUBLE_PRIME}{ns} "
                f"{b[0]}{DEGREE}{b[1]}{PRIME}{b[2]:.1f}{DOUBLE_PRIME}{ew}")
    return f"Lat {lat:.6f}{gap}Lon {lon:.6f}"


def near_zero():
    """Minutes and seconds with no degrees to swamp them: every bit of the
    sum is theirs, so a division done another way (seconds over 60 twice
    instead of over 3600) shows."""
    def part():
        return f"{rng.uniform(0, 60):.{rng.randrange(1, 12)}f}"
    style = rng.randrange(4)
    if style == 0:
        return f"0 0 {part()} N, 0 0 {part()} W"
    if style == 1:
        return f"0 {part()} S 0 {part()} E"
    if style == 2:
        return f"-0 {part()} {part()}, 0 {part()} {part()}"
    return f"0 0 {part()}, -0 0 {part()}"


texts = list(HAND)
texts += [well_formed() for _ in range(300)]
texts += [mixture() for _ in range(700)]
texts += [near_zero() for _ in range(200)]
seen = set()
parse = []
for text in texts:
    if text in seen:
        continue
    seen.add(text)
    groups = G._tokenise(text)
    degrees = None
    if groups is not None:
        degrees = []
        for group in groups:
            value = G._to_degrees(group)
            degrees.append(None if value is None
                           else [number(value[0]), value[1]])
    result = G.parse_lat_lon(text)
    parse.append({
        "text": text,
        "groups": groups,
        "degrees": degrees,
        "result": None if result is None else [number(result[0]),
                                               number(result[1])],
    })

# -- format_lat_lon ---------------------------------------------

places = [(40.7536, -73.9832), (0.0, 0.0), (-0.0, -0.0), (-33.8688, 151.2093),
          (90.0, 180.0), (-90.0, -180.0), (0.0000005, 0.0000015),
          (0.0000025, -0.0000035), (1.0000005, 2.0000015), (0.1234565, 0.1),
          (12.3456785, -98.7654325), (0.4999995, 0.9999995),
          (89.9999995, 179.9999995), (-0.0000001, 0.0000001),
          (1e-7, -1e-7), (5e-7, -5e-7), (1e10, -1e10), (1e22, 1e300),
          (float("nan"), 1.0), (1.0, float("nan")), (float("inf"), 0.0),
          (0.0, float("-inf")), (-float("nan"), -float("nan"))]
places += [(rng.uniform(-90, 90), rng.uniform(-180, 180)) for _ in range(60)]
places += [(round(rng.uniform(-90, 90), 7), round(rng.uniform(-180, 180), 7))
           for _ in range(60)]
formatted = [{"lat": number(lat), "lon": number(lon),
              "text": G.format_lat_lon(lat, lon)} for lat, lon in places]

(OUT / "cases.json").write_text(
    json.dumps({"max_latitude": G.MAX_LATITUDE, "parse": parse,
                "format": formatted}, ensure_ascii=False, indent=0),
    encoding="utf-8", newline="\n")
read = sum(1 for case in parse if case["result"] is not None)
print(f"goto_location: {len(parse)} texts ({read} read as a position), "
      f"{len(formatted)} formatted")
