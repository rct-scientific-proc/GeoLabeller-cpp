"""Expected results for core/reseat, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_reseat_fixtures.py

It writes tests/fixtures/reseat/:

  projects/<name>.geolabel        projects built through the Python API and
                                  saved by LabelProject.save, one image per
                                  case
  projects/<name>.after.geolabel  the same project after app.reseat.apply
                                  of every case that asks for it, saved
  cases.json                      per case, the image, the header its file
                                  now has and what app.reseat answered:
                                  matches_record, is_cropped_version, the
                                  plan and every sentence made from it;
                                  then sets of plans with the questions,
                                  the report and the summary for each;
                                  mismatched_paths per project; pixel
                                  sizes; which transforms count as none

A header is written as a file holds it - a transform that may be the
identity - and goes through app.reseat.header_of on the way to a plan, as
read_header sends it.

No case here is one where the two programs' builds of PROJ could tip an
answer: a label placed by latitude and longitude never lands within a
thousandth of a pixel of an image's edge, nor of the tolerance that
tells a shift from a regrid.
"""
import copy
import json
import os
import random
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402

from app import labels as L                                 # noqa: E402
from app import masks as M                                  # noqa: E402
from app import reseat as R                                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "reseat"
(OUT / "projects").mkdir(parents=True, exist_ok=True)

# Fixed identifiers, so a regenerated fixture differs only when the app
# does.
_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids

UTM18 = CRS.from_epsg(32618)
UTM17 = CRS.from_epsg(32617)
UTM33 = CRS.from_epsg(32633)
MERCATOR = CRS.from_epsg(3857)
FEET = CRS.from_epsg(2263)
DEGREES = CRS.from_epsg(4326)
# No EPSG code: the record keeps its WKT.
CUSTOM = CRS.from_proj4(
    "+proj=tmerc +lat_0=41 +lon_0=-74 +k=0.9999 +x_0=1000 +y_0=2000 "
    "+ellps=GRS80 +units=m +no_defs")
# A site grid: no path to latitude and longitude.
SITE = CRS.from_wkt('LOCAL_CS["site grid",UNIT["metre",1]]')
MARGIN = 1e-3               # pixels: see the note on PROJ above


def crs_json(crs):
    if crs is None:
        return None
    epsg = crs.to_epsg()
    return {"epsg": epsg} if epsg is not None else {"wkt": crs.to_wkt()}


def north_up(px, x, y, py=None):
    return Affine(px, 0.0, x, 0.0, -(px if py is None else py), y)


def moved(affine, dx, dy):
    """``affine`` with its origin at its own pixel (dx, dy)."""
    x, y = affine * (dx, dy)
    return Affine(affine.a, affine.b, x, affine.d, affine.e, y)


def scaled(affine, factor):
    return Affine(affine.a * factor, affine.b * factor, affine.c,
                  affine.d * factor, affine.e * factor, affine.f)


def turned(affine, degrees):
    """The same origin and pixel size, the grid turned."""
    turn = Affine.rotation(degrees)
    return Affine(*(affine * turn)[:2], affine.c, *(affine * turn)[3:5],
                  affine.f)


def raw_header(width, height, affine=None, crs=None):
    """What a file holds: its size, its transform (None for none at all)
    and its CRS."""
    return {"width": width, "height": height, "affine": affine, "crs": crs}


def to_header(raw):
    """The header app.reseat.read_header makes of such a file."""
    if raw is None:
        return None
    return R.header_of(raw["width"], raw["height"], raw["affine"], raw["crs"])


def as_source(raw):
    """The file as rasterio shows it open: no transform is the identity."""
    return SimpleNamespace(
        transform=raw["affine"] if raw["affine"] is not None
        else Affine.identity(), width=raw["width"], height=raw["height"])


def header_json(raw):
    if raw is None:
        return None
    affine = raw["affine"]
    return {"width": raw["width"], "height": raw["height"],
            "affine": None if affine is None else list(affine[:6]),
            "crs": crs_json(raw["crs"])}


def on_the_globe(raw) -> bool:
    """Do the corners of such a file have a latitude and a longitude?
    (True for a file without georeferencing: it claims no place.)"""
    if raw is None or raw["affine"] is None or raw["crs"] is None:
        return True
    there = L.ImageData(path="", name="", group="",
                        original_width=raw["width"],
                        original_height=raw["height"])
    there.set_affine(raw["affine"], raw["crs"])
    corners = there.get_corner_coords()
    if corners is None:
        return True
    return all(abs(lat) <= 90.0 and abs(lon) <= 360.0
               for lat, lon in corners.values())


class Build:
    """One project and the cases made on its images."""

    def __init__(self, name):
        self.name = name
        self.project = L.LabelProject()
        self.project.classes = ["vessel", "buoy"]
        self.project.mask_names = ["hull", "wake"]
        self.no_ground = set()      # label ids to write without lat / lon
        self.cases = []
        self.names = set()

    def image(self, name, width, height, affine=None, crs=None):
        """An image entry: with both an affine and a CRS, with one of
        them, or with neither."""
        image = self.project.add_image(
            f"D:/reseat/{self.name}/{name}.tif", name, f"reseat/{self.name}",
            width, height)
        if affine is not None and crs is not None:
            image.set_affine(affine, crs)
        elif affine is not None:
            image.affine_coeffs = list(affine[:6])
        elif crs is not None:
            image.crs_epsg = crs.to_epsg()
            image.crs_wkt = None if image.crs_epsg else crs.to_wkt()
        return image

    def label(self, image, x, y, masks=(), ground="own", cls="vessel"):
        """A label at (x, y). ``ground``: "own" = where the image puts the
        pixel; None = no lat / lon in the file; an (affine, crs) pair =
        where that georeferencing puts the pixel, for an image that
        records none."""
        label = self.project.add_label(cls, float(x), float(y), None, None,
                                       image.name, image.group, image.path)
        if ground == "own":
            place = image.pixel_to_latlon(label.pixel_x, label.pixel_y)
            if place is None:
                ground = None
            else:
                label.lat, label.lon = place
        elif ground is not None:
            truth = L.ImageData(path="", name="", group="",
                                original_width=image.original_width,
                                original_height=image.original_height)
            truth.set_affine(*ground)
            label.lat, label.lon = truth.pixel_to_latlon(label.pixel_x,
                                                         label.pixel_y)
        if ground is None:
            self.no_ground.add(label.id)
        label.masks = [dict(mask) for mask in masks]
        return label

    def case(self, name, image, raw, apply=True, decline=False):
        """A file for ``image``. ``apply``: the plan is applied before the
        project is saved again - unless the file's georeferencing puts it
        off the globe, where LabelProject.save writes Infinity and NaN for
        the corners and the result is not a JSON file."""
        if name in self.names:
            raise SystemExit(f"two cases named {name!r}")
        self.names.add(name)
        self.cases.append({"name": name, "path": image.path, "raw": raw,
                           "apply": apply and on_the_globe(raw),
                           "decline": decline})

    def save(self):
        """Saved, the labels without a ground position written as null,
        and read back: both programs start from the file."""
        file = OUT / "projects" / f"{self.name}.geolabel"
        data = self.project.save(file)
        for image in data["images"]:
            for label in image["labels"]:
                if label["id"] in self.no_ground:
                    label["lat"] = label["lon"] = None
                    label.pop("geodesic_distance", None)
        file.write_text(json.dumps(data, indent=2), encoding="utf-8",
                        newline="\n")
        self.project = L.LabelProject.load(file)


def blob(image, x0, y0, width=10, height=10, name="hull"):
    return M.full_image_entry(name, x0, y0, np.ones((height, width), bool),
                              image.original_width, image.original_height)


def fragile(image, header):
    """Could a difference of a billionth of a pixel between two builds of
    PROJ change this case's plan? (See the note at the top.)"""
    if header is None:
        return False
    p = R.plan(image, header)
    if p.kind not in (R.SHIFT, R.REGRID):
        return False
    temp = R._as_file(image, header)
    by_labels = image.get_affine() is None or image.get_crs() is None
    if by_labels:
        offsets = []
        for label in image.labels:
            if label.lat is None or label.lon is None:
                continue
            x, y = temp.latlon_to_pixel(label.lat, label.lon)
            offsets.append((label.pixel_x - x, label.pixel_y - y))
        for axis in (0, 1):
            values = sorted(o[axis] for o in offsets)
            if not values:
                continue
            middle = (values[len(values) // 2] if len(values) % 2
                      else (values[len(values) // 2 - 1]
                            + values[len(values) // 2]) / 2)
            # (A middle value half way between two whole numbers is a
            # regrid whichever way it is rounded: some label is then half
            # a pixel from the offset.)
            whole = round(middle)
            if any(abs(abs(v - whole) - R.TOLERANCE_PX) < MARGIN
                   for v in values):
                return True
    if p.kind == R.REGRID:
        for label in image.labels:
            ground = image.ground_of(label)
            pixel = temp.latlon_to_pixel(*ground) if ground else None
            if pixel is None:
                continue
            for value, size in ((pixel[0], header.width),
                                (pixel[1], header.height)):
                if abs(value) < MARGIN or abs(value - size) < MARGIN:
                    return True
    return False


# -- what the Python app's own tests pin, and the edges -----------------------

ORIGIN = (500000.0, 4650000.0)
PX = 0.5
BASE = north_up(PX, *ORIGIN)
hand = Build("hand")


def base(name, labels=((100.0, 60.0), (20.0, 30.0), (190.0, 100.0)),
         mask_on=0, affine=BASE, crs=UTM18, width=200, height=120,
         ground="own"):
    """The image of the Python tests: 200 x 120 at half a metre, three
    labels, a 10 x 10 mask round the first."""
    image = hand.image(name, width, height, affine, crs)
    for i, (x, y) in enumerate(labels):
        masks = [blob(image, 95, 55)] if i == mask_on else []
        hand.label(image, x, y, masks, ground)
    return image


image = base("crop_left_right")
hand.case("columns cut from the left and the right", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("crop_right")
hand.case("columns cut from the right only", image,
          raw_header(150, 120, BASE, UTM18))
image = base("crop_top_bottom")
hand.case("rows cut from the top and the bottom", image,
          raw_header(200, 105, moved(BASE, 0, 10), UTM18))
image = base("crop_all_round")
hand.case("columns and rows cut all round", image,
          raw_header(150, 80, moved(BASE, 12, 25), UTM18))
image = base("one_column")
hand.case("one column cut from the left", image,
          raw_header(199, 120, moved(BASE, 1, 0), UTM18))
image = base("one_row")
hand.case("one row cut from the top", image,
          raw_header(200, 119, moved(BASE, 0, 1), UTM18))
image = base("one_column_added")
hand.case("one column added at the left", image,
          raw_header(201, 120, moved(BASE, -1, 0), UTM18))
image = base("rows_added")
hand.case("two rows added at the top", image,
          raw_header(200, 122, moved(BASE, 0, -2), UTM18))
image = base("added_all_round")
hand.case("columns and rows added all round", image,
          raw_header(230, 140, moved(BASE, -20, -15), UTM18))
image = base("regrid")
hand.case("the pixel size doubled", image,
          raw_header(100, 60, scaled(BASE, 2.0), UTM18))
image = base("regrid_declined")
hand.case("the pixel size doubled and the user said no", image,
          raw_header(100, 60, scaled(BASE, 2.0), UTM18), decline=True)
image = base("regrid_finer")
hand.case("a file twice as fine and larger", image,
          raw_header(400, 240, scaled(BASE, 0.5), UTM18))
image = base("regrid_one_mask", labels=((100.0, 60.0),))
hand.case("one label and one mask placed by latitude and longitude", image,
          raw_header(100, 60, scaled(BASE, 2.0), UTM18))
image = base("quarter_pixel")
hand.case("cut at a quarter of a pixel", image,
          raw_header(120, 120, moved(BASE, 30.25, 0), UTM18))
image = base("same")
hand.case("the file is what the project recorded", image,
          raw_header(200, 120, BASE, UTM18))
image = base("unreadable")
hand.case("the file cannot be read", image, None)
image = base("no_georeferencing")
hand.case("a file without georeferencing", image, raw_header(120, 120))
image = base("identity_transform")
hand.case("a file whose transform is the identity", image,
          raw_header(120, 120, Affine.identity(), UTM18))
image = base("nearly_identity")
hand.case("a file whose transform is all but the identity", image,
          raw_header(120, 120, Affine(1.000009, 0.0, 9e-6, 0.0, 0.999991,
                                      -9e-6), UTM18))
image = base("no_crs")
hand.case("a file with a transform and no CRS", image,
          raw_header(120, 120, moved(BASE, 30, 0), None))
image = base("no_transform")
hand.case("a file with a CRS and no transform", image,
          raw_header(120, 120, None, UTM18))
image = base("same_size_no_georeferencing")
hand.case("the same size without georeferencing: the size decides", image,
          raw_header(200, 120))
image = base("other_crs")
hand.case("a file in another CRS", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM17))
image = base("other_crs_same_size")
hand.case("the same size and grid in another CRS", image,
          raw_header(200, 120, BASE, UTM17))
image = base("unlabelled_shift", labels=())
hand.case("an image without labels, cropped", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("unlabelled_right", labels=())
hand.case("an image without labels, cut on the right", image,
          raw_header(150, 120, BASE, UTM18))
image = base("unlabelled_regrid", labels=())
hand.case("an image without labels, at another pixel size", image,
          raw_header(100, 60, scaled(BASE, 2.0), UTM18))
image = base("unlabelled_same", labels=())
hand.case("an image without labels that matches", image,
          raw_header(200, 120, BASE, UTM18))
image = base("unlabelled_unreadable", labels=())
hand.case("an image without labels that cannot be read", image, None)

# The same size somewhere else.
image = base("same_size_moved")
hand.case("the same size from seven pixels along", image,
          raw_header(200, 120, moved(BASE, 7, 0), UTM18))
image = base("same_size_under_a_pixel")
hand.case("the same size, the origin under a pixel away", image,
          raw_header(200, 120, moved(BASE, 0.4, -0.4), UTM18))
image = base("same_size_nearly_a_pixel")
hand.case("the same size, the origin 0.96 of a pixel away", image,
          raw_header(200, 120, moved(BASE, 0.96, 0), UTM18))
image = base("same_size_one_pixel")
hand.case("the same size, the origin one pixel away", image,
          raw_header(200, 120, moved(BASE, 1, 0), UTM18))
image = base("same_size_one_pixel_up")
hand.case("the same size, the origin one row up", image,
          raw_header(200, 120, moved(BASE, 0, -1), UTM18))
image = base("same_size_just_over_a_pixel")
hand.case("the same size, the origin 1.04 pixels away", image,
          raw_header(200, 120, moved(BASE, 1.04, 0), UTM18))
image = base("same_size_off_the_grid")
hand.case("the same size, the origin 1.3 pixels away", image,
          raw_header(200, 120, moved(BASE, 1.3, 0), UTM18))

# How near a whole pixel is near enough, and how alike two pixel sizes.
for cut, word in ((30.049, "inside"), (30.051, "outside"), (29.951, "below"),
                  (29.949, "too far below")):
    image = base(f"tolerance_{word.replace(' ', '_')}")
    hand.case(f"cut {cut} columns in: {word} the tolerance", image,
              raw_header(120, 120, moved(BASE, cut, 0), UTM18))
    image = base(f"tolerance_rows_{word.replace(' ', '_')}")
    hand.case(f"cut {cut} rows down: {word} the tolerance", image,
              raw_header(200, 80, moved(BASE, 0, cut), UTM18))
for factor, word in ((1 + 5e-7, "the same"), (1 + 2e-6, "another"),
                     (1 - 5e-7, "the same, smaller"),
                     (1 - 2e-6, "another, smaller")):
    image = base(f"scale_{factor!r}".replace(".", "_"))
    hand.case(f"a pixel size {factor!r} times the record's is {word}",
              image, raw_header(120, 120, scaled(moved(BASE, 30, 0), factor),
                                UTM18))
image = base("far_away")
hand.case("a file a thousand million columns along", image,
          raw_header(200, 120, moved(BASE, 10 ** 9, 0), UTM18))
image = base("rectangular_pixels")
hand.case("the rows twice as tall", image,
          raw_header(120, 60, north_up(0.5, ORIGIN[0] + 15.0, ORIGIN[1],
                                       1.0), UTM18))

# Labels at the edges of what is left.
image = base("edges", labels=((30.0, 10.0), (29.5, 60.0), (149.5, 60.0),
                              (150.0, 60.0), (100.0, 9.999), (100.0, 110.0),
                              (100.0, 109.999), (30.0, 109.5)), mask_on=4)
hand.case("labels on the edges of the cut", image,
          raw_header(120, 100, moved(BASE, 30, 10), UTM18))
image = base("all_dropped", labels=((5.0, 5.0), (10.0, 100.0)), mask_on=0)
hand.case("every label cut away", image,
          raw_header(100, 120, moved(BASE, 100, 0), UTM18))
image = base("one_dropped", labels=((5.0, 5.0), (150.0, 60.0)), mask_on=1)
hand.case("one label cut away, one kept", image,
          raw_header(100, 120, moved(BASE, 100, 0), UTM18))
image = base("regrid_dropped", labels=((100.0, 60.0), (190.0, 100.0),
                                       (20.0, 30.0)), mask_on=1)
hand.case("a regrid that leaves labels off the image", image,
          raw_header(60, 60, scaled(BASE, 2.0), UTM18))

# Masks: several on a label, and the fields a shift does not carry.
image = hand.image("masks", 200, 120, BASE, UTM18)
hand.label(image, 100, 60, [
    dict(blob(image, 95, 55), by="ana", at="2026-11-01T10:05:00Z"),
    blob(image, 90, 50, 30, 4, "wake")])
hand.label(image, 40, 40, [blob(image, 20, 35, 30, 10)])
hand.label(image, 150, 100, [blob(image, 148, 98, 4, 4)], cls="buoy")
hand.case("masks cut by the crop, and who painted them", image,
          raw_header(110, 100, moved(BASE, 30, 5), UTM18))
image = hand.image("masks_regrid", 200, 120, BASE, UTM18)
hand.label(image, 100, 60, [blob(image, 95, 55),
                             blob(image, 90, 50, 30, 4, "wake")])
hand.label(image, 40, 40, [blob(image, 20, 35, 30, 10)])
hand.case("three masks lost to a regrid", image,
          raw_header(100, 60, scaled(BASE, 2.0), UTM18))

# Labels without a ground position of their own.
image = base("no_ground_shift", ground=None)
hand.case("labels without latitude and longitude shift like any other",
          image, raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("no_ground_regrid", ground=None)
hand.case("labels without latitude and longitude are placed from the "
          "record", image, raw_header(100, 60, scaled(BASE, 2.0), UTM18))

# Other grids.
ROTATED = Affine(0.4, 0.3, 431200.0, 0.3, -0.4, 4582100.0)
image = base("rotated_shift", affine=ROTATED, crs=UTM33)
hand.case("a rotated grid cut along its own rows and columns", image,
          raw_header(150, 100, moved(ROTATED, 25, 10), UTM33))
image = base("rotated_turned", affine=ROTATED, crs=UTM33)
hand.case("a rotated grid turned north-up", image,
          raw_header(260, 240, north_up(0.5, 431190.0, 4582110.0), UTM33))
image = base("turned", affine=BASE, crs=UTM18)
hand.case("a north-up grid turned ten degrees", image,
          raw_header(200, 120, turned(BASE, 10.0), UTM18))
LOCAL = north_up(0.5, 800.0, 2600.0)
image = base("custom_crs", affine=LOCAL, crs=CUSTOM)
hand.case("a CRS without a code, cropped", image,
          raw_header(120, 120, moved(LOCAL, 30, 0), CUSTOM))
image = base("custom_crs_regrid", affine=LOCAL, crs=CUSTOM)
hand.case("a CRS without a code, at another pixel size", image,
          raw_header(100, 60, scaled(LOCAL, 2.0), CUSTOM))
image = base("custom_against_code", affine=LOCAL, crs=CUSTOM)
hand.case("a record without a code and a file with one", image,
          raw_header(120, 120, moved(LOCAL, 30, 0), UTM18))
image = base("code_against_custom")
hand.case("a record with a code and a file without one", image,
          raw_header(120, 120, moved(BASE, 30, 0), CUSTOM))
LONLAT = north_up(0.0001, 12.4, 41.8)
image = base("degrees", affine=LONLAT, crs=DEGREES)
hand.case("a grid in degrees, cropped", image,
          raw_header(120, 120, moved(LONLAT, 30, 0), DEGREES))
image = base("degrees_regrid", affine=LONLAT, crs=DEGREES)
hand.case("a grid in degrees, at another pixel size", image,
          raw_header(100, 60, scaled(LONLAT, 2.0), DEGREES))
DATELINE = north_up(0.0001, 179.99, -17.0)
image = base("dateline", affine=DATELINE, crs=DEGREES)
hand.case("a grid written past 180 degrees, cropped", image,
          raw_header(120, 120, moved(DATELINE, 30, 0), DEGREES))
image = base("dateline_regrid", affine=DATELINE, crs=DEGREES)
hand.case("a grid written past 180 degrees, at another pixel size", image,
          raw_header(100, 60, scaled(DATELINE, 2.0), DEGREES))
HARBOUR = north_up(0.5, 980000.0, 200000.0)
image = base("feet", affine=HARBOUR, crs=FEET)
hand.case("a grid in feet, cropped", image,
          raw_header(120, 120, moved(HARBOUR, 30, 0), FEET))
image = base("feet_regrid", affine=HARBOUR, crs=FEET)
hand.case("a grid in feet, at another pixel size", image,
          raw_header(100, 60, scaled(HARBOUR, 2.0), FEET))

# A record that does not say where the image lies: the labels do.
TRUTH = (BASE, UTM18)
image = base("consensus", affine=None, crs=None, ground=TRUTH)
hand.case("no recorded georeferencing: the labels agree on the cut", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("consensus_rows", affine=None, crs=None, ground=TRUTH)
hand.case("no recorded georeferencing: rows cut and columns added", image,
          raw_header(220, 100, moved(BASE, -12, 8), UTM18))
image = base("consensus_none", affine=None, crs=None, ground=TRUTH)
hand.case("no recorded georeferencing: nothing cut on the left", image,
          raw_header(150, 120, BASE, UTM18))
image = base("consensus_spread", affine=None, crs=None, ground=TRUTH)
hand.case("no recorded georeferencing: the labels spread, a regrid", image,
          raw_header(100, 60, scaled(BASE, 2.0), UTM18))
image = base("consensus_quarter", affine=None, crs=None, ground=TRUTH)
hand.case("no recorded georeferencing: a quarter of a pixel is a regrid",
          image, raw_header(120, 120, moved(BASE, 30.25, 0), UTM18))
image = base("consensus_within", affine=None, crs=None, ground=TRUTH)
hand.case("no recorded georeferencing: four hundredths is a shift", image,
          raw_header(120, 120, moved(BASE, 30.04, 0.04), UTM18))
image = base("consensus_beyond", affine=None, crs=None, ground=TRUTH)
hand.case("no recorded georeferencing: six hundredths is a regrid", image,
          raw_header(120, 120, moved(BASE, 30.06, 0), UTM18))
image = base("consensus_unlabelled", labels=(), affine=None, crs=None)
hand.case("no recorded georeferencing and no labels", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("consensus_no_ground", affine=None, crs=None, ground=None)
hand.case("no recorded georeferencing and labels without a place", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("consensus_one", labels=((100.0, 60.0),), affine=None, crs=None,
             ground=TRUTH)
hand.case("no recorded georeferencing: one label says", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = hand.image("consensus_mixed", 200, 120)
hand.label(image, 100, 60, [blob(image, 95, 55)], ground=TRUTH)
hand.label(image, 20, 30, ground=None)
hand.label(image, 190, 100, ground=TRUTH)
hand.label(image, 60, 90, ground=None)
hand.case("no recorded georeferencing: the labels with a place say", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = hand.image("consensus_mixed_regrid", 200, 120)
hand.label(image, 100, 60, [blob(image, 95, 55)], ground=TRUTH)
hand.label(image, 20, 30, ground=None)
hand.label(image, 190, 100, ground=TRUTH)
hand.case("no recorded georeferencing: a regrid drops what has no place",
          image, raw_header(100, 60, scaled(BASE, 2.0), UTM18))
# Two labels a pixel apart in what they say: the middle is half way.
image = hand.image("consensus_split", 200, 120)
hand.label(image, 100, 60, ground=TRUTH)
hand.label(image, 21, 30, ground=(moved(BASE, 1, 0), UTM18))
hand.case("no recorded georeferencing: two labels a pixel apart", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
# Four labels: the middle two decide, and the outer ones are in reach.
image = hand.image("consensus_even", 200, 120)
for x, y, nudge in ((100, 60, 0.0), (20, 30, 0.02), (190, 100, 0.04),
                    (60, 90, -0.03)):
    hand.label(image, x, y, ground=(moved(BASE, nudge, -nudge), UTM18))
hand.case("no recorded georeferencing: four labels nearly agree", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = hand.image("consensus_outlier", 200, 120)
for x, y, nudge in ((100, 60, 0.0), (20, 30, 0.0), (190, 100, 0.0),
                    (60, 90, 3.0)):
    hand.label(image, x, y, ground=(moved(BASE, nudge, 0), UTM18))
hand.case("no recorded georeferencing: one label disagrees", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("consensus_site_grid", affine=None, crs=None, ground=TRUTH)
hand.case("no recorded georeferencing and a file on a site grid", image,
          raw_header(120, 120, moved(BASE, 30, 0), SITE))
image = base("consensus_no_georeferencing", affine=None, crs=None,
             ground=TRUTH)
hand.case("no georeferencing on either side", image, raw_header(120, 120))
image = base("consensus_same", affine=None, crs=None, ground=TRUTH)
hand.case("no recorded georeferencing and the same size", image,
          raw_header(200, 120, moved(BASE, 30, 0), UTM18))
image = base("consensus_degrees", affine=None, crs=None,
             ground=(DATELINE, DEGREES))
hand.case("no recorded georeferencing, past 180 degrees", image,
          raw_header(120, 120, moved(DATELINE, 30, 0), DEGREES))
image = base("affine_only", affine=BASE, crs=None, ground=TRUTH)
hand.case("a record with a transform and no CRS", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("crs_only", affine=None, crs=UTM18, ground=TRUTH)
hand.case("a record with a CRS and no transform", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("crs_only_other", affine=None, crs=UTM17, ground=TRUTH)
hand.case("a record with another CRS and no transform", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))

# A record without a size.
image = base("no_size", width=0, height=0)
hand.case("the project recorded no size", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))
image = base("no_size_no_file_size", width=0, height=0)
hand.case("no size on either side", image, raw_header(0, 0, BASE, UTM18))
image = base("no_height", width=200, height=0, labels=())
hand.case("the project recorded a width and no height", image,
          raw_header(120, 120, moved(BASE, 30, 0), UTM18))

# -- generated ----------------------------------------------------------------

rng = random.Random(20261207)
GRIDS = (
    (UTM18, 500000.0, 4650000.0, 1.0),
    (UTM33, 431200.0, 4582100.0, 1.0),
    (MERCATOR, -8238000.0, 4970000.0, 1.0),
    (FEET, 980000.0, 200000.0, 1.0),
    (DEGREES, 12.4, 41.8, 1e-5),
    (DEGREES, 179.99, -17.0, 1e-5),
    (DEGREES, -122.5, 37.8, 1e-5),
    (CUSTOM, 800.0, 2600.0, 1.0),
)


def random_grid():
    crs, x, y, unit = rng.choice(GRIDS)
    px = rng.choice((0.25, 0.3, 0.5, 1.0, 2.5)) * unit
    x += rng.randint(-400, 400) * unit * rng.choice((1.0, 0.25, 0.1))
    y += rng.randint(-400, 400) * unit * rng.choice((1.0, 0.25, 0.1))
    affine = north_up(px, x, y)
    if rng.random() < 0.15:
        affine = turned(affine, rng.uniform(-30.0, 30.0))
    return affine, crs


def random_file(affine, crs, width, height):
    """What became of the image's file: (word, raw header)."""
    kind = rng.choices(
        ("same", "crop", "right", "moved", "fraction", "scale", "turn", "crs",
         "bare", "unreadable", "edge"),
        (5, 32, 5, 10, 10, 12, 5, 5, 6, 3, 7))[0]
    if kind == "same":
        return kind, raw_header(width, height, affine, crs)
    if kind == "unreadable":
        return kind, None
    if kind == "crop":
        dx = rng.randint(-10, width // 2)
        dy = rng.randint(-10, height // 2)
        w = max(1, width - dx - rng.randint(-10, width // 3))
        h = max(1, height - dy - rng.randint(-10, height // 3))
        return kind, raw_header(w, h, moved(affine, dx, dy), crs)
    if kind == "right":
        return kind, raw_header(max(1, width - rng.randint(1, width // 2)),
                                max(1, height - rng.randint(0, height // 2)),
                                affine, crs)
    if kind == "moved":
        step = rng.choice((0.3, 0.96, 1.0, 1.04, 1.5, 2.0, 7.0, -1.0, -0.5,
                           -12.0))
        dx, dy = rng.choice(((step, 0), (0, step), (step, step),
                             (step, -step)))
        return kind, raw_header(width, height, moved(affine, dx, dy), crs)
    if kind == "fraction":
        part = rng.choice((0.01, 0.04, 0.049, 0.051, 0.06, 0.25, 0.5, -0.04,
                           -0.06))
        dx = rng.randint(0, width // 2) + part * rng.choice((0, 1))
        dy = rng.randint(0, height // 2) + part * rng.choice((0, 1))
        return kind, raw_header(max(1, width - int(dx) - rng.randint(0, 20)),
                                max(1, height - int(dy) - rng.randint(0, 20)),
                                moved(affine, dx, dy), crs)
    if kind == "scale":
        factor = rng.choice((2.0, 0.5, 1.37, 4.0, 1 + 5e-7, 1 + 2e-6))
        start = moved(affine, rng.choice((0, 0, 12)), rng.choice((0, 0, 9)))
        return kind, raw_header(max(1, round(width / factor)),
                                max(1, round(height / factor)),
                                scaled(start, factor), crs)
    if kind == "turn":
        return kind, raw_header(width, height,
                                turned(affine, rng.uniform(5.0, 40.0)), crs)
    if kind == "crs":
        other = rng.choice([c for c in (UTM18, UTM17, UTM33, CUSTOM, DEGREES)
                            if c != crs])
        return kind, raw_header(max(1, width - 30), height,
                                moved(affine, 30, 0), other)
    if kind == "bare":
        what = rng.choice(("neither", "no crs", "no transform", "identity",
                           "site"))
        w, h = max(1, width - 30), height
        if what == "neither":
            return kind, raw_header(w, h)
        if what == "no crs":
            return kind, raw_header(w, h, moved(affine, 30, 0), None)
        if what == "no transform":
            return kind, raw_header(w, h, None, crs)
        if what == "identity":
            return kind, raw_header(w, h, Affine.identity(), crs)
        return kind, raw_header(w, h, moved(affine, 30, 0), SITE)
    # A crop at the edge of the recorded extent, a pixel in or out: where
    # "is this a cropped copy of that image?" turns.
    dx = rng.choice((-2, -1, 0, 1, 5))
    dy = rng.choice((-2, -1, 0, 1, 5))
    w = max(1, width - dx + rng.choice((-3, -1, 0, 1, 2)))
    h = max(1, height - dy + rng.choice((-3, -1, 0, 1, 2)))
    return kind, raw_header(w, h, moved(affine, dx, dy), crs)


def random_place(size):
    place = rng.uniform(0, size)
    return rng.choice((place, round(place), round(place * 2) / 2,
                       round(place * 4) / 4, 0.0))


def random_case(build, n):
    width, height = rng.randint(40, 400), rng.randint(30, 300)
    affine, crs = random_grid()
    recorded = rng.choices(("both", "neither", "affine", "crs"),
                           (76, 14, 5, 5))[0]
    image = build.image(
        f"g{n:03d}", width, height,
        affine if recorded in ("both", "affine") else None,
        crs if recorded in ("both", "crs") else None)
    for _ in range(rng.choice((0, 0, 1, 1, 2, 3, 3, 5, 8))):
        x, y = random_place(width), random_place(height)
        masks = []
        for m in range(rng.choice((0, 0, 0, 1, 1, 2))):
            w, h = rng.randint(1, 12), rng.randint(1, 12)
            masks.append(blob(image, int(x) - rng.randint(0, w),
                              int(y) - rng.randint(0, h), w, h,
                              ("hull", "wake")[m]))
        ground = (None if rng.random() < 0.1
                  else "own" if recorded == "both" else (affine, crs))
        build.label(image, x, y, masks, ground)
    word, raw = random_file(affine, crs, width, height)
    if fragile(image, to_header(raw)):
        build.project.remove_image(image.path)
        return False
    decline = rng.random() < 0.3
    build.case(f"generated {n}: {recorded} recorded, {word}", image, raw,
               apply=rng.random() < 0.85, decline=decline)
    return True


generated = Build("generated")
made = 0
attempt = 0
while made < 200:
    attempt += 1
    if random_case(generated, attempt):
        made += 1

builds = [hand, generated]

# -- what the Python app answers ----------------------------------------------


def plan_json(p):
    return {"kind": p.kind, "old_width": p.old_width,
            "old_height": p.old_height, "old_pixel_size": p.old_pixel_size,
            "dx": p.dx, "dy": p.dy,
            "moves": [[i, x, y] for i, (x, y) in p.moves.items()],
            "dropped": list(p.dropped), "masks_moved": p.masks_moved,
            "masks_lost": p.masks_lost, "reason": p.reason,
            "changes": p.changes(), "describe": p.describe()}


cases = []
plans = {}          # case name -> the plan, before any decline
mismatched = []
for build in builds:
    build.save()
    project = build.project
    table = {}
    for one in build.cases:
        image = project.images[one["path"]]
        raw = one["raw"]
        header = to_header(raw)
        table[image.path] = raw
        if image.labels and fragile(image, header):
            raise SystemExit(f"{one['name']}: too near an edge to compare")
        p = R.plan(image, header)
        plans[one["name"]] = p
        entry = {"name": one["name"], "project": build.name,
                 "image": image.path, "header": header_json(raw),
                 "labels": len(image.labels)}
        if raw is not None:
            entry["matches_record"] = R.matches_record(image, header)
            entry["is_cropped_version"] = R.is_cropped_version(
                image, as_source(raw))
            entry["pixel_size"] = header.pixel_size()
        entry["plan"] = plan_json(p)
        entry["offer"] = R.offer_question(1, 1 if image.labels else 0, [p])
        entry["regrid_question"] = R.regrid_question([p])
        entry["summary"] = R.summary([p])
        entry["report"] = R.report([p])
        entry["decline"] = one["decline"]
        if one["decline"]:
            declined = copy.copy(p)
            declined.decline()
            entry["declined"] = {"kind": declined.kind,
                                 "changes": declined.changes(),
                                 "describe": declined.describe(),
                                 "summary": R.summary([declined])}
        entry["apply"] = one["apply"]
        cases.append(entry)

    # The look at a project's files: which are not what was recorded.
    R.read_header = lambda path, table=table: to_header(table[path])
    looks = {"project": build.name,
             "all": R.mismatched_paths(project),
             "labelled_only": R.mismatched_paths(project, labelled_only=True),
             "stopped": []}
    for after in (0, 1, 5, 40):
        for labelled_only in (False, True):
            asked = [0]

            def stop(asked=asked, after=after):
                asked[0] += 1
                return asked[0] > after
            looks["stopped"].append({
                "after": after, "labelled_only": labelled_only,
                "paths": R.mismatched_paths(project, stop, labelled_only)})
    mismatched.append(looks)

# Sets of plans, and what is said of each.
texts = []


def text_set(name, names, declined=(), counts=()):
    chosen = []
    for case_name in names:
        p = copy.copy(plans[case_name])
        if case_name in declined:
            p.decline()
        chosen.append(p)
    labelled = sum(1 for p in chosen if p.moves or p.dropped)
    offers = []
    for count, with_labels in ((len(chosen), labelled), *counts):
        offers.append({"count": count, "labelled": with_labels,
                       "with_plans": R.offer_question(count, with_labels,
                                                      chosen),
                       "without_plans": R.offer_question(count,
                                                         with_labels)})
    texts.append({"name": name, "cases": list(names),
                  "declined": list(declined), "offers": offers,
                  "regrid_question": R.regrid_question(chosen),
                  "report": R.report(chosen), "summary": R.summary(chosen)})


hand_names = [one["name"] for one in hand.cases]
generated_names = [one["name"] for one in generated.cases]
by_kind = {}
for case_name, p in plans.items():
    by_kind.setdefault(p.kind, []).append(case_name)
regrids = by_kind[R.REGRID]
text_set("no plans at all", [], counts=((0, 0), (1, 0), (1, 1), (2, 1),
                                        (2, 2), (20, 7)))
text_set("every case made by hand", hand_names, counts=((3, 1),))
text_set("every generated case", generated_names)
text_set("every generated case, the regrids declined", generated_names,
         declined=regrids)
text_set("every case", hand_names + generated_names,
         declined=regrids[::2])
for kind, names in sorted(by_kind.items()):
    text_set(f"every {kind}", names)
    text_set(f"the first {kind}", names[:1])
    text_set(f"the first two of kind {kind}", names[:2])
text_set("every regrid declined", regrids, declined=regrids)
text_set("one regrid declined", regrids[:1], declined=regrids[:1])
text_set("two regrids, one declined", regrids[:2], declined=regrids[:1])
text_set("the same cut on three images",
         ["columns cut from the left and the right",
          "an image without labels, cropped",
          "labels without latitude and longitude shift like any other"])
text_set("the same cut and one that differs",
         ["columns cut from the left and the right",
          "an image without labels, cropped",
          "rows cut from the top and the bottom"])
text_set("nothing cut on the left, twice",
         ["columns cut from the right only",
          "an image without labels, cut on the right"])
text_set("a shift and a regrid",
         ["columns cut from the left and the right",
          "the pixel size doubled"])
text_set("a shift and a file that matches",
         ["columns cut from the left and the right",
          "the file is what the project recorded"])
text_set("two files that match",
         ["the file is what the project recorded",
          "an image without labels that matches"])
text_set("only images without labels",
         ["an image without labels, cropped",
          "an image without labels, at another pixel size"])
text_set("one image without labels", ["an image without labels, cropped"])
text_set("labels dropped on two images",
         ["every label cut away", "one label cut away, one kept"])
text_set("one of each",
         ["columns cut from the left and the right", "the pixel size doubled",
          "the file is what the project recorded", "the file cannot be read",
          "three masks lost to a regrid"],
         declined=["three masks lost to a regrid"])
for start in range(0, len(generated_names), 7):
    names = generated_names[start:start + rng.randint(1, 9)]
    text_set(f"generated cases from {start}", names,
             declined=[n for n in names if rng.random() < 0.3])

# Applying: every case that asks, in order, then the project saved.
for build in builds:
    for one in build.cases:
        p = plans[one["name"]]
        if one["decline"]:
            p.decline()
        if one["apply"]:
            R.apply(build.project, p)
    after = OUT / "projects" / f"{build.name}.after.geolabel"
    build.project.save(after)

    def refuse(word):
        raise SystemExit(f"{after.name} holds {word}: not a JSON file")
    json.loads(after.read_text(encoding="utf-8"), parse_constant=refuse)

# The length of a pixel's step, as math.hypot has it.
sizes = []
values = [0.0, -0.0, 0.5, -0.5, 1.0, 3.0, 4.0, 1e-320, 3e-320, 4e-320, 5e-324,
          2.2250738585072014e-308, 1e-200, 1e-160, 1e160, 1e200, 1e300,
          1.7976931348623157e308, 0.1, 0.3, 1 / 3, 1e-5, 8.983e-6, 0.31]
for a in values:
    for d in values:
        sizes.append([a, d])
for _ in range(1500):
    scale = 10.0 ** rng.randint(-12, 12)
    sizes.append([rng.uniform(-10, 10) * scale,
                  rng.uniform(-10, 10) * scale * rng.choice(
                      (0.0, 1e-9, 1e-3, 1.0, 1.0, 1e3))])
# Each as [a, d, the size]: the transform's other four numbers have no
# say in it.
pixel_sizes = []
for a, d in sizes:
    header = R.Header(1, 1, Affine(a, 0.25, 5.0, d, -0.75, 7.0), UTM18)
    if header.pixel_size() != float("inf"):     # JSON has no word for it
        pixel_sizes.append([a, d, header.pixel_size()])

# Which transforms are no georeferencing.
identity = []
for i in range(6):
    for nudge in (0.0, 9.9e-6, 1e-5, 1.1e-5, -9.9e-6, -1e-5, -1.1e-5, 1e-3,
                  0.5):
        coefficients = [1.0, 0.0, 0.0, 0.0, 1.0, 0.0]
        coefficients[i] += nudge
        header = R.header_of(7, 5, Affine(*coefficients), UTM18)
        identity.append({"transform": coefficients,
                         "georeferenced": header.affine is not None})
identity.append({"transform": None, "georeferenced": False})
identity.append({"transform": list(BASE[:6]), "georeferenced": True})



def one_per_line(sections):
    """The file's text: each section a list, an item to a line."""
    parts = []
    for key, items in sections.items():
        lines = ",\n".join(
            "  " + json.dumps(item, ensure_ascii=False, allow_nan=False)
            for item in items)
        parts.append(f' "{key}": [\n{lines}\n ]')
    return "{\n" + ",\n".join(parts) + "\n}\n"


(OUT / "cases.json").write_text(one_per_line(
    {"projects": [build.name for build in builds], "cases": cases,
     "texts": texts, "mismatched": mismatched, "pixel_sizes": pixel_sizes,
     "identity": identity}), encoding="utf-8", newline="\n")

kinds = {kind: len(names) for kind, names in sorted(by_kind.items())}
print(f"reseat: {len(cases)} cases ({attempt - made} draws set aside as "
      f"too near an edge), {kinds}; {len(texts)} sets of plans; "
      f"{len(pixel_sizes)} pixel sizes")
