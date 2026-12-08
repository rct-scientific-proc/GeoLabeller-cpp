"""Expected results for the C++ orientation maths, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_orientation_math_fixtures.py

It writes tests/fixtures/orientation_math/cases.json. The file is
committed, so a C++ test run needs no Python; run this again only when
app/orientation_math.py changes.

What it writes:
  images       the georeferencing each case names: north-up UTM, rotated,
               degrees, feet, a grid with no EPSG code, a file written
               past 180 degrees, a site grid with no way to the ground,
               and none at all
  has_ground   crs_has_ground of each image's CRS
  principal    drawn vectors with principal_angle_rad
  lines        drawn vectors on each image with true_heading_deg and
               ground_length_m ("raises": Python raised, as it does for a
               CRS with no way to the ground)
  angles       headings at places on each image with
               pixel_angle_from_heading, twice: "python" as the function
               gives it, and "by_image" with both ends of the walk placed
               by ImageData.latlon_to_pixel, as the C++ port places them.
               The two differ only where the ten-metre walk crosses the
               180th meridian on a file written past it: there the
               function's own answer is half a turn out.

A number is written as JSON writes it, or as "nan", "inf", "-inf".
"""
import json
import math
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402

from app import labels as L                                 # noqa: E402
from app import orientation_math as O                       # noqa: E402

OUT = CPP / "tests" / "fixtures" / "orientation_math"
OUT.mkdir(parents=True, exist_ok=True)
rng = random.Random(20261207)


def number(value):
    if value is None:
        return None
    if value != value:
        return "nan"
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    return value


# -- the images ---------------------------------------------

NORTH_UP = Affine(1.0, 0, 500000, 0, -1.0, 4649776)
LOCAL_GRID = CRS.from_proj4(
    "+proj=tmerc +lat_0=41 +lon_0=-74 +k=0.9999 +x_0=1000 +y_0=2000 "
    "+ellps=GRS80 +units=m +no_defs")
SITE_GRID = CRS.from_wkt(
    'LOCAL_CS["site grid",UNIT["metre",1],AXIS["Easting",EAST],'
    'AXIS["Northing",NORTH]]')


def image(name, width, height, affine=None, crs=None):
    entry = L.ImageData(path=f"D:/fixtures/{name}.tif", name=name, group="")
    entry.original_width, entry.original_height = width, height
    if affine is not None and crs is not None:
        entry.set_affine(affine, crs)
    elif affine is not None:
        entry.affine_coeffs = list(affine)[:6]
    return entry


IMAGES = [
    image("utm north up", 1000, 1000, NORTH_UP, CRS.from_epsg(32618)),
    image("utm rotated", 1000, 1000, NORTH_UP * Affine.rotation(30),
          CRS.from_epsg(32618)),
    image("utm fine", 4096, 3072,
          Affine(0.31, 0.0, 583000.5, 0.0, -0.31, 4507000.25),
          CRS.from_epsg(32618)),
    image("degrees", 300, 200, Affine(0.0001, 0.0, 12.4, 0.0, -0.0001, 41.8),
          CRS.from_epsg(4326)),
    image("feet", 400, 300, Affine(0.5, 0.0, 980000.0, 0.0, -0.5, 200000.0),
          CRS.from_epsg(2263)),
    image("no code", 1000, 1000, Affine(0.5, 0.0, 800.0, 0.0, -0.5, 2600.0),
          LOCAL_GRID),
    image("web mercator", 512, 512,
          Affine(2.0, 0.0, -8238000.0, 0.0, -2.0, 4970000.0),
          CRS.from_epsg(3857)),
    image("polar", 800, 800,
          Affine(25.0, 0.0, -300000.0, 0.0, -25.0, -1200000.0),
          CRS.from_epsg(3413)),
    image("sheared", 640, 480, Affine(0.4, 0.3, 431200.0, 0.3, -0.4,
                                      4582100.0), CRS.from_epsg(32633)),
    image("south up", 500, 500, Affine(-1.5, 0.0, 600750.0, 0.0, 1.5,
                                       7500000.0), CRS.from_epsg(32756)),
    image("past 180", 200, 100, Affine(0.0001, 0.0, 179.99, 0.0, -0.0001,
                                       -17.0), CRS.from_epsg(4326)),
    image("before -180", 200, 100, Affine(0.0001, 0.0, -180.01, 0.0, -0.0001,
                                          65.0), CRS.from_epsg(4326)),
    image("site grid", 100, 100, Affine(1.0, 0.0, 0.0, 0.0, -1.0, 100.0),
          SITE_GRID),
    image("transform alone", 100, 100, Affine(1.0, 0.0, 0.0, 0.0, -1.0, 100.0)),
    image("plain picture", 800, 600),
    # test_orientation_math.py (2.11.7): images running up to the 180th
    # meridian in a CRS whose x wraps there and that is not written past
    # it, so nothing but the walk itself can tell which side a place is on.
    # Last, so the cases above keep their random numbers.
    image("degrees to 180", 500, 100, Affine(0.00001, 0.0, 179.995, 0.0,
                                             -0.00001, 10.0),
          CRS.from_epsg(4326)),
    image("web mercator at 180", 600, 100,
          Affine(1.0, 0.0, 20036900.0, 0.0, -1.0, 1120000.0),
          CRS.from_epsg(3857)),
]
AT_180 = ("degrees to 180", "web mercator at 180")
by_name = {entry.name: entry for entry in IMAGES}

images = [{"name": entry.name, "width": entry.original_width,
           "height": entry.original_height, "affine": entry.affine_coeffs,
           "crs_epsg": entry.crs_epsg, "crs_wkt": entry.crs_wkt or ""}
          for entry in IMAGES]
has_ground = [{"image": entry.name, "value": O.crs_has_ground(entry.get_crs())}
              for entry in IMAGES]

# -- principal_angle_rad ---------------------------------------------

vectors = [
    (100, 10, 10, 100), (0, 0, 10, 0), (0, 10, 0, 0), (0, 0, 0, 10),
    (10, 0, 0, 0), (5, 0, 0, 0), (5.0, -0.0, 0.0, 0.0), (7, 7, 7, 7),
    (0.0, 0.0, -0.0, -0.0), (0.0, 0.0, -1.0, -0.0), (0.0, -0.0, -1.0, 0.0),
    (0.0, 0.0, -1.0, 1e-300), (0.0, 0.0, -1.0, -1e-300),
    (0.0, 0.0, 1e-300, 1e-300), (1e300, 1e300, -1e300, -1e300),
    (0.5, 0.5, 0.5, 0.5000000000000001), (1e-320, 0.0, 0.0, 0.0),
    (3.0, 4.0, 3.0, 4.0), (1e16, 0.0, 1e16 + 2, 1.0),
]
for degrees in range(0, 360, 5):
    angle = math.radians(degrees)
    vectors.append((0, 0, math.cos(angle), -math.sin(angle)))
for _ in range(150):
    vectors.append(tuple(rng.uniform(-5000, 5000) for _ in range(4)))
# As floats, the way a position reaches the function from the canvas and
# from a label: with whole numbers Python has no negative zero, and a
# drag straight to the right would be 0.0 where a float one is -0.0.
vectors = [tuple(float(v) for v in vector) for vector in vectors]
principal = [{"line": list(vector),
              "angle": number(O.principal_angle_rad(*vector))}
             for vector in vectors]

# -- true_heading_deg and ground_length_m ---------------------------------


def drawn_lines(entry):
    w, h = entry.original_width, entry.original_height
    lines = [(50, 100, 50, 0), (0, 50, 100, 50), (100, 0, 0, 100),
             (0, 0, w, h), (w, h, 0, 0), (w / 2, h / 2, w / 2, h / 2),
             (10.0, 10.0, 10.0, 10.0), (0, 0, 0, 1), (0, 0, 1, 0),
             (0, 1, 0, 0), (1, 0, 0, 0), (10, 10, 10 + 1e-9, 10),
             (10, 10, 10, 10 + 1e-7), (10.5, 20.25, 10.5 + 1e-12, 20.25),
             (-500, -500, w + 500, h + 500), (0, 0, 0, h), (0, h, 0, 0)]
    for _ in range(25):
        lines.append((rng.uniform(0, w), rng.uniform(0, h),
                      rng.uniform(0, w), rng.uniform(0, h)))
    for _ in range(8):
        c, r = rng.uniform(0, w), rng.uniform(0, h)
        lines.append((c, r, c + rng.uniform(-3, 3), r + rng.uniform(-3, 3)))
    return lines


lines = []
for entry in IMAGES:
    if entry.name in AT_180:
        continue        # for headings only; the lines' random numbers kept
    affine, crs = entry.get_affine(), entry.get_crs()
    for line in drawn_lines(entry):
        line = tuple(float(v) for v in line)
        case = {"image": entry.name, "line": list(line)}
        try:
            case["heading"] = number(O.true_heading_deg(*line, affine, crs))
            case["length"] = number(O.ground_length_m(*line, affine, crs))
        except Exception:      # noqa: BLE001 - pyproj: no way to the ground
            case["raises"] = True
        lines.append(case)

# -- pixel_angle_from_heading ---------------------------------------------

HEADINGS = [0.0, 90.0, 180.0, 270.0, 360.0, 45.0, 135.25, 225.5, 315.75,
            -90.0, 450.0, 1e-9, 359.999999999]


def by_image(entry, heading, lat, lon):
    """The same walk with both ends placed by the image itself."""
    lon2, lat2, _back = L.GEOD.fwd(lon, lat, heading, 10.0)
    start = entry.latlon_to_pixel(lat, lon)
    end = entry.latlon_to_pixel(lat2, lon2)
    if start is None or end is None:
        return None
    return O.principal_angle_rad(*start, *end)


angles = []
for entry in IMAGES:
    affine, crs = entry.get_affine(), entry.get_crs()
    w, h = entry.original_width, entry.original_height
    spots = [(w / 2, h / 2), (0, 0), (w, h), (w * 0.25, h * 0.75)]
    spots += [(rng.uniform(0, w), rng.uniform(0, h)) for _ in range(4)]
    places = []
    for spot in spots:
        place = entry.pixel_to_latlon(*spot)
        places.append(place if place is not None else (41.0, -74.0))
    if entry.name in ("past 180", "before -180"):
        # Within the ten metres of the 180th meridian, either side.
        places += [(places[0][0], 179.99999), (places[0][0], -179.99999),
                   (places[0][0], 180.0), (places[0][0], -180.0)]
    if entry.name in AT_180:
        # The Python test's places: a few metres either side of the
        # meridian, the east side stored as -179.x (2.11.7).
        places += [(9.999, lon) for lon in
                   (179.99, 179.99995, 180.0, -179.99995, -179.99)]
    for lat, lon in places:
        headings = HEADINGS + [rng.uniform(0, 360) for _ in range(5)]
        for heading in headings:
            case = {"image": entry.name, "heading": heading, "lat": lat,
                    "lon": lon}
            try:
                case["python"] = number(
                    O.pixel_angle_from_heading(heading, lon, lat, affine, crs))
                case["by_image"] = number(by_image(entry, heading, lat, lon))
            except Exception:      # noqa: BLE001
                case["raises"] = True
            angles.append(case)
    # No heading, or no place to walk from.
    lat, lon = places[0]
    angles.append({"image": entry.name, "heading": None, "lat": lat,
                   "lon": lon, "python": number(O.pixel_angle_from_heading(
                       None, lon, lat, affine, crs)), "by_image": None})
    angles.append({"image": entry.name, "heading": 90.0, "lat": None,
                   "lon": None, "python": number(O.pixel_angle_from_heading(
                       90.0, None, None, affine, crs)), "by_image": None})

differing = sum(
    1 for case in angles
    if "python" in case and case["python"] is not None
    and case["by_image"] is not None
    and abs(case["python"] - case["by_image"]) > 1e-6)

(OUT / "cases.json").write_text(
    json.dumps({"images": images, "has_ground": has_ground,
                "principal": principal, "lines": lines, "angles": angles},
               ensure_ascii=False, indent=0),
    encoding="utf-8", newline="\n")
print(f"orientation_math: {len(images)} images, {len(principal)} vectors, "
      f"{len(lines)} lines, {len(angles)} headings ({differing} where the "
      f"function and the image disagree)")
