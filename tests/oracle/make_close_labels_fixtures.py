"""Expected results for the C++ Clean Close Labels search
(core/close_labels.h), written by the Python app's app/close_labels.py.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_close_labels_fixtures.py

It writes tests/fixtures/close_labels/. The files are committed, so a
C++ test run needs no Python; run this again only when app/close_labels.py
changes.

What it writes:
  texts.json              the class filters and chip sizes, image_name,
                          and what the settings give back for what was
                          stored
  survey.geolabel         a project built by hand: the cases of
                          tests/test_close_labels.py, and pairs as close
                          as each other
  lattice.geolabel        labels on a lattice of tenths and halves of a
                          pixel: equal distances and shared spots abound
  scatter.geolabel        labels anywhere on two images
  cases.json              for a project, a distance, a class filter and
                          the linked switch: the pairs in order, and the
                          status line
"""
import json
import math
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from app import close_labels, duplicates                    # noqa: E402
from app import labels as L                                 # noqa: E402
from app.settings_scope import settings as app_settings     # noqa: E402

OUT = CPP / "tests" / "fixtures" / "close_labels"
OUT.mkdir(parents=True, exist_ok=True)

# Fixed identifiers, so a regenerated fixture differs only when the answers
# do.
_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids

rng = random.Random(20261209)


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


# -- constants and settings -----------------------------------------------------

KEYS = (close_labels.DISTANCE_KEY, close_labels.CLASSES_KEY,
        close_labels.LINKED_KEY, close_labels.CHIP_KEY)
store = app_settings()


def read_back() -> list:
    return [close_labels.distance_px(), close_labels.class_filter(),
            close_labels.include_linked(), close_labels.chip_px()]


# Nothing of its own stored: the distance is the Import Options one.
for key in KEYS:
    store.remove(key)
store.remove(duplicates.DISTANCE_KEY)
nothing_stored = read_back()
starts = []
for import_distance in (17.0, 0.0, 25.5, -3.0, 20000.0):
    duplicates.set_distance_px(import_distance)
    starts.append([import_distance, *read_back()])
store.remove(duplicates.DISTANCE_KEY)

stored = []
filters = [name for name, _text in close_labels.CLASS_FILTERS]
for classes in filters + ["bogus", "", "Any", "same "]:
    for distance in (10.0, 17.5, 0.0, -5.0, 10000.0, 10000.5, 1e9, 0.04):
        for chip in (*close_labels.CHIP_SIZES, 7, 0, 161, -160, 1000):
            if rng.random() < 0.35:
                store.setValue(close_labels.DISTANCE_KEY, distance)
                store.setValue(close_labels.CLASSES_KEY, classes)
                store.setValue(close_labels.CHIP_KEY, chip)
                # [stored distance, filter, chip; then as read]
                stored.append([distance, classes, chip, *read_back()])
for key in KEYS:
    store.remove(key)

name_paths = ["C:/survey/a.tif", "C:\\survey\\a.tif", "a.tif",
              "D:/\u00c5land/\u00e9t\u00e9.tif", "D:/with space/a b.TIF",
              "//server/share/dir/a.tif", "relative/path/a.tif",
              "D:/a.b/c.d.tif", "D:/dir/.hidden", "D:/dir/noext", ""]

write("texts.json", {
    "class_filters": [[name, text]
                      for name, text in close_labels.CLASS_FILTERS],
    "chip_sizes": list(close_labels.CHIP_SIZES),
    "default_chip_px": close_labels.DEFAULT_CHIP_PX,
    # [distance, filter, linked pairs too, chip]
    "nothing_stored": nothing_stored,
    # [the Import Options distance stored; then the same four]
    "starts": starts,
    "stored": stored,
    "image_name": [
        [path, close_labels.Pair(path, None, None, 0.0, False).image_name]
        for path in name_paths],
    "no_pairs": close_labels.describe([]),
})

# -- projects ---------------------------------------------------------------------------

A = "C:/survey/a.tif"
B = "C:/survey/b.tif"


def put(project, image, class_name, x, y):
    return project.add_label(class_name, float(x), float(y), -75.0, 42.0,
                             image.name, image.group, image.path)


def survey():
    p = L.LabelProject()
    p.classes = ["car", "truck", "van"]
    image = {}
    for name in "abcdefghij":
        image[name] = p.add_image(f"C:/survey/{name}.tif", name, "survey",
                                  512, 512)
    image["unsized"] = p.add_image("C:/survey/unsized.tif", "unsized",
                                   "survey")
    image["far"] = p.add_image("D:/\u00c5land/\u00e9t\u00e9.tif",
                               "\u00e9t\u00e9", "\u00c5land", 1000, 500)
    # b before a in what follows, a before b in the project: images come
    # in project order whatever the ids
    put(p, image["b"], "car", 10, 10)
    put(p, image["b"], "car", 12, 10)
    # two 10 px apart, a third far off
    put(p, image["a"], "car", 100, 100)
    put(p, image["a"], "car", 106, 108)
    put(p, image["a"], "car", 300, 300)
    # three in a row: three pairs, the closest first
    for x in (100, 103, 108):
        put(p, image["c"], "car", x, 100)
    # the class filters
    put(p, image["d"], "car", 100, 100)
    put(p, image["d"], "car", 102, 100)
    put(p, image["d"], "truck", 100, 102)
    # a linked pair among three
    row = [put(p, image["e"], "car", x, 100) for x in (100, 102, 104)]
    p.link_labels(row[0].id, row[1].id)
    p.set_group_id(row[0].id, "one car")
    # one spot, and one just off it
    put(p, image["f"], "car", 100, 100)
    put(p, image["f"], "car", 100, 100)
    put(p, image["f"], "car", 100.4, 100)
    # a square: four sides as long as each other and two diagonals, the
    # ids going round it out of order
    for x, y in ((200, 200), (201, 201), (201, 200), (200, 201)):
        put(p, image["g"], "van", x, y)
    # five on one spot, of two classes, two of them linked
    spot = [put(p, image["h"], cls, 50.25, 60.5)
            for cls in ("car", "truck", "car", "van", "truck")]
    p.link_labels(spot[1].id, spot[4].id)
    # one label, and none: nothing to pair
    put(p, image["i"], "car", 5, 5)
    # linked across images: one object, never a pair
    across = [put(p, image["i"], "truck", 400, 400),
              put(p, image["j"], "truck", 400, 400),
              put(p, image["j"], "truck", 401, 400)]
    p.link_labels(across[0].id, across[1].id)
    p.link_labels(across[0].id, across[2].id)
    # a size not known: pixels stored as they are; negative places too
    for x, y in ((-3.5, 2.0), (-1.5, 2.0), (0.5, 2.0), (0.5, -0.25)):
        put(p, image["unsized"], "car", x, y)
    put(p, image["far"], "van", 400.5, 250.25)
    put(p, image["far"], "truck", 402.5, 250.25)
    return p


def lattice():
    p = L.LabelProject()
    p.classes = ["car", "truck", "van"]
    images = [p.add_image("D:/lattice/halves.tif", "halves", "lattice", 1024,
                          1024),
              p.add_image("D:/lattice/tenths.tif", "tenths", "lattice", 512,
                          512),
              p.add_image("D:/lattice/unsized.tif", "unsized", "lattice")]
    made = []
    for image, step, side, count in ((images[0], 0.5, 18, 46),
                                     (images[1], 0.1, 22, 46),
                                     (images[2], 0.3, 12, 28)):
        for _ in range(count):
            # k * step: 0.1 and 0.3 are no binary fractions, so a label
            # lies now just under, now just over, a square's edge
            made.append(put(p, image, rng.choice(p.classes),
                            rng.randrange(side) * step,
                            rng.randrange(side) * step))
    for _ in range(30):                 # some of them one object
        first, second = rng.sample(made, 2)
        p.link_labels(first.id, second.id)
    return p


def scatter():
    """tests/test_close_labels.py, the grid against the plain comparison."""
    p = L.LabelProject()
    p.classes = ["car", "truck"]
    images = {A: p.add_image(A, "a", "survey", 512, 512),
              B: p.add_image(B, "b", "survey", 500, 400)}
    made = []
    for i in range(400):
        made.append(put(p, images[A if i % 3 else B],
                        rng.choice(p.classes), rng.uniform(0, 500),
                        rng.uniform(0, 500)))
    for _ in range(60):
        first, second = rng.sample(made, 2)
        p.link_labels(first.id, second.id)
    for _ in range(40):                 # and some that are close
        first = rng.choice(made)
        near = [other for other in made if other is not first
                and abs(other.pixel_x - first.pixel_x) < 15
                and abs(other.pixel_y - first.pixel_y) < 15]
        if near:
            p.link_labels(first.id, rng.choice(near).id)
    return p


for name, build in (("survey", survey), ("lattice", lattice),
                    ("scatter", scatter)):
    build().save(OUT / f"{name}.geolabel")

loaded = {name: L.LabelProject.load(OUT / f"{name}.geolabel")
          for name in ("survey", "lattice", "scatter")}


def plain(project, distance, classes, include_linked) -> list:
    """Every label against every other on its image."""
    distance = max(0.0, float(distance))
    found = []
    for path, image in project.images.items():
        here = []
        for a in image.labels:
            for b in image.labels:
                if a.id >= b.id:
                    continue
                d = math.hypot(a.pixel_x - b.pixel_x, a.pixel_y - b.pixel_y)
                if d > distance:
                    continue
                if classes == close_labels.SAME \
                        and a.class_name != b.class_name:
                    continue
                if classes == close_labels.DIFFERENT \
                        and a.class_name == b.class_name:
                    continue
                linked = bool(a.object_id) and a.object_id == b.object_id
                if linked and not include_linked:
                    continue
                here.append((path, a.id, b.id, d, linked))
        here.sort(key=lambda p: (p[3], p[1], p[2]))
        found += here
    return found


told = {"pairs": 0, "linked": 0, "as close": 0, "missed by the grid": 0,
        "filtered": 0}


def case(name: str, distance, classes=None, include_linked=None) -> dict:
    project = loaded[name]
    order = {path: i for i, path in enumerate(project.images)}
    args = [project, distance]
    if classes is not None:
        args.append(classes)
    if include_linked is not None:
        if classes is None:
            args.append(close_labels.ANY)
        args.append(include_linked)
    pairs = close_labels.find_pairs(*args)
    listed = [(p.image_path, p.a.id, p.b.id, p.distance, p.linked)
              for p in pairs]
    every = plain(project, distance, classes or close_labels.ANY,
                  True if include_linked is None else include_linked)
    told["pairs"] += len(pairs)
    told["linked"] += sum(1 for p in pairs if p.linked)
    told["as close"] += sum(1 for p, q in zip(listed, listed[1:])
                            if p[0] == q[0] and p[3] == q[3])
    told["missed by the grid"] += len(set(every) - set(listed))
    told["filtered"] += (classes in (close_labels.SAME, close_labels.DIFFERENT)
                         or include_linked is False)
    # What the grid lists is the plain comparison's, in its order.
    found = set(listed)
    assert found <= set(every)
    assert listed == [p for p in every if p in found]
    return {"project": name, "distance": distance, "classes": classes,
            "include_linked": include_linked,
            # [image's position in the project, lower id, higher id,
            #  distance, linked]
            "pairs": [[order[p.image_path], p.a.id, p.b.id, p.distance,
                       p.linked] for p in pairs],
            "describe": close_labels.describe(pairs)}


cases = []
for distance in (10.0, 9.9, 5.0, 0.0, 2.0, 1.0, 1.4142135623730951, 1.41,
                 0.4, 0.5, 100.0, 1000.0, -1.0, 3):
    cases.append(case("survey", distance))
for classes in (close_labels.SAME, close_labels.DIFFERENT, close_labels.ANY,
                "bogus"):
    for include_linked in (True, False):
        for distance in (10.0, 2.0, 0.0):
            cases.append(case("survey", distance, classes, include_linked))

for distance in (0.0, 0.1, 0.3, 0.5, 0.7, 1.0, 1.5, 0.05, 0.2,
                 0.30000000000000004, 0.09999999999999999, 0.6, 0.9):
    cases.append(case("lattice", distance))
for _ in range(14):
    cases.append(case("lattice",
                      rng.choice([0.1, 0.2, 0.3, 0.5, 0.7, 1.0, 1.2]),
                      rng.choice([close_labels.SAME, close_labels.DIFFERENT,
                                  close_labels.ANY]),
                      rng.choice([True, False])))

for distance in (0.0, 3.0, 12.5, 40.0):
    cases.append(case("scatter", distance))
for classes in (close_labels.SAME, close_labels.DIFFERENT):
    for include_linked in (True, False):
        cases.append(case("scatter", 15.0, classes, include_linked))
cases.append(case("scatter", 25.0, close_labels.ANY, False))

write("cases.json", {"cases": cases})

for name, least in (("pairs", 3000), ("linked", 30), ("as close", 1000),
                    ("filtered", 20)):
    if told[name] < least:
        raise SystemExit(f"the cases do not tell enough: {told}")

print("cases:", len(cases), "|", told, "| stored:", len(stored))
