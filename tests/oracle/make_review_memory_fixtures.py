"""Expected results for the old Model Review memory the C++ project keeps
(Project::model_review: core/project_io.cpp, core/project.cpp and
core/reseat.cpp), written by the Python app's app/labels.py and
app/reseat.py.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_review_memory_fixtures.py

It writes tests/fixtures/review_memory/. The files are committed, so a C++
test run needs no Python; run this again only when those modules change.

Projects of formats 5.0 to 5.2 kept the Model Review verdicts in the
project file ("model_review"); 5.3 moved them into the review file. The
app still reads the entry, to move it into the review file when that file
is next opened, and writes it back at every save until then (3.0.0, Ryan:
"Keep them until moved"; 2.9.4 to 2.11.7 never wrote it, so a project
saved before its review file was opened lost it). Until then, Rename
Class renames what the verdicts became, Combine Projects keeps both
projects' entries (the second's label ids shifted as its labels are), and
a re-seat moves the entries of the image with it.

What it writes:
  memory.geolabel     a project with a memory of good and bad entries
  overflow.geolabel   the same with an entry whose label id is infinite
  notalist.geolabel   the same with "model_review" an object
  second.geolabel     a second project with a memory, to combine
  kept.geolabel       memory.geolabel as the app saves it: its memory
                      written back, the format still 5.3
  emptied.geolabel    the same with its memory all moved: no entry
  memory.json         what the app read from each, and what Rename Class,
                      Combine Projects and each re-seat made of the memory
"""
import json
import math
import os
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

from app import labels as L                                 # noqa: E402
from app import reseat as R                                 # noqa: E402
from app.model_review.ledger import Verdict                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "review_memory"
OUT.mkdir(parents=True, exist_ok=True)

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid

UTM18 = CRS.from_epsg(32618)
GEO = "D:/memory/a/Geo.tif"
PLAIN = "D:/memory/b/plain.tif"
GEO_AFFINE = Affine(0.5, 0.0, 500000.0, 0.0, -0.5, 4650000.0)


def num(value):
    value = float(value)
    if math.isnan(value):
        return "nan"
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    return value


def verdict_out(v):
    return {"image": v.image, "pixel_x": num(v.pixel_x),
            "pixel_y": num(v.pixel_y), "predicted": v.predicted,
            "score": num(v.score), "became": v.became, "source": v.source,
            "label_id": v.label_id, "by": v.by, "at": v.at,
            "group": v.group,
            "label_x": None if v.label_x is None else num(v.label_x),
            "label_y": None if v.label_y is None else num(v.label_y)}


def memory_out(project):
    return [verdict_out(v) for v in project.model_review]


def entry(image, x, y, became="vessel", label_id=None, group="north", **more):
    return Verdict(image=image, pixel_x=x, pixel_y=y, predicted="vessel",
                   score=0.875, became=became, source="round1.json",
                   label_id=label_id, by="Ann", at="2026-10-01T09:00:00Z",
                   group=group, **more).to_dict()


def project_of(labels):
    """Two images, one georeferenced, and labels on them."""
    project = L.LabelProject()
    project.classes = ["vessel", "buoy"]
    project.add_image(GEO, "Geo", "north", 400, 300, affine=GEO_AFFINE,
                      crs=UTM18)
    project.add_image(PLAIN, "plain", "south", 200, 100)
    for path, cls, x, y in labels:
        image = project.images[path]
        label = project.add_label(cls, x, y, 0.0, 0.0, image.name,
                                  image.group, path)
        place = image.pixel_to_latlon(x, y)
        if place is not None:
            label.lat, label.lon = place
    return project


def saved(project, name, memory):
    """Saved as the app saves (5.3: no memory of its own), the memory
    then put in as formats 5.0 to 5.2 kept it."""
    path = OUT / f"{name}.geolabel"
    project.save(path)
    data = json.loads(path.read_text(encoding="utf-8"))
    data["model_review"] = memory
    path.write_text(json.dumps(data, indent=2), encoding="utf-8")
    return path


FIRST_LABELS = [(GEO, "vessel", 100.0, 60.0), (GEO, "vessel", 20.0, 30.0),
                (GEO, "buoy", 390.5, 290.25), (PLAIN, "buoy", 50.0, 40.0)]
FIRST_MEMORY = [
    entry("Geo.tif", 100.0, 60.0, label_id=1),
    entry("geo.TIF", 20.5, 30.25, became="ignore"),       # the same image
    entry("D:\\other\\Geo.tif", 390.5, 290.25, became="buoy", label_id=3,
          label_x=390.5, label_y=290.25),                 # a path: its name
    entry("plain.tif", 50.0, 40.0, became="buoy", label_id=4, group="south"),
    entry("gone.tif", 5.0, 5.0, label_id=99, group=""),
    entry("Geo.tif", -3.0, 310.0, became="buoy"),         # off the image
    entry("Geo.tif", 7.25, 8.5, became="kelp", label_id=2),
    # What the reader leaves out, or reads as it can.
    "not an entry", 12, None, ["Geo.tif", 1, 2],
    {"image": "Geo.tif"},
    {"image": "Geo.tif", "x": "12.5", "y": 3, "predicted": 7,
     "score": "0.5", "became": "vessel", "label_id": 2.0},
    {"image": "Geo.tif", "x": 1, "y": 2, "predicted": "v", "score": 1,
     "became": "vessel", "label_id": "5"},
    {"image": "Geo.tif", "x": 1, "y": 2, "predicted": "v", "score": 1,
     "became": "vessel", "label_id": True},
]
SECOND_LABELS = [(GEO, "vessel", 200.0, 100.0), (PLAIN, "rock", 10.0, 10.0),
                 (GEO, "vessel", 5.0, 5.0)]
SECOND_MEMORY = [
    entry("Geo.tif", 200.0, 100.0, label_id=1),
    entry("plain.tif", 10.0, 10.0, became="rock", label_id=2,
          group="south"),
    entry("Geo.tif", 60.0, 70.0, became="ignore"),
    entry("Geo.tif", 5.0, 5.0, label_id=3, label_x=5.0, label_y=5.0),
]


def load_cases():
    out = {}
    path = saved(project_of(FIRST_LABELS), "memory", FIRST_MEMORY)
    out["memory"] = {"file": path.name,
                     "memory": memory_out(L.LabelProject.load(path))}
    # An infinite label id: OverflowError, which the reader answers.
    data = json.loads(path.read_text(encoding="utf-8"))
    data["model_review"] = FIRST_MEMORY[:2] + [
        dict(entry("Geo.tif", 1.0, 2.0), label_id=float("inf"))]
    bad = OUT / "overflow.geolabel"
    bad.write_text(json.dumps(data, indent=2), encoding="utf-8")
    try:
        L.LabelProject.load(bad)
        raise SystemExit("an infinite label id was read")
    except L.ProjectFileError as exc:
        out["overflow"] = {"file": bad.name, "error": str(exc)}
    # Not a list: no memory.
    data["model_review"] = {"0": FIRST_MEMORY[0]}
    other = OUT / "notalist.geolabel"
    other.write_text(json.dumps(data, indent=2), encoding="utf-8")
    out["notalist"] = {"file": other.name,
                       "memory": memory_out(L.LabelProject.load(other))}
    # Saved again: the memory written back, as read (3.0.0) - and once
    # all of it has moved, no entry at all.
    project = L.LabelProject.load(path)
    kept = OUT / "kept.geolabel"
    project.save(kept)
    data = json.loads(kept.read_text(encoding="utf-8"))
    out["kept"] = {"file": kept.name, "version": data["version"],
                   "keys": list(data),
                   "memory": memory_out(L.LabelProject.load(kept))}
    project.model_review = []
    emptied = OUT / "emptied.geolabel"
    project.save(emptied)
    out["emptied"] = {"file": emptied.name, "keys": list(json.loads(
        emptied.read_text(encoding="utf-8")))}
    return out


def rename_cases():
    project = L.LabelProject.load(OUT / "memory.geolabel")
    out = []
    for old, new in [("vessel", "ship"), ("ignore", "x"), ("kelp", "y"),
                     ("buoy", "ship"), ("ship", ""), ("ship", "ship")]:
        count = project.rename_class(old, new)
        out.append({"old": old, "new": new, "count": count,
                    "classes": list(project.classes),
                    "memory": memory_out(project)})
    return out


def combine_case():
    first = L.LabelProject.load(OUT / "memory.geolabel")
    path = saved(project_of(SECOND_LABELS), "second", SECOND_MEMORY)
    second = L.LabelProject.load(path)
    combined = L.combine_projects(first, second)
    # Neither input changed.
    assert memory_out(first) == memory_out(
        L.LabelProject.load(OUT / "memory.geolabel"))
    return {"first": "memory.geolabel", "second": path.name,
            "memory": memory_out(combined),
            "second_memory": memory_out(second)}


def header_json(width, height, affine):
    return {"width": width, "height": height,
            "affine": None if affine is None else list(affine)[:6],
            "epsg": 32618 if affine is not None else None}


def reseat_cases():
    out = []
    shifted = Affine(0.5, 0.0, 500000.0 + 30 * 0.5, 0.0, -0.5,
                     4650000.0 - 20 * 0.5)
    for name, path, header, decline in [
            ("shift", GEO, header_json(360, 270, shifted), False),
            ("regrid", GEO, header_json(200, 150, Affine(
                1.0, 0.0, 500000.0, 0.0, -1.0, 4650000.0)), False),
            ("regrid declined", GEO, header_json(200, 150, Affine(
                1.0, 0.0, 500000.0, 0.0, -1.0, 4650000.0)), True),
            ("turned", GEO, header_json(400, 300, Affine(
                0.0, 0.5, 500000.0, 0.5, 0.0, 4650000.0)), False),
            ("same", GEO, header_json(400, 300, GEO_AFFINE), False),
            ("plain smaller", PLAIN, header_json(180, 90, None), False),
            ("no file", GEO, None, False)]:
        project = L.LabelProject.load(OUT / "memory.geolabel")
        image = project.images[path]
        made = None if header is None else R.header_of(
            header["width"], header["height"],
            None if header["affine"] is None else Affine(*header["affine"]),
            None if header["epsg"] is None else CRS.from_epsg(header["epsg"]))
        p = R.plan(image, made)
        if decline:
            p.decline()
        R.apply(project, p)
        out.append({"name": name, "path": path, "header": header,
                    "decline": decline, "kind": p.kind,
                    "memory_moved": p.memory_moved,
                    "describe": p.describe(), "memory": memory_out(project)})
    return out


def main():
    cases = {"load": load_cases(), "rename": rename_cases(),
             "combine": combine_case(), "reseat": reseat_cases()}
    (OUT / "memory.json").write_text(json.dumps(cases, indent=1),
                                     encoding="utf-8")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
