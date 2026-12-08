"""Expected results for the C++ known objects (core/known_objects.h),
written by the Python app's app/known_objects.py.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_known_objects_fixtures.py

It writes tests/fixtures/known_objects/. The files are committed, so a
C++ test run needs no Python; run this again only when app/known_objects.py
changes.

What it writes:
  numbers.json            math.hypot and numpy's hypot, map metres <->
                          degrees, path_key, the medians, x_on
  clumps.json             point sets and the views of each that agree
  survey.geolabel         a project built by hand: every kind of object
  random.geolabel         a generated survey, a few hundred labels
  derived.geolabel        labels with no ground place of their own, on
                          georeferenced images (PROJ gives the place)
  <name>.objects.json     for each project: its objects, in the index's
                          order, and what within, stops_on, window and
                          place_of answer about them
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

import numpy as np                                          # noqa: E402
from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402

from app import known_objects as ko                         # noqa: E402
from app import labels as L                                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "known_objects"
OUT.mkdir(parents=True, exist_ok=True)

# Fixed identifiers, so a regenerated fixture differs only when the answers
# do.
_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids

W = ko.WORLD_WIDTH
X0, Y0 = -8348000.0, 5160000.0      # about 42 N, 75 W, in metres


def write(name: str, data: dict):
    """One case a line: a change shows as the lines that changed."""
    lines = ["{"]
    keys = list(data)
    for k, key in enumerate(keys):
        value = data[key]
        comma = "," if k + 1 < len(keys) else ""
        if isinstance(value, list) and value:
            lines.append(f" {json.dumps(key)}: [")
            for i, item in enumerate(value):
                lines.append("  " + json.dumps(item, allow_nan=False,
                                               separators=(",", ":"))
                             + ("," if i + 1 < len(value) else ""))
            lines.append(" ]" + comma)
        else:
            lines.append(f" {json.dumps(key)}: "
                         f"{json.dumps(value, allow_nan=False)}{comma}")
    lines.append("}")
    (OUT / name).write_text("\n".join(lines) + "\n", encoding="utf-8",
                            newline="\n")


# -- numbers --------------------------------------------------------------------

rng = random.Random(20261207)

hypot_inputs = [(0.0, 0.0), (0.0, 5.0), (-3.0, 0.0), (-0.0, 0.0), (3.0, 4.0),
                (-3.0, -4.0), (5.0, 12.0), (1.0, 1.0), (1e-320, 1e-320),
                (5e-324, 0.0), (5e-324, 5e-324), (1e-310, 2e-310),
                (2.2250738585072014e-308, 2.2250738585072014e-308),
                (1e300, 1e300), (1e308, 1e308), (1e-200, 1e200),
                (0.8999999999999999, 1.2), (0.30000000000000004, 0.4)]
for _ in range(300):                    # any size
    scale = 10 ** rng.uniform(-3, 7)
    hypot_inputs.append((rng.uniform(-1, 1) * scale,
                         rng.uniform(-1, 1) * scale))
for _ in range(250):                    # a lattice: equal lengths abound
    step = rng.choice([1.0, 0.1, 0.3, 0.7, 0.25, 2.3])
    hypot_inputs.append((rng.randrange(-12, 13) * step,
                         rng.randrange(-12, 13) * step))
for _ in range(250):                    # pixels apart, to a quarter pixel
    hypot_inputs.append((rng.randrange(-80, 81) / 4.0,
                         rng.randrange(-80, 81) / 4.0))
for _ in range(300):                    # metres apart on the map
    ax, ay = X0 + rng.uniform(-300, 300), Y0 + rng.uniform(-300, 300)
    bx, by = X0 + rng.uniform(-300, 300), Y0 + rng.uniform(-300, 300)
    hypot_inputs.append((ax - bx, ay - by))

mercator_inputs = [(0.0, 0.0), (180.0, 0.0), (-180.0, 0.0), (179.9999, 10.0),
                   (-179.9999, 10.0), (-179.9998, 10.0), (-75.0, 42.0),
                   (12.4, 41.8), (0.0, 85.0511287798066),
                   (0.0, -85.0511287798066), (0.0, 89.9999), (0.0, 90.0),
                   (0.0, -89.9999), (-0.0, -0.0), (1e-9, 1e-9),
                   (540.0, 30.0), (-74.01366932493542, 40.707560636746855)]
for _ in range(200):
    mercator_inputs.append((rng.uniform(-180, 180), rng.uniform(-89.9, 89.9)))
for _ in range(60):                     # one small area, as a survey is
    mercator_inputs.append((-75.0 + rng.uniform(-0.02, 0.02),
                            42.0 + rng.uniform(-0.02, 0.02)))

lonlat_inputs = [(0.0, 0.0), (W / 2, 0.0), (-W / 2, 0.0), (W / 2 + 10, 5e6),
                 (-W / 2 - 10, -5e6), (W, 0.0), (-W, 0.0), (1.5 * W, 1e6),
                 (X0, Y0), (-0.0, -0.0), (W / 2 - 1e-6, 1.0),
                 (-W / 2 + 1e-6, 1.0), (3 * W / 2, 0.0), (-3 * W / 2, 0.0)]
for _ in range(200):
    lonlat_inputs.append((rng.uniform(-1.2 * W, 1.2 * W),
                          rng.uniform(-2.2e7, 2.2e7)))

path_inputs = [
    "C:/s/pass_a/img_1.tif", "C:\\S\\PASS_A\\IMG_1.TIF", "c:/S/pass_a/./img_1.tif",
    "C:/s/pass_a/../pass_a/img_1.tif", "", "relative/Path/A.TIF", "a.tif",
    "D:/\u00c5land/\u00c9T\u00c9.tif", "D:/\u00e5LAND/\u00e9t\u00e9.TIF",
    "D:/STRASSE/\u1e9e.tif", "D:/stra\u00dfe/\u00df.tif",
    "D:/\u0130stanbul/I.tif", "D:/istanbul/\u0131.tif",
    "D:/\u03a3\u039f\u03a6\u039f\u03a3.tif", "D:/\u0416\u0423\u041a.TIF",
    "D:/\u8239/\u8239.TIF", "D:/\U0001F6A2/Ship.TIF", "D:/\ua7b3\ua7b2.tif",
    "\\\\Server\\Share\\Dir\\A.tif", "//server/share/dir/a.TIF",
    "C:/With Space/A B.tif", "C:/dir/", "C:", ".", "..",
    "D:/\u01c5/\u01c4.tif", "D:/\u1e9b\u0307/\u2126.tif",
]

median_inputs = [[1.0], [2.0, 1.0], [3.0, 1.0, 2.0], [4.0, 1.0, 3.0, 2.0],
                 [0.0, -0.0], [-0.0, 0.0], [-0.0, 0.0, -0.0], [5.0, 5.0, 5.0],
                 [0.1, 0.2], [1e300, 1e300], [-1.5, 2.5, 2.5, -1.5]]
for _ in range(120):
    n = rng.randrange(1, 12)
    median_inputs.append([rng.choice([rng.uniform(-50, 50),
                                      float(rng.randrange(-3, 4)),
                                      X0 + rng.uniform(-20, 20)])
                          for _ in range(n)])

median_x_inputs = [[], [5.0], [-5.0], [W / 2 - 10, -W / 2 + 10],
                   [W / 2 - 10, -W / 2 + 10, -W / 2 + 20],
                   [-W / 2 + 10, -W / 2 + 20], [W / 2 - 10, W / 2 - 20],
                   [-W / 4, W / 4], [-W / 4 - 1, W / 4], [0.0, W / 2],
                   [-1e-9, W / 2], [-0.0, W / 2 + 1.0], [X0, X0 + 5.0]]
for _ in range(60):
    n = rng.randrange(1, 8)
    median_x_inputs.append([rng.choice([-1, 1]) * (W / 2 - rng.uniform(0, 400))
                            if rng.random() < 0.7
                            else rng.uniform(-W / 2, W / 2)
                            for _ in range(n)])

x_on_inputs = []
for bounds in (None, (W / 2 - 100, -50.0, W / 2 + 100, 50.0),
               (0.0, 0.0, 1000.0, 1000.0), (-W / 2 + 5, 0.0, -W / 2 + 500, 9.0)):
    for wraps in (False, True):
        for x in (-W / 2 + 10, W / 2 - 10, W / 2 - 100, W / 2 - 100.5, 500.0,
                  -1.0, 0.0, -W / 2 + 5, -W / 2 + 4.999):
            x_on_inputs.append((bounds, wraps, x))

write("numbers.json", {
    "world_width": W,
    # [x, y, math.hypot, numpy's hypot]
    "hypot": [[a, b, math.hypot(a, b), float(np.hypot(a, b))]
              for a, b in hypot_inputs],
    "to_mercator": [[lon, lat, *ko.to_mercator(lon, lat)]
                    for lon, lat in mercator_inputs],
    "to_lonlat": [[x, y, *ko.to_lonlat(x, y)] for x, y in lonlat_inputs],
    "path_key": [[path, ko.path_key(path)] for path in path_inputs],
    "median": [[values, ko._median(values)] for values in median_inputs],
    "median_x": [[xs, ko._median_x(list(xs))] for xs in median_x_inputs],
    "x_on": [[None if bounds is None else list(bounds), wraps, x,
              ko.x_on(bounds, wraps, x)] for bounds, wraps, x in x_on_inputs],
})

# -- clumps ---------------------------------------------------------------------------


def near(*offsets):
    return [(X0 + dx, Y0 + dy) for dx, dy in offsets]


def other_way(points):
    """_clump by the branch it would not take: the loop for many views,
    numpy for few."""
    old = ko.NUMPY_FROM
    try:
        ko.NUMPY_FROM = 0 if len(points) < old else 10 ** 9
        return ko._clump(list(points))
    finally:
        ko.NUMPY_FROM = old


def kept(points, clump) -> list:
    """Which of ``points`` the clump holds, by position: the clump is the
    points themselves, some left out, in their order."""
    indices, at = [], 0
    for i, point in enumerate(points):
        if at < len(clump) and clump[at] == point:
            indices.append(i)
            at += 1
    assert at == len(clump)
    return indices


clump_inputs = [
    [], near((7, -3)), near((0, 0), (500, 0)),
    # tests/test_known_objects.py, ObjectFromTest
    near((0, 0), (4, 2), (8, -3), (2, 6), (10, 1), (200, 0), (210, 5)),
    near((0, 0), (2, 0), (4, 0), (7.5, 0), (50, 0)),
    near((0, 0), (10, 0), (20, 0), (30, 0), (40, 0)),
    near((0, 0), (20, 0), (40, 0), (1000, 0), (1002, 0), (1004, 0)),
    # the same view many times over; two groups as tight as each other
    near(*[(3, 3)] * 5), near(*[(3, 3)] * 20),
    near((0, 0), (0, 0), (9, 9), (9, 9)),
    near((0, 0), (1, 0), (100, 0), (101, 0)),
    near((100, 0), (101, 0), (0, 0), (1, 0)),
    near((0, 0), (1, 0), (2, 0), (100, 0), (101, 0), (102, 0), (50, 50)),
    # a view exactly at the reach, and one just past it
    near((0, 0), (2, 0), (4, 0), (8, 0), (-4, 0)),
    near((0, 0), (2, 0), (4, 0), (8.000001, 0), (-4.000001, 0)),
    [(0.0, 0.0), (-0.0, 0.0), (0.0, -0.0)],
    # across 180 degrees, as _median_x hands them on
    [(W / 2 - 11, 1113195.0), (W / 2 + 11, 1113195.0),
     (W / 2 + 22, 1113195.0)],
]
for n in list(range(2, 37)) * 2:        # a clump and some strays
    points = [(X0 + rng.gauss(0, 10), Y0 + rng.gauss(0, 10))
              for _ in range(n)]
    points += [(X0 + rng.gauss(500, 5), Y0 + rng.gauss(500, 5))
               for _ in range(rng.randrange(0, max(2, n // 3)))]
    rng.shuffle(points)
    clump_inputs.append(points)
for _ in range(80):                     # a lattice: ties everywhere
    n = rng.randrange(2, 34)
    step = rng.choice([1.0, 0.1, 0.3, 0.7, 2.3, 0.01])
    side = rng.choice([2, 3, 4, 5, 6, 8])
    clump_inputs.append([(rng.randrange(side) * step,
                          rng.randrange(side) * step) for _ in range(n)])
# Point sets the two hypots answer differently: a port that used one of
# them throughout would get these wrong.
telling = {"few": 0, "many": 0}
attempts = 0
while min(telling.values()) < 8 and attempts < 400000:
    attempts += 1
    n = rng.choice([5, 6, 7, 9, 12, 15, 16, 17, 20, 24, 30])
    kind = "few" if n < ko.NUMPY_FROM else "many"
    if telling[kind] >= 8:
        continue
    step = rng.choice([0.1, 0.3, 0.7, 1.1, 0.01, 2.3])
    side = rng.choice([3, 4, 5, 6, 8])
    points = [(rng.randrange(side) * step, rng.randrange(side) * step)
              for _ in range(n)]
    if ko._clump(list(points)) != other_way(points):
        telling[kind] += 1
        clump_inputs.append(points)
if min(telling.values()) < 8:
    raise SystemExit(f"too few telling clumps: {telling}")

write("clumps.json", {
    "numpy_from": ko.NUMPY_FROM,
    "clump_reach": ko.CLUMP_REACH,
    "cases": [{"points": [list(p) for p in points],
               "kept": kept(points, ko._clump(list(points)))}
              for points in clump_inputs],
})

# -- projects -------------------------------------------------------------------------


def ground(dx: float, dy: float) -> tuple:
    """(lat, lon) of the map place (X0 + dx, Y0 + dy)."""
    lon, lat = ko.to_lonlat(X0 + dx, Y0 + dy)
    return lat, lon


def put(project, image, class_name, lat, lon, px=10.0, py=10.0):
    return project.add_label(class_name, px, py, lon, lat, image.name,
                             image.group, image.path)


def link(project, labels, name=""):
    for label in labels[1:]:
        project.link_labels(labels[0].id, label.id)
    if name:
        project.set_group_id(labels[0].id, name)


def save(project, name: str, no_place=()) -> L.LabelProject:
    """Saved as the Python app saves it, with the labels in ``no_place``
    given no ground place in the file (a script that knew only pixels) -
    and read back, so the expected answers are about the very file the
    C++ reads."""
    path = OUT / f"{name}.geolabel"
    project.save(path)
    if no_place:
        data = json.loads(path.read_text(encoding="utf-8"))
        for image in data["images"]:
            for label in image["labels"]:
                if label["id"] in no_place:
                    label["lat"] = label["lon"] = None
        path.write_text(json.dumps(data, indent=2), encoding="utf-8",
                        newline="\n")
    return L.LabelProject.load(path)


def survey():
    p = L.LabelProject()
    p.classes = ["vessel", "buoy", "ship", ""]
    images = {}
    for k, key in enumerate(("a1", "a2", "a3", "b1", "b2")):
        images[key] = p.add_image(f"C:/s/pass_{key[0]}/img_{key[1]}.tif",
                                  f"img_{key[1]}", f"s/pass_{key[0]}", 400,
                                  400)
    # The same file as a1 to a file system that ignores case; to the
    # project another image.
    images["A1"] = p.add_image("C:/S/PASS_A/IMG_1.TIF", "IMG_1", "S/PASS_A",
                               400, 400)
    images["far"] = p.add_image("D:/\u00c5land/\u00c9T\u00c9.tif",
                                "\u00c9T\u00c9", "\u00c5land", 300, 200)
    images["plain"] = p.add_image("D:/pictures/sonar_0001.tif", "sonar_0001",
                                  "pictures", 800, 600)
    p.add_image("C:/s/pass_b/img_9.tif", "img_9", "s/pass_b", 400, 400)
    no_place = set()

    # X on a1 and a2, Y on a1 alone, Z on a3 and b1 with a name
    link(p, [put(p, images["a1"], "vessel", *ground(50, 150)),
             put(p, images["a2"], "vessel", *ground(50.5, 150.25))])
    put(p, images["a1"], "buoy", *ground(150, 140))
    link(p, [put(p, images["a3"], "vessel", *ground(30, 50)),
             put(p, images["b1"], "vessel", *ground(31, 49))],
         "convoy lead")
    # Q: three views that agree and a stray about 200 m off
    link(p, [put(p, images[key], "vessel", *ground(100 + i, 25 - i))
             for i, key in enumerate(("a1", "a2", "a3"))]
         + [put(p, images["b1"], "vessel", *ground(290, 180))])
    # five within 10 m and two strays 200 m east, two of them on one image
    link(p, [put(p, images[key], "ship", *ground(-300 + dx, 300 + dy))
             for key, (dx, dy) in zip(
                 ("a1", "a2", "a3", "b1", "b2", "b2", "A1"),
                 ((0, 0), (4, 2), (8, -3), (2, 6), (10, 1), (200, 0),
                  (210, 5)))])
    # two classes as common: the first met; then the most common
    link(p, [put(p, images["a2"], "buoy", *ground(-100, -100)),
             put(p, images["a3"], "vessel", *ground(-101, -100))])
    link(p, [put(p, images["a2"], "buoy", *ground(-200, -100)),
             put(p, images["a3"], "vessel", *ground(-201, -100)),
             put(p, images["b1"], "vessel", *ground(-200, -101))], "trio")
    # twenty views: the distances by numpy
    link(p, [put(p, images[("a1", "a2", "a3", "b1", "b2")[i % 5]], "ship",
                 *ground(400 + rng.gauss(0, 6), -400 + rng.gauss(0, 6)))
             for i in range(17)]
         + [put(p, images["b2"], "ship", *ground(900 + 5 * i, -400))
            for i in range(3)], "flotilla")
    # across 180 degrees
    link(p, [put(p, images["far"], "vessel", 10.0, lon)
             for lon in (179.9999, -179.9999, -179.9998)])
    link(p, [put(p, images["far"], "buoy", -17.0, lon)
             for lon in (179.9999, -179.9999)])
    link(p, [put(p, images["far"], "buoy", 20.0, lon)
             for lon in (-179.9999, 179.9999, 179.9998, 179.9997)])
    # no place on the ground: all of an object's labels, then one of two
    lost = put(p, images["plain"], "buoy", None, None, 400.0, 300.0)
    half = [put(p, images["a1"], "ship", None, None, 10.0, 20.0),
            put(p, images["b1"], "vessel", *ground(-50, 220))]
    link(p, half, "half seen")
    no_place |= {lost.id, half[0].id}
    # one latitude, three objects; and two objects at one place
    for dx in (260, 240, 250):
        put(p, images["b2"], "buoy", *ground(dx, 333))
    put(p, images["a1"], "buoy", *ground(-20, 60))
    put(p, images["a2"], "vessel", *ground(-20, 60))
    # labelled on the other spelling of a1 only
    put(p, images["A1"], "ship", *ground(70, 90))
    # a class without a name: the object is named by the next label
    link(p, [put(p, images["a3"], "", *ground(10, -60)),
             put(p, images["b2"], "vessel", *ground(11, -60))])
    put(p, images["b2"], "", *ground(-150, 20))
    return save(p, "survey", no_place)


def generated():
    p = L.LabelProject()
    p.classes = ["vessel", "buoy", "wreck"]
    images = [p.add_image(f"D:/run/pass_{k // 4}/tile_{k:03d}.tif",
                          f"tile_{k:03d}", f"run/pass_{k // 4}", 1024, 1024)
              for k in range(12)]
    sizes = [1] * 120 + [2] * 25 + [3] * 15 + [4, 5, 5, 6, 7, 8, 9, 11, 13,
                                               15, 16, 17, 19, 24, 31]
    rng.shuffle(sizes)
    for number, size in enumerate(sizes):
        if number % 9 == 0:             # near 180 degrees
            cx = (W / 2 - rng.uniform(-300, 300)) - X0
        else:
            cx = rng.uniform(-1500, 1500)
        cy = rng.uniform(-1500, 1500)
        spread = rng.choice([0.5, 3.0, 8.0])
        classes = rng.choice([["vessel"], ["buoy"], ["wreck", "vessel"],
                              ["vessel", "buoy", "wreck"]])
        views = []
        for _ in range(size):
            if rng.random() < 0.12:     # a stray
                dx, dy = rng.uniform(-400, 400), rng.uniform(-400, 400)
            else:
                dx, dy = rng.gauss(0, spread), rng.gauss(0, spread)
            lat, lon = ground(cx + dx, cy + dy)
            views.append(put(p, rng.choice(images), rng.choice(classes), lat,
                             lon, rng.uniform(0, 1024), rng.uniform(0, 1024)))
        link(p, views, f"object {number}" if number % 4 == 0 else "")
    return save(p, "random")


def derived():
    """Three overlapping passes, as tests/test_known_objects.py flies
    them; no label says where it is on the ground."""
    p = L.LabelProject()
    p.classes = ["vessel", "buoy"]
    images = [p.add_image(f"D:/utm/pass/img_{k}.tif", f"img_{k}", "utm/pass",
                          400, 400,
                          affine=Affine(0.5, 0, 500000 + 4 * k, 0, -0.5,
                                        4650000),
                          crs=CRS.from_epsg(32618))
              for k in range(3)]
    ids = set()

    def at(k, px, py, class_name="vessel"):
        label = p.add_label(class_name, px, py, None, None, images[k].name,
                            images[k].group, images[k].path)
        ids.add(label.id)
        return label

    link(p, [at(0, 100, 100), at(1, 92, 100), at(2, 84, 101)])
    at(0, 300, 120, "buoy")
    link(p, [at(0, 200, 350), at(1, 192, 351), at(2, 184, 349),
             at(1, 390, 10)], "with a stray")
    link(p, [at(2, 60, 300, "buoy"), at(1, 68, 300)])
    return save(p, "derived", ids)


def object_json(obj) -> dict:
    return {"object_id": obj.object_id, "x": obj.x, "y": obj.y,
            "places": [[i, x, y] for i, x, y in obj.places],
            "clump": [list(point) for point in obj.clump],
            "paths": sorted(obj.paths), "classes": sorted(obj.classes),
            "name": obj.name, "class_name": obj.class_name}


def has_data_from(spec, position):
    """What the C++ test rebuilds from the same three values. Objects are
    named by their position in the index, here and in every answer."""
    def has_data(obj, x, y):
        if position[obj.object_id] in spec["excluded"]:
            return False
        if spec["min_x"] is not None and not x >= spec["min_x"]:
            return False
        if spec["max_y"] is not None and not y <= spec["max_y"]:
            return False
        return True
    return has_data


def to_image_from(spec):
    if spec is None:
        return None
    a, b, c, d, e, f = spec["affine"]

    def to_image(x, y):
        if spec["none_west_of"] is not None and x < spec["none_west_of"]:
            return None
        return a * x + b * y + c, d * x + e * y + f
    return to_image


def stop_json(stop, position) -> dict:
    return {"object": position[stop.obj.object_id], "x": stop.x, "y": stop.y,
            "labelled_here": stop.labelled_here,
            "around": None if stop.around is None
            else [list(point) for point in stop.around]}


def answers(project, name: str, cases: int):
    index = ko.ObjectIndex.of(project)
    objects = index.objects
    position = {obj.object_id: i for i, obj in enumerate(objects)}
    assert len(position) == len(objects)
    paths = [image.path for image in project.images.values()]
    xs = [obj.x for obj in objects]
    ys = [obj.y for obj in objects]

    def some_bounds():
        """A rectangle round some of the objects - sometimes with an
        object exactly on its edge, sometimes across 180 degrees."""
        kind = rng.random()
        if kind < 0.08:
            return None
        obj = rng.choice(objects)
        if kind < 0.3:
            west, south = obj.x, obj.y
            return (west, south, west + rng.uniform(0, 600),
                    south + rng.uniform(0, 600))
        if kind < 0.45:
            east, north = obj.x, obj.y
            return (east - rng.uniform(0, 600), north - rng.uniform(0, 600),
                    east, north)
        if kind < 0.6:                  # a layer across 180 degrees
            west = W / 2 - rng.uniform(50, 800)
            south = obj.y - rng.uniform(50, 800)
            return (west, south, west + rng.uniform(100, 1600),
                    south + rng.uniform(100, 1600))
        if kind < 0.7:
            return (min(xs) - 1, min(ys) - 1, max(xs) + 1, max(ys) + 1)
        cx, cy = obj.x + rng.uniform(-300, 300), obj.y + rng.uniform(-300, 300)
        half_w, half_h = rng.uniform(1, 900), rng.uniform(1, 900)
        return (cx - half_w, cy - half_h, cx + half_w, cy + half_h)

    within = []
    for _ in range(cases):
        bounds, wraps = some_bounds(), rng.random() < 0.4
        within.append({
            "bounds": None if bounds is None else list(bounds),
            "wraps": wraps,
            "found": [position[o.object_id]
                      for o in index.within(bounds, wraps)]})

    def spelled(path):
        return rng.choice([path, path.upper(), path.replace("/", "\\"),
                           path.lower()])

    stops = []
    for _ in range(cases):
        bounds, wraps = some_bounds(), rng.random() < 0.4
        inside = index.within(bounds, wraps)
        image_path = rng.choice(
            [spelled(rng.choice(paths)), "E:/elsewhere/none.tif", ""])
        data = {"excluded": [], "min_x": None, "max_y": None}
        if inside and rng.random() < 0.5:
            data["excluded"] = sorted(
                position[o.object_id] for o in rng.sample(
                    inside, rng.randrange(0, min(3, len(inside)) + 1)))
        shown = None
        if rng.random() < 0.45:
            turn = rng.choice([0.0, 0.3, math.pi / 2, 2.5, -1.2])
            scale = rng.choice([1.0, 2.0, 0.5])
            origin = bounds if bounds is not None else (X0, Y0, X0, Y0)
            a, b = scale * math.cos(turn), scale * math.sin(turn)
            d, e = scale * math.sin(turn), -scale * math.cos(turn)
            shown = {"affine": [a, b, -(a * origin[0] + b * origin[3]),
                                d, e, -(d * origin[0] + e * origin[3])],
                     "none_west_of": None}
            if inside and rng.random() < 0.4:
                shown["none_west_of"] = ko.x_on(
                    bounds, wraps, rng.choice(inside).x) + rng.choice(
                        [0.0, 0.5, -0.5])
        if inside and rng.random() < 0.4:
            # as has_data is asked: on the map, or on the image as shown
            probe = rng.choice(inside)
            x, y = ko.x_on(bounds, wraps, probe.x), probe.y
            if shown is not None:
                place = to_image_from({**shown, "none_west_of": None})(x, y)
                x, y = place
            if rng.random() < 0.5:
                data["min_x"] = x + rng.choice([0.0, 1.0, -1.0])
            else:
                data["max_y"] = y + rng.choice([0.0, 1.0, -1.0])
        found = ko.stops_on(index, bounds, wraps, image_path,
                            has_data_from(data, position),
                            to_image_from(shown))
        stops.append({
            "bounds": None if bounds is None else list(bounds),
            "wraps": wraps, "image_path": image_path, "has_data": data,
            "to_image": shown,
            "stops": [stop_json(s, position) for s in found]})

    windows = []
    for _ in range(cases):
        obj = rng.choice(objects)
        kind = rng.random()
        around = None
        labelled_here = False
        if kind < 0.35:
            x, y = obj.x, obj.y
        elif kind < 0.5:                # drawn one world east
            x, y = obj.x + W, obj.y
        elif kind < 0.7:                # its own label there
            _id, x, y = rng.choice(obj.places)
            labelled_here = rng.random() < 0.7
        else:                           # on an image shown as stored
            x, y = rng.uniform(0, 4000), rng.uniform(0, 4000)
            around = [[x + rng.uniform(-60, 60), y + rng.uniform(-60, 60)]
                      for _ in range(rng.randrange(0, 6))]
        stop = ko.Stop(obj, x, y, labelled_here,
                       None if around is None
                       else tuple(tuple(point) for point in around))
        floor_scale = rng.choice([0.01, 0.1, 0.5, 2.0, 0.07])
        view_w = rng.choice([800, 1024, 1, 0, -5, 317, 1920])
        view_h = rng.choice([600, 768, 1, 0, 1080, 241])
        margin = rng.choice([None, None, 1.5, 1.0, 2.25])
        args = (stop, floor_scale, view_w, view_h)
        box = ko.window(*args) if margin is None else ko.window(*args, margin)
        windows.append({"stop": stop_json(stop, position),
                        "floor_scale": floor_scale,
                        "view_w": view_w, "view_h": view_h, "margin": margin,
                        "window": list(box)})

    place_of = []
    for obj in objects:
        for label_id in {obj.places[0][0], obj.places[-1][0], 10 ** 6}:
            place = obj.place_of(label_id)
            place_of.append([position[obj.object_id], label_id,
                             None if place is None else list(place)])

    write(f"{name}.objects.json", {
        "labels": sum(len(image.labels) for image in project.images.values()),
        "objects": [object_json(obj) for obj in objects],
        "place_of": place_of,
        "within": within,
        "stops": stops,
        "windows": windows,
    })
    return objects


made = {"survey": answers(survey(), "survey", 100),
        "random": answers(generated(), "random", 80),
        "derived": answers(derived(), "derived", 12)}

# What the fixtures are there to show, checked before they are trusted.
by_name = {obj.name: obj for obj in made["survey"]}
assert len(by_name["vessel 'convoy lead'"].paths) == 2
assert by_name["ship 'flotilla'"].class_name == "ship"
assert len(by_name["ship 'flotilla'"].places) == 20
assert len(by_name["ship 'flotilla'"].clump) == 17
assert by_name["buoy 'trio'"].class_name == "vessel"
assert by_name["ship 'half seen'"].class_name == "ship"
assert len(by_name["ship 'half seen'"].places) == 1
assert len(by_name["ship 'half seen'"].paths) == 2
assert not any(obj.name == "buoy" and len(obj.paths) == 1
               and ko.path_key("D:/pictures/sonar_0001.tif") in obj.paths
               for obj in made["survey"]), "an object without a place"
assert any(obj.x < -(W / 2 - 100) for obj in made["survey"])
assert any(obj.name == "vessel" and "" in obj.classes
           for obj in made["survey"]), "named by its second label"
assert any(len(obj.places) >= ko.NUMPY_FROM for obj in made["random"])
assert any(len(obj.clump) < len(obj.places) for obj in made["random"])

print("hypot:", len(hypot_inputs), "| clumps:", len(clump_inputs),
      f"(telling: {telling}, {attempts} tried)",
      "| objects:", {name: len(objects) for name, objects in made.items()})
