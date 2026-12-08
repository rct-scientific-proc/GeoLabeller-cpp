"""Expected results for the C++ Model Review import and labelled-already
test (core/review_import.h, core/review_labelled.h), written by the Python
app's app/model_review/importer.py and labelled.py.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_review_import_fixtures.py

It writes tests/fixtures/review_import/. The files are committed, so a C++
test run needs no Python; run this again only when those modules change.

What it writes:
  survey.geolabel      a project with labels on a georeferenced image, a
                       plain one and a second image of the first's name
  labelled.json        LabelIndex.near and near_labels at places about the
                       labels (radii 0, 0.5, 10, 37.5), and mark_near over
                       chips as the labels change
  import.json          chips (every field), apply_verdicts' result - its
                       counts, ids, outcomes and summary - and the project
                       after, for a user set and for none; description_for
                       and _describe
  import.<case>.geolabel   the project after each import

The attribution stamp is fixed ("Tester", 2026-12-08T10:00:00Z), and so
are the labels' identifiers (the C++ test does not compare those).
"""
import copy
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
# The Python app, beside this repository (or beside the checkout a
# worktree under .worktrees/ belongs to).
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402

from app import identity                                    # noqa: E402
from app import labels as L                                 # noqa: E402
from app.model_review import importer, labelled, source     # noqa: E402
from app.model_review.ledger import Verdict                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "review_import"
OUT.mkdir(parents=True, exist_ok=True)

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid

STAMP = {"by": "Tester", "at": "2026-12-08T10:00:00Z"}
_stamp = [STAMP]
identity.stamp = lambda user=None: (None if _stamp[0] is None
                                    else dict(_stamp[0]))

rng = random.Random(20261208)
GEO = "D:/survey/a/geo.tif"
PLAIN = "D:/survey/b/plain.tif"
TWIN = "D:/survey/c/geo.tif"
GONE = "D:/survey/z/gone.tif"


def num(value):
    value = float(value)
    if math.isnan(value):
        return "nan"
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    return value


def verdict_out(v):
    if v is None:
        return None
    return {"image": v.image, "pixel_x": num(v.pixel_x),
            "pixel_y": num(v.pixel_y), "predicted": v.predicted,
            "score": num(v.score), "became": v.became, "source": v.source,
            "label_id": v.label_id, "by": v.by, "at": v.at,
            "group": v.group,
            "label_x": None if v.label_x is None else num(v.label_x),
            "label_y": None if v.label_y is None else num(v.label_y)}


def near_out(n):
    return [n.label_id, n.class_name, num(n.pixel_x), num(n.pixel_y),
            num(n.distance)]


def chip_out(c):
    return {"key": c.key, "image_path": c.image_path,
            "image_name": c.image_name, "group": c.group,
            "pixel_x": num(c.pixel_x), "pixel_y": num(c.pixel_y),
            "predicted": c.predicted, "score": num(c.score),
            "rescaled": c.rescaled, "verdict": c.verdict,
            "earlier": verdict_out(c.earlier), "label_gone": c.label_gone,
            "near": [near_out(n) for n in c.near], "as_new": c.as_new,
            "image_width": c.image_width, "image_height": c.image_height,
            "source_x": num(c.source_x), "source_y": num(c.source_y),
            "file_x": num(c.file_x), "file_y": num(c.file_y),
            "description": c.description, "anchor_x": num(c.anchor_x),
            "anchor_y": num(c.anchor_y), "held": c.held}


def survey():
    project = L.LabelProject()
    project.classes = ["vessel", "buoy", "rock"]
    utm33 = CRS.from_epsg(32633)
    project.add_image(GEO, "geo.tif", "north", 1000, 800,
                      affine=Affine(0.5, 0.0, 500000.0, 0.0, -0.5,
                                    4650000.0), crs=utm33)
    project.add_image(PLAIN, "plain.tif", "south", 600, 400)
    project.add_image(TWIN, "geo.tif", "east", 1000, 800,
                      affine=Affine(0.5, 0.0, 600000.0, 0.0, -0.5,
                                    4650000.0), crs=utm33)

    def label(path, cls, x, y, description=""):
        image = project.images[path]
        ground = image.pixel_to_latlon(x, y)
        lat, lon = ground if ground is not None else (0.0, 0.0)
        made = project.add_label(cls, x, y, lon, lat, image.name,
                                 image.group, path, description=description)
        return made.id

    ids = {
        "geo_a": label(GEO, "vessel", 100.0, 100.0, "no shadow here"),
        "geo_b": label(GEO, "buoy", 104.0, 100.0),
        "geo_c": label(GEO, "rock", 300.0, 300.0, "Shadow - wake"),
        "geo_d": label(GEO, "vessel", 500.25, 400.75),
        "plain_a": label(PLAIN, "vessel", 50.0, 50.0),
        "plain_b": label(PLAIN, "rock", 58.0, 50.0, "old"),
        "twin_a": label(TWIN, "vessel", 100.0, 100.0),
    }
    # A lattice of labels on the plain image for the index: equal
    # distances, cell edges. The same every time the project is made.
    lattice = random.Random(7)
    for i in range(40):
        x = lattice.choice([lattice.randint(0, 60) * 2.5,
                            lattice.uniform(0, 599)])
        y = lattice.choice([x % 400, lattice.randint(0, 40) * 2.5])
        label(PLAIN, lattice.choice(["vessel", "buoy"]), x, y)
    return project, ids


def loaded(name="survey"):
    """The survey as a project file gives it back: positions are kept as
    fractions of the image, so what a reader holds is what the file
    gives, not what was put in."""
    project, ids = survey()
    path = OUT / f"{name}.geolabel"
    project.save(path)
    return L.LabelProject.load(path), ids


def labelled_cases(project):
    out = {"near": [], "near_labels": []}
    labels = [(path, lab) for path, image in project.images.items()
              for lab in image.labels]
    for radius in (0.0, 0.5, 10.0, 37.5, -3.0):
        index = labelled.LabelIndex(project, radius)
        for q in range(60):
            path, lab = rng.choice(labels)
            x = lab.pixel_x + rng.choice([0.0, radius, -radius,
                                          rng.uniform(-40, 40)])
            y = lab.pixel_y + rng.choice([0.0, radius / 2,
                                          rng.uniform(-40, 40)])
            if q % 9 == 0:
                path = rng.choice([GEO, PLAIN, TWIN, GONE, "d:/survey/a/"
                                   "geo.tif"])
            exclude = rng.choice([None, None, lab.id, 9999])
            out["near"].append({
                "radius": radius, "path": path, "x": x, "y": y,
                "exclude": exclude,
                "found": [near_out(n) for n in index.near(path, x, y,
                                                          exclude)]})
            if radius >= 0:
                out["near_labels"].append({
                    "radius": radius, "path": path, "x": x, "y": y,
                    "exclude": exclude,
                    "found": [near_out(n) for n in labelled.near_labels(
                        project, path, x, y, radius, exclude)]})
    return out


def plain_chip(key, path, x, y, predicted="vessel", **more):
    image_name = path.rsplit("/", 1)[-1]
    group = {GEO: "north", PLAIN: "south", TWIN: "east"}.get(path, "")
    chip = source.Chip(key=key, image_path=path, image_name=image_name,
                       group=group, pixel_x=x, pixel_y=y,
                       predicted=predicted, score=0.875, image_width=1000,
                       image_height=800, source_x=x, source_y=y, anchor_x=x,
                       anchor_y=y, file_x=x * 2, file_y=y * 2)
    for name, value in more.items():
        setattr(chip, name, value)
    return chip


def earlier(chip, became, label_id, **more):
    note = Verdict(image=chip.image_name, pixel_x=chip.source_x,
                   pixel_y=chip.source_y, predicted=chip.predicted,
                   score=chip.score, became=became, label_id=label_id,
                   by="Ann", at="2026-11-01T09:00:00Z", group=chip.group)
    for name, value in more.items():
        setattr(note, name, value)
    return note


def import_chips(ids):
    c = []
    # Plain verdicts.
    c.append(plain_chip(0, GEO, 700.0, 600.0, verdict="vessel"))
    c.append(plain_chip(1, GEO, 710.5, 610.25, verdict="ignore"))
    c.append(plain_chip(2, GEO, 720.0, 620.0))                  # no verdict
    c.append(plain_chip(3, PLAIN, 300.0, 200.0, verdict="kelp",
                        description="  drifting  "))
    c.append(plain_chip(4, GONE, 1.0, 1.0, verdict="vessel"))   # image gone
    # Labelled already.
    near_a = labelled.Near(ids["geo_a"], "vessel", 100.0, 100.0, 1.0)
    near_b = labelled.Near(ids["geo_b"], "buoy", 104.0, 100.0, 3.0)
    c.append(plain_chip(5, GEO, 101.0, 100.0, verdict="vessel",
                        near=[near_a, near_b], description="shadow"))
    c.append(plain_chip(6, GEO, 103.0, 100.0, verdict="rock",
                        near=[near_b, near_a], description="BUOY wake"))
    c.append(plain_chip(7, GEO, 301.0, 300.0, verdict="rock",
                        near=[labelled.Near(ids["geo_c"], "rock", 300.0,
                                            300.0, 1.0)],
                        description="shadow"))
    c.append(plain_chip(8, GEO, 302.0, 300.0, verdict="vessel",
                        as_new=True,
                        near=[labelled.Near(ids["geo_c"], "rock", 300.0,
                                            300.0, 2.0)]))
    c.append(plain_chip(9, GEO, 99.0, 99.0, verdict="ignore",
                        near=[near_a]))
    c.append(plain_chip(10, GEO, 50.0, 50.0, verdict="buoy",
                        near=[labelled.Near(9999, "vessel", 50.0, 50.0,
                                            0.0)]))
    c.append(plain_chip(11, GEO, 100.0, 101.0, verdict="vessel",
                        near=[labelled.Near(ids["twin_a"], "vessel", 100.0,
                                            100.0, 1.0)]))
    # Reviewed before.
    chip = plain_chip(12, GEO, 500.0, 400.0, verdict="buoy")
    chip.earlier = earlier(chip, "vessel", ids["geo_d"], label_x=500.25,
                           label_y=400.75)
    c.append(chip)
    chip = plain_chip(13, PLAIN, 50.5, 50.5, verdict="ignore")
    chip.earlier = earlier(chip, "vessel", ids["plain_a"])
    c.append(chip)
    chip = plain_chip(14, PLAIN, 200.0, 100.0, verdict="rock")
    chip.earlier = earlier(chip, "ignore", None)
    c.append(chip)
    chip = plain_chip(15, GEO, 100.0, 100.0, verdict="rock")
    chip.earlier = earlier(chip, "vessel", ids["twin_a"])    # another image
    c.append(chip)
    chip = plain_chip(16, PLAIN, 58.0, 50.0)                  # moved: label
    chip.earlier = earlier(chip, "rock", ids["plain_b"])      # follows
    chip.anchor_x, chip.anchor_y = 58.0, 50.0
    chip.pixel_x, chip.pixel_y = 61.5, 52.25
    chip.description = "old"
    c.append(chip)
    chip = plain_chip(17, GEO, 300.0, 300.0)                  # moved, geo
    chip.earlier = earlier(chip, "rock", ids["geo_c"])
    chip.pixel_x, chip.pixel_y = 310.0, 290.5
    c.append(chip)
    chip = plain_chip(18, GEO, 600.0, 600.0)                  # ignored before
    chip.earlier = earlier(chip, "ignore", None)
    chip.pixel_x = 605.0
    c.append(chip)
    chip = plain_chip(19, GEO, 650.0, 600.0)                  # not moved
    chip.earlier = earlier(chip, "vessel", ids["geo_d"])
    c.append(chip)
    chip = plain_chip(20, GEO, 660.0, 600.0, verdict="vessel")
    chip.earlier = earlier(chip, "vessel", 4242)              # label gone
    chip.label_gone = True
    c.append(chip)
    chip = plain_chip(21, GEO, 670.0, 600.0, verdict="buoy")
    chip.earlier = earlier(chip, "vessel", 4243)              # not noticed
    c.append(chip)
    chip = plain_chip(22, PLAIN, 59.0, 51.0, verdict="rock")  # same label
    chip.earlier = earlier(chip, "rock", ids["plain_b"])      # again: one
    c.append(chip)                                            # changed id
    chip = plain_chip(23, GEO, 501.0, 401.0, verdict="buoy")  # moved and
    chip.earlier = earlier(chip, "vessel", ids["geo_d"])      # reclassed
    chip.anchor_x, chip.anchor_y = 500.25, 400.75
    c.append(chip)
    return c


def result_out(result):
    return {"labels_added": result.labels_added, "ignored": result.ignored,
            "skipped": result.skipped,
            "classes": [[name, n] for name, n in result.classes.items()],
            "label_ids": result.label_ids,
            "labels_changed": result.labels_changed,
            "labels_removed": result.labels_removed,
            "labels_moved": result.labels_moved,
            "adopted": result.adopted, "as_new": result.as_new,
            "changed_ids": result.changed_ids,
            "removed_ids": result.removed_ids,
            "as_new_ids": result.as_new_ids,
            "outcomes": [[key, verdict_out(v)]
                         for key, v in result.outcomes.items()],
            "summary": result.summary("round3.json"),
            "summary_unnamed": result.summary("")}


def import_case(name, stamp, chips_of):
    _stamp[0] = stamp
    project, ids = loaded()
    chips = chips_of(ids)
    before = [chip_out(c) for c in chips]
    result = importer.apply_verdicts(project, chips, "round3.json")
    project.save(OUT / f"import.{name}.geolabel")
    return {"name": name, "stamp": stamp, "chips": before,
            "result": result_out(result),
            "after": f"import.{name}.geolabel"}


def random_chips(ids):
    project, _ = loaded()
    labels = [(path, lab) for path, image in project.images.items()
              for lab in image.labels]
    chips = []
    for key in range(120):
        path, lab = rng.choice(labels)
        x = lab.pixel_x + rng.uniform(-15, 15)
        y = lab.pixel_y + rng.uniform(-15, 15)
        chip = plain_chip(key, rng.choice([path, path, GONE]), x, y,
                          rng.choice(["vessel", "buoy"]))
        chip.verdict = rng.choice([None, "vessel", "buoy", "rock", "ignore",
                                   "kelp"])
        chip.description = rng.choice(["", "", "wake", "Wake", "no wake"])
        roll = rng.random()
        if roll < 0.35:
            chip.earlier = earlier(chip, rng.choice(
                ["vessel", "buoy", "ignore"]), rng.choice(
                [None, lab.id, rng.choice(labels)[1].id, 5000]))
            chip.label_gone = rng.random() < 0.1
            if rng.random() < 0.5:
                chip.pixel_x += rng.choice([0.0, 2.5])
        elif roll < 0.7:
            chip.near = labelled.near_labels(project, chip.image_path,
                                             chip.pixel_x, chip.pixel_y,
                                             20.0)
            chip.as_new = rng.random() < 0.3
        chips.append(chip)
    return chips


def description_cases():
    chips = [plain_chip(0, GEO, 1.0, 1.0),
             plain_chip(1, GEO, 1.0, 1.0, description="wake"),
             plain_chip(2, GEO, 1.0, 1.0, predicted="\u00e9pave",
                        score=0.005, description="x - y")]
    out = {"description_for": [], "describe": []}
    for chip in chips:
        for src in ("round3.json", ""):
            out["description_for"].append([chip_out(chip), src,
                                           importer.description_for(chip,
                                                                    src)])
    olds = ["", "no shadow here", "Shadow - wake", "a - SHADOW  - b",
            "shadow", " - ", "Stra\u00dfe"]
    wanted = ["", "   ", "shadow", " Shadow ", "wake", "STRASSE",
              "no shadow here", "a - b"]
    for old in olds:
        for want in wanted:
            label = L.PointLabel(id=1, class_name="v", pixel_x=0.0,
                                 pixel_y=0.0, lon=0.0, lat=0.0,
                                 description=old)
            importer._describe(label, want)
            out["describe"].append([old, want, label.description])
    return out


def mark_near_cases():
    project, ids = loaded("near")
    chips = [plain_chip(0, GEO, 101.0, 100.0),
             plain_chip(1, GEO, 103.0, 100.0),
             plain_chip(2, PLAIN, 54.0, 50.0),
             plain_chip(3, PLAIN, 300.0, 300.0),
             plain_chip(4, TWIN, 100.0, 100.0)]
    chips[1].earlier = earlier(chips[1], "buoy", ids["geo_b"])
    chips[2].earlier = earlier(chips[2], "vessel", ids["plain_a"])
    chips[2].label_gone = True
    chips[4].earlier = earlier(chips[4], "ignore", None)
    steps = []
    for step in range(4):
        if step == 1:
            project.remove_label(ids["geo_a"])
        if step == 2:
            image = project.images[PLAIN]
            project.add_label("rock", 299.0, 300.0, 0.0, 0.0, image.name,
                              image.group, PLAIN)
        changed = labelled.mark_near(chips, project, 10.0)
        steps.append({"changed": changed,
                      "near": [[near_out(n) for n in c.near] for c in chips],
                      "labelled": [c.labelled_already() for c in chips]})
    return {"project": "near.geolabel", "geo_a": ids["geo_a"],
            "chips": [chip_out(c) for c in mark_near_cases_chips(ids)],
            "steps": steps}


def mark_near_cases_chips(ids):
    chips = [plain_chip(0, GEO, 101.0, 100.0),
             plain_chip(1, GEO, 103.0, 100.0),
             plain_chip(2, PLAIN, 54.0, 50.0),
             plain_chip(3, PLAIN, 300.0, 300.0),
             plain_chip(4, TWIN, 100.0, 100.0)]
    chips[1].earlier = earlier(chips[1], "buoy", ids["geo_b"])
    chips[2].earlier = earlier(chips[2], "vessel", ids["plain_a"])
    chips[2].label_gone = True
    chips[4].earlier = earlier(chips[4], "ignore", None)
    return chips


def main():
    project, ids = loaded()
    (OUT / "labelled.json").write_text(json.dumps({
        "project": "survey.geolabel", **labelled_cases(project),
        "mark_near": mark_near_cases()}, indent=1), encoding="utf-8")
    cases = [import_case("stamped", STAMP, import_chips),
             import_case("unstamped", None, import_chips),
             import_case("random", STAMP, random_chips)]
    (OUT / "import.json").write_text(json.dumps({
        "project": "survey.geolabel", "ids": ids, "cases": cases,
        **description_cases()}, indent=1), encoding="utf-8")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
