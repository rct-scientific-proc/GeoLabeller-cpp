"""Expected results for the C++ duplicate labels on import
(core/duplicates.h), written by the Python app's app/duplicates.py.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_duplicates_fixtures.py

It writes tests/fixtures/duplicates/. The files are committed, so a C++
test run needs no Python; run this again only when app/duplicates.py
changes.

What it writes:
  texts.json              policy_text, describe, image_name, and what the
                          settings give back for what was stored
  survey.geolabel         a project built by hand, after an import: the
                          cases of tests/test_duplicates.py and the ties
  lattice.geolabel        labels on a lattice of tenths and halves of a
                          pixel: equal distances and shared spots abound
  scatter.geolabel        old labels anywhere, new ones beside some of
                          them, on images of three kinds of size
  cases.json              for a project, the new labels and a distance:
                          the overlaps, nearby_ids, and what each policy
                          and each answer to Ask removes
  survey.keep_old.geolabel, survey.keep_new.geolabel
                          the survey after settling its import each way
"""
import json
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

from app import duplicates                                  # noqa: E402
from app import labels as L                                 # noqa: E402
from app.settings_scope import settings as app_settings     # noqa: E402

OUT = CPP / "tests" / "fixtures" / "duplicates"
OUT.mkdir(parents=True, exist_ok=True)

# Fixed identifiers, so a regenerated fixture differs only when the answers
# do.
_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids

rng = random.Random(20261208)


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


# -- sentences and settings -----------------------------------------------------

policy_names = [name for name, _text in duplicates.POLICIES]

describe_cases = []
for pairs in range(0, 9):
    for old in range(0, 4):
        for new in range(0, 4):
            describe_cases.append(
                [old, new, pairs,
                 duplicates.describe(list(range(old)), list(range(new)),
                                     pairs)])
describe_cases.append([0, 1000, 2500, duplicates.describe(
    [], list(range(1000)), 2500)])

name_paths = ["C:/survey/a.tif", "C:\\survey\\a.tif", "a.tif",
              "D:/\u00c5land/\u00e9t\u00e9.tif", "D:/with space/a b.TIF",
              "//server/share/dir/a.tif", "relative/path/a.tif",
              "D:/a.b/c.d.tif", "D:/dir/.hidden", "D:/dir/noext", ""]

stored_cases = []
store = app_settings()
for policy in policy_names + ["whatever", "", "KEEP_OLD", "Ask", "keep_old "]:
    for distance in (10.0, 25.5, 0.0, -5.0, 10000.0, 10000.5, 1e9, 0.04):
        store.setValue(duplicates.POLICY_KEY, policy)
        store.setValue(duplicates.DISTANCE_KEY, distance)
        stored_cases.append([policy, distance, duplicates.policy(),
                             duplicates.distance_px()])
store.remove(duplicates.POLICY_KEY)
store.remove(duplicates.DISTANCE_KEY)

write("texts.json", {
    "policies": [[name, text] for name, text in duplicates.POLICIES],
    "default_policy": duplicates.DEFAULT_POLICY,
    "default_distance_px": duplicates.DEFAULT_DISTANCE_PX,
    "nothing_stored": [duplicates.policy(), duplicates.distance_px()],
    "policy_text": [[name, duplicates.policy_text(name)]
                    for name in policy_names + ["whatever", "", "Keep both"]],
    "describe": describe_cases,
    "image_name": [[path, duplicates.Overlap(path, None, None, 0.0).image_name]
                   for path in name_paths],
    "stored": stored_cases,
})

# -- projects ---------------------------------------------------------------------------


def put(project, image, class_name, x, y):
    return project.add_label(class_name, float(x), float(y), -75.0, 42.0,
                             image.name, image.group, image.path)


def square_edges(wanted: int) -> list:
    """Whole numbers k, well apart, where (k + 1) tenths is in one square
    by // and the next by floor(x / 0.1), k tenths in the same by both,
    and the two are within 0.1 of each other."""
    import math
    found = []
    for k in range(1, 400):
        a, b = k * 0.1, (k + 1) * 0.1
        if (b // 0.1 != math.floor(b / 0.1)
                and a // 0.1 == math.floor(a / 0.1) and b - a <= 0.1
                and (not found or k - found[-1] >= 12)):
            found.append(k)
        if len(found) == wanted:
            return found
    raise SystemExit(f"only {len(found)} square edges found")


SQUARE_EDGES = square_edges(5)


def survey():
    """After an import: the labels already here, then the new ones."""
    p = L.LabelProject()
    p.classes = ["car", "truck"]
    names = ("a", "b", "c", "d", "e", "f", "g")
    images = {name: p.add_image(f"C:/survey/{name}.tif", name, "survey", 512,
                                512) for name in names}
    # e: a size not known, so its pixels are stored as they are
    images["e"] = p.add_image("C:/survey/e_unknown.tif", "e_unknown",
                              "survey")
    images["far"] = p.add_image("D:/\u00c5land/\u00e9t\u00e9.tif",
                                "\u00e9t\u00e9", "\u00c5land", 1000, 500)
    old = [put(p, images["a"], "car", 100, 100),
           put(p, images["a"], "truck", 300, 300),
           put(p, images["c"], "car", 100, 100),
           # two as near to the new label between them
           put(p, images["d"], "car", 100, 100),
           put(p, images["d"], "truck", 104, 100),
           put(p, images["e"], "car", 5.5, 7.25),
           put(p, images["f"], "car", 50, 50),
           put(p, images["f"], "car", 60, 60),
           # four round one spot, 5 px off each way: later first
           put(p, images["g"], "car", 205, 200),
           put(p, images["g"], "car", 200, 205),
           put(p, images["g"], "car", 195, 200),
           put(p, images["g"], "car", 200, 195),
           put(p, images["far"], "truck", 400.5, 250.25)]
    p.link_labels(old[3].id, old[4].id)
    p.set_group_id(old[3].id, "pair")
    new = [put(p, images["a"], "car", 104, 103),        # 5 px from the car
           put(p, images["a"], "car", 100, 100),        # on it
           put(p, images["a"], "car", 250, 250),        # 70 px from truck
           put(p, images["b"], "car", 10, 10),          # no old label here
           put(p, images["b"], "car", 11, 11),
           put(p, images["c"], "car", 101, 100),        # one old, two new
           put(p, images["c"], "car", 100, 101),
           put(p, images["d"], "car", 102, 100),
           put(p, images["e"], "car", 5.5, 7.25),
           put(p, images["e"], "truck", 5.5, 8.0),
           put(p, images["g"], "truck", 200, 200),
           put(p, images["far"], "truck", 402.5, 250.25)]
    p.link_labels(new[0].id, new[5].id)
    # Two old labels as near to the new one between them, where the square
    # a label falls in hangs on how Python divides: 0.5 // 0.1 is 4 and
    # floor(0.5 / 0.1) is 5. By the first the two share the new label's
    # square and the earlier on the image is met first; by the second
    # they lie in two squares, and the later one's is searched first.
    images["h"] = p.add_image("C:/survey/h.tif", "h", "survey", 512, 512)
    for k in SQUARE_EDGES:
        a, b = k * 0.1, (k + 1) * 0.1
        old.append(put(p, images["h"], "car", b, a))
        old.append(put(p, images["h"], "truck", a, b))
        new.append(put(p, images["h"], "car", a, a))
    return p, [label.id for label in old], [label.id for label in new]


def lattice():
    p = L.LabelProject()
    p.classes = ["car", "truck"]
    images = [p.add_image("D:/lattice/halves.tif", "halves", "lattice", 1024,
                          1024),
              p.add_image("D:/lattice/tenths.tif", "tenths", "lattice", 512,
                          512),
              p.add_image("D:/lattice/unsized.tif", "unsized", "lattice")]
    old, new = [], []
    for image, step, side, count in ((images[0], 0.5, 18, 60),
                                     (images[1], 0.1, 22, 60),
                                     (images[2], 0.3, 12, 30)):
        for ids, n in ((old, count), (new, count)):
            for _ in range(n):
                # k * step: 0.1 and 0.3 are no binary fractions, so a
                # label lies now just under, now just over, a square's
                # edge
                ids.append(put(p, image, rng.choice(["car", "truck"]),
                               rng.randrange(side) * step,
                               rng.randrange(side) * step).id)
    return p, old, new


def scatter():
    p = L.LabelProject()
    p.classes = ["ship"]
    images = [p.add_image("C:/imgs/wide.tif", "wide", "g", 4000, 3000),
              p.add_image("C:/imgs/unsized.tif", "unsized", "g"),
              p.add_image("C:/imgs/square.tif", "square", "g", 4096, 4096)]
    old, new = [], []
    for image, n_old, n_new, extent in ((images[0], 120, 120, 1100),
                                        (images[1], 20, 20, 400),
                                        (images[2], 60, 60, 800)):
        here = []
        for _ in range(n_old):
            here.append(put(p, image, "ship", rng.uniform(0, extent),
                            rng.uniform(0, extent)))
        old += [label.id for label in here]
        for _ in range(n_new):
            if rng.random() < 0.4:
                x, y = rng.uniform(0, extent), rng.uniform(0, extent)
            else:                       # beside an old label
                beside = rng.choice(here)
                x = beside.pixel_x + rng.uniform(-15, 15)
                y = beside.pixel_y + rng.uniform(-15, 15)
            new.append(put(p, image, "ship", x, y).id)
    return p, old, new


projects = {}
for name, build in (("survey", survey), ("lattice", lattice),
                    ("scatter", scatter)):
    project, old_ids, new_ids = build()
    project.save(OUT / f"{name}.geolabel")
    projects[name] = (old_ids, new_ids)


def load(name: str) -> L.LabelProject:
    """The file the C++ reads, read afresh: settling removes labels."""
    return L.LabelProject.load(OUT / f"{name}.geolabel")


LETTERS = {"o": duplicates.KEEP_OLD, "n": duplicates.KEEP_NEW,
           "b": duplicates.KEEP_BOTH, "x": "nonsense"}


def settled(name, new_ids, distance, keep, ask=None) -> dict:
    project = load(name)
    removed_old, removed_new, text = duplicates.settle(
        project, new_ids, ask=ask, keep=keep, distance=distance)
    return {"removed_old": removed_old, "removed_new": removed_new,
            "clause": text}


def case(name: str, new_ids, distance) -> dict:
    project = load(name)
    order = {path: i for i, path in enumerate(project.images)}
    overlaps = duplicates.find_overlaps(project, new_ids, distance)

    # The places an import would name before it runs: where its labels are
    # to land - spelled as the project has the path, or another way - and
    # two that are nowhere.
    new_set = set(new_ids)
    landing = [(path, label) for path, image in project.images.items()
               for label in image.labels if label.id in new_set]
    places = []
    for path, label in rng.sample(landing, min(len(landing), 14)):
        places.append([rng.choice([path, path.replace("/", "\\")]),
                       label.pixel_x + rng.randrange(-8, 9) / 4.0,
                       label.pixel_y + rng.randrange(-8, 9) / 4.0])
    places.append(["C:/elsewhere/none.tif", 1.0, 1.0])
    if project.images:
        first = next(iter(project.images))
        places.append([first.upper(), 100.0, 100.0])
    near = duplicates.nearby_ids(project, [tuple(p) for p in places],
                                 distance)

    decisions = "".join(rng.choice("onbx") for _ in overlaps)

    def decide(found, _old_name, _new_name):
        assert len(found) == len(decisions)
        for overlap, letter in zip(found, decisions):
            overlap.keep = LETTERS[letter]
        return True

    def decide_then_cancel(found, old_name, new_name):
        decide(found, old_name, new_name)
        return False

    return {
        "project": name, "new_ids": sorted(new_ids), "distance": distance,
        # [image's position in the project, old id, new id, distance]
        "overlaps": [[order[o.image_path], o.old.id, o.new.id, o.distance]
                     for o in overlaps],
        "places": places, "nearby": sorted(near),
        "keep_old": settled(name, new_ids, distance, duplicates.KEEP_OLD),
        "keep_new": settled(name, new_ids, distance, duplicates.KEEP_NEW),
        "keep_both": settled(name, new_ids, distance, duplicates.KEEP_BOTH),
        "whatever": settled(name, new_ids, distance, "whatever"),
        "ask_nobody": settled(name, new_ids, distance, duplicates.ASK),
        "decisions": decisions,
        "ask_decided": settled(name, new_ids, distance, duplicates.ASK,
                               decide),
        "ask_cancelled": settled(name, new_ids, distance, duplicates.ASK,
                                 decide_then_cancel),
    }


cases = []

old_ids, new_ids = projects["survey"]
for distance in (10.0, 4.9, 5.0, 0.0, 2.0, 1.0, 0.5, 0.75, 100.0, 1000.0,
                 -1.0, 1e-9, 7.0710678118654755, 7.07, 0.1):
    cases.append(case("survey", new_ids, distance))
cases.append(case("survey", new_ids[-len(SQUARE_EDGES):], 0.1))
cases.append(case("survey", new_ids[-2:], 0.1))
cases.append(case("survey", [], 10.0))
cases.append(case("survey", new_ids[:1], 10.0))
cases.append(case("survey", new_ids + [9999], 10.0))
cases.append(case("survey", old_ids + new_ids, 10.0))       # nothing is old
cases.append(case("survey", old_ids, 10.0))                 # the other way
cases.append(case("survey", old_ids[2:9], 6.0))
for _ in range(12):
    some = [i for i in old_ids + new_ids if rng.random() < 0.5]
    cases.append(case("survey", some, rng.choice([5.0, 10.0, 2.0, 400.0])))

old_ids, new_ids = projects["lattice"]
for distance in (0.0, 0.1, 0.3, 0.5, 0.7, 1.0, 1.5, 2.5, 0.25, 0.05, 10.0,
                 0.30000000000000004, 0.09999999999999999):
    cases.append(case("lattice", new_ids, distance))
for _ in range(14):
    share = rng.choice([0.2, 0.5, 0.8])
    some = [i for i in old_ids + new_ids if rng.random() < share]
    cases.append(case("lattice", some,
                      rng.choice([0.1, 0.2, 0.3, 0.5, 0.6, 0.7, 0.9, 1.0,
                                  1.1, 2.0])))

old_ids, new_ids = projects["scatter"]
for distance in (10.0, 5.0, 12.5, 25.0, 3.0, 0.0, 1e-7):
    cases.append(case("scatter", new_ids, distance))
for _ in range(5):
    some = [i for i in old_ids + new_ids if rng.random() < 0.5]
    cases.append(case("scatter", some, rng.choice([8.0, 10.0, 15.0, 40.0])))

write("cases.json", {"cases": cases})

# The survey after its import is settled, whole: what goes is gone from
# everything the file holds, and nothing else changes.
old_ids, new_ids = projects["survey"]
for keep in (duplicates.KEEP_OLD, duplicates.KEEP_NEW):
    project = load("survey")
    duplicates.settle(project, new_ids, keep=keep, distance=10.0)
    project.save(OUT / f"survey.{keep}.geolabel")


# -- what the cases are there to show, checked before they are trusted ----------------

def cells_by_division(project, new_ids, distance):
    """find_overlaps with each label's square taken as floor(x / cell),
    the plausible wrong port of x // cell."""
    import math
    real = duplicates._grid, duplicates._around

    def grid(labels, cell):
        made: dict = {}
        for label in labels:
            key = (math.floor(label.pixel_x / cell),
                   math.floor(label.pixel_y / cell))
            made.setdefault(key, []).append(label)
        return made

    def around(made, x, y, cell):
        column, row = math.floor(x / cell), math.floor(y / cell)
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                yield from made.get((column + dx, row + dy), ())

    duplicates._grid, duplicates._around = grid, around
    try:
        return duplicates.find_overlaps(project, new_ids, distance)
    finally:
        duplicates._grid, duplicates._around = real


def brute(project, new_ids, distance, last=False):
    """Every new label against every old: the nearest, the first of
    equals on the image (or the last)."""
    new_set = set(new_ids)
    found = []
    for path, image in project.images.items():
        olds = [lab for lab in image.labels if lab.id not in new_set]
        if last:
            olds.reverse()
        for lab in image.labels:
            if lab.id not in new_set or not olds:
                continue
            nearest = min(olds, key=lambda o: duplicates._hypot(o, lab))
            d = duplicates._hypot(nearest, lab)
            if d <= distance:
                found.append((path, nearest.id, lab.id, d))
    return found


def as_tuples(overlaps):
    return [(o.image_path, o.old.id, o.new.id, o.distance) for o in overlaps]


told = {"pairs": 0, "cell rule": 0, "grid order": 0, "ties": 0,
        "old once": 0}
for one in cases:
    project = load(one["project"])
    ours = as_tuples(duplicates.find_overlaps(project, one["new_ids"],
                                              one["distance"]))
    told["pairs"] += len(ours)
    if ours != as_tuples(cells_by_division(project, one["new_ids"],
                                           one["distance"])):
        told["cell rule"] += 1
    first = brute(project, one["new_ids"], one["distance"])
    if ours != first:
        told["grid order"] += 1         # the first on the image is not it
    if first != brute(project, one["new_ids"], one["distance"], last=True):
        told["ties"] += 1
    if len(one["keep_new"]["removed_old"]) < len(one["overlaps"]):
        told["old once"] += 1
    # Whichever of two as near it is, the nearest is as near as the
    # plain comparison's.
    assert [(p, n, d) for p, _o, n, d in ours] == [
        (p, n, d) for p, _o, n, d in first], one["distance"]
for name, least in (("pairs", 1500), ("cell rule", 3), ("grid order", 3),
                    ("ties", 10), ("old once", 10)):
    if told[name] < least:
        raise SystemExit(f"the cases do not tell enough: {told}")

print("cases:", len(cases), "|", told, "| describe:", len(describe_cases),
      "| stored:", len(stored_cases))
