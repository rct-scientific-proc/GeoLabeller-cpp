"""Expected results for view/detection_update, written by the Python app's
app/detection/update.py (and the numpy draws it makes).

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_detection_update_fixtures.py

It writes tests/fixtures/detection_update/. The files are committed, so a
C++ test run needs no Python; run this again only when those modules
change.

  cases.json      uniform     numpy's Generator.uniform from seeds, a
                              permutation between (the 32-bit buffer the
                              two share)
                  marks       image_mark: the JSON text hashed and the mark,
                              for image sizes, scales and Display Settings
                  facts       project_facts of project.geolabel (saved here
                              by the Python app and read back) with notes,
                              at two squares; each image's source(), the
                              label counts, and signature() with and
                              without settings (and the text hashed)
                  far         _far, _far_px and keep_away_px
                  background  background_places from seeds
                  plans       plan_update on tables and facts that cover
                              every rule, from seeds: the rows removed and
                              added (places, kinds, ids, splits) exactly
                  apply       two updates of a training set on GeoTIFFs made
                              from recipes (raster_recipes.py) with the real
                              trunk: each plan, what read_rows read (the
                              descriptions in describe_<step>.f32), what
                              apply_update did, the table after, and the
                              file's descriptions (file_<step>.f16)
  project.geolabel            the project the facts are of

Paths of the GeoTIFFs are written with "{SRC}" for the folder they are in.
Every number is written as Python's repr, which reads back exactly.
"""
import hashlib
import json
import os
import sys
import tempfile
import types
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np                                          # noqa: E402
import torch                                                # noqa: E402
from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402

from app import display_settings as D                       # noqa: E402
from app import labels as L                                 # noqa: E402
from app.detection import features as F                     # noqa: E402
from app.detection import trainingset as ts                 # noqa: E402
from app.detection import update as U                       # noqa: E402
from app.detection.detections import Notes                  # noqa: E402
from app.detection.snippet import SnippetSpec               # noqa: E402
import raster_recipes as rr                                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "detection_update"
MODEL = CPP / "models" / "resnet18_trunk.onnx"
WORK = Path(tempfile.mkdtemp(prefix="geolabeller_update_oracle_"))
SRC = WORK / "src"
SRC.mkdir()
SRC_TEXT = SRC.as_posix()

# Fixed identifiers, so a regenerated fixture differs only when the code
# does.
_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid


def tokens(text: str) -> str:
    return text.replace(SRC_TEXT, "{SRC}")


# -- recording what update.py hashes --------------------------------------------

class Recorder:
    """hashlib.sha256 that keeps what it was given."""

    def __init__(self, data=b""):
        self.parts = []
        self._h = hashlib.sha256()
        if data:
            self.update(data)

    def update(self, data):
        self.parts.append(bytes(data))
        self._h.update(data)

    def hexdigest(self):
        return self._h.hexdigest()


def hashed(call):
    """(result, the bytes hashed) of ``call`` run with update.py's hashlib
    recording."""
    made = []

    def sha256(data=b""):
        made.append(Recorder(data))
        return made[-1]

    real = U.hashlib
    U.hashlib = types.SimpleNamespace(sha256=sha256)
    try:
        result = call()
    finally:
        U.hashlib = real
    assert len(made) == 1, len(made)
    return result, b"".join(made[0].parts).decode("utf-8")


# -- numpy's uniform ----------------------------------------------------------------

def uniform_cases():
    out = []
    for seed in (0, 7, 2026):
        rng = np.random.default_rng(seed)
        steps = []
        for low, high, n in ((0.0, 123.5, None), (0.0, 0.0, None),
                             (0.0, 512.0, 7), (-3.25, 10.5, 4)):
            values = rng.uniform(low, high, n)
            steps.append({"uniform": [low, high], "n": n,
                          "values": np.atleast_1d(values).tolist()})
        steps.append({"permutation": 9,
                      "values": rng.permutation(9).tolist()})
        steps.append({"uniform": [0.0, 1.0], "n": 3,
                      "values": rng.uniform(0.0, 1.0, 3).tolist()})
        steps.append({"permutation": 5,
                      "values": rng.permutation(5).tolist()})
        out.append({"seed": seed, "steps": steps})
    return out


# -- marks --------------------------------------------------------------------------

DEFAULT = D.DisplaySettings()
SWAPPED = D.DisplaySettings(bands=(3, 2, 1))
SINGLE = D.DisplaySettings(mode=D.MODE_SINGLE, band=2,
                           stretch=D.Stretch(D.STRETCH_RANGE, 600.0, 3200.0))
BRIGHT = D.DisplaySettings(channels=(
    D.ChannelAdjust(brightness=40, contrast=20, gamma=1.4),
    D.ChannelAdjust(brightness=-10),
    D.ChannelAdjust(hidden=True)))
NO_PALETTE = D.DisplaySettings(palette=False)
PALETTE = D.DisplaySettings(palette=True, bands=(1, 1, 2))
NARROW = D.DisplaySettings(stretch=D.Stretch(D.STRETCH_PERCENTILE, 1.5, 99.5))
UNIT = D.DisplaySettings(stretch=D.Stretch(D.STRETCH_RANGE, 0.0, 1.0),
                         channels=(D.ChannelAdjust(gamma=0.35),
                                   D.ChannelAdjust(contrast=-100),
                                   D.ChannelAdjust(brightness=100)))
DISPLAYS = [None, DEFAULT, SWAPPED, SINGLE, BRIGHT, NO_PALETTE, PALETTE,
            NARROW, UNIT]

SCALES = [(0.5, 0.5), (1 / 3, 2 / 3), (0.1234567894999, 2.0000000005),
          (1e-10, 3.0), (12345.678901234567, 0.0001), (1.0, 1.0),
          (0.8333333335, 0.0000000015), (7.25, 0.4)]
SIZES = [(400, 300), (4096, 3072), (1, 1), (20000, 15000), (37, 4100)]


def mark_cases():
    out = []
    k = 0
    for display in DISPLAYS:
        for _ in range(3):
            width, height = SIZES[k % len(SIZES)]
            scale = SCALES[k % len(SCALES)]
            k += 1
            image = types.SimpleNamespace(original_width=width,
                                          original_height=height)
            mark, text = hashed(lambda: U.image_mark(image, scale, display))
            out.append({"size": [width, height], "scale": list(scale),
                        "display": None if display is None
                        else display.to_dict(),
                        "text": text, "mark": mark})
    return out


# -- facts of a project -------------------------------------------------------------

def utm(pixel, east=583000.0, north=4507000.0):
    return Affine(pixel, 0.0, east, 0.0, -pixel, north)


def build_project():
    p = L.LabelProject()
    p.classes = ["vessel", "buoy", "Schiff \u00fcber 30 m", "it's"]

    def image(path, name, group, width, height, affine=None, epsg=None):
        return p.add_image(path, name, group, width, height, affine=affine,
                           crs=CRS.from_epsg(epsg) if epsg else None)

    def label(img, cls, x, y):
        return p.add_label(cls, x, y, None, None, img.name, img.group,
                           img.path)

    alpha = image("D:/fo/alpha.tif", "alpha", "survey/north", 400, 300,
                  utm(0.5), 32618)
    a1 = label(alpha, "vessel", 101.25, 77.5)
    label(alpha, "buoy", 300.0, 200.0)
    rejected = label(alpha, "vessel", 50.0, 250.0)
    rejected.review = "rejected"
    label(alpha, "", 10.5, 20.5)
    label(alpha, "Schiff \u00fcber 30 m", 390.75, 12.0)
    accepted = label(alpha, "it's", 7.0, 299.0)
    accepted.review = "accepted"

    beta = image("D:/fo/beta.tif", "beta", "survey/south", 640, 480,
                 Affine(0.4, 0.3, 431200.0, 0.3, -0.4, 4582100.0), 32633)
    b1 = label(beta, "vessel", 320.0, 240.0)
    b2 = label(beta, "buoy", 10.0, 10.0)
    p.link_labels(a1.id, b1.id)

    gamma = image("D:/fo/gamma.tif", "gamma", "survey/north/deep", 300, 200,
                  utm(1.0, 584000.0), 32618)
    gamma.hard_negative_source = True

    delta = image("D:/fo/delta.tif", "delta", "survey/south", 256, 256,
                  utm(2.0, 431000.0, 4580000.0), 32633)
    d1 = label(delta, "vessel", 64.0, 64.0)
    d2 = label(delta, "buoy", 128.5, 200.25)

    image("D:/fo/epsilon.tif", "epsilon", "", 500, 400,
          utm(0.25, 585000.0), 32618)
    image("D:/fo/zeta.tif", "zeta", "survey", 100, 100, utm(1.0), 32618)
    eta = image("D:/fo/eta.tif", "eta", "survey", 100, 100)
    label(eta, "vessel", 5.0, 5.0)

    theta = image("D:/fo/theta.tif", "theta", "survey/east", 160, 140,
                  Affine(0.0001, 0.0, 10.0, 0.0, -0.0001, 60.0), 4326)
    label(theta, "buoy", 80.0, 70.0)
    theta.hard_negative_source = True

    image("D:/fo/iota.tif", "iota", "survey", 90, 90)

    brien = image("D:/fo/O'Brien \u00e9t\u00e9.tif", "O'Brien \u00e9t\u00e9",
                  "survey/north", 120, 100, utm(0.3, 583500.0), 32618)
    label(brien, "vessel", 60.0, 50.0)
    label(brien, "vessel", 60.04, 50.0)         # rounds to the same place
    # The class the H5 export reserves, as an import can bring it: kept
    # away from, not learnt.
    label(brien, ts.HARD_NEGATIVE, 10.0, 90.5)

    p.display_settings = {
        "survey/north": D.DisplaySettings(
            bands=(3, 2, 1), channels=(D.ChannelAdjust(brightness=10),
                                       D.ChannelAdjust(),
                                       D.ChannelAdjust(gamma=1.25))),
        "survey/south": SINGLE,
        "survey": NO_PALETTE,
    }
    notes = Notes(imported={b2.id, d1.id, d2.id},
                  ignored={"D:/fo/delta.tif": [(30.5, 40.25), (100.0, 100.0)],
                           "D:/fo/epsilon.tif": [(250.0, 125.0)],
                           "D:/fo/iota.tif": [(1.0, 1.0)]})
    return p, notes


def place_list(places):
    return [[float(x), float(y)] for x, y in places]


def facts_json(facts: U.Facts) -> list:
    out = []
    for f in facts.images:
        out.append({
            "path": tokens(f.path), "name": f.name, "group": f.group,
            "width": f.width, "height": f.height,
            "scale": [float(s) for s in f.scale],
            "display": f.display.to_dict(), "mark": f.mark,
            "complete": bool(f.complete),
            "labels": [[lab.id, lab.object_id, lab.x, lab.y, lab.class_name]
                       for lab in f.labels],
            "others": place_list(f.others),
            "ignored": place_list(f.ignored)})
    return out


def source_json(source) -> dict:
    return {"objects": [[x, y, c] for x, y, c in source.objects],
            "others": place_list(source.others),
            "ignored": place_list(source.ignored),
            "complete": bool(source.complete)}


EXTRA = [24.0, 100, [70, 15, 15], 10.0, 64, 60, 2, True, 8,
         ["vessel", "buoy", "it's"]]
ONE = [0.1]             # a tuple of one: "(0.1,)"


def facts_cases():
    project, notes = build_project()
    path = OUT / "project.geolabel"
    project.save(path)
    loaded = L.LabelProject.load(path)
    D.set_resolver(lambda p: D.resolve(
        loaded.display_settings,
        loaded.images[p].group if p in loaded.images else ""))
    out = {"project": path.name,
           "notes": {"imported": sorted(notes.imported),
                     "ignored": {k: place_list(v)
                                 for k, v in notes.ignored.items()}},
           "specs": []}
    for metres, pixels in ((24.0, 100), (7.5, 64)):
        facts = U.project_facts(loaded, SnippetSpec(metres, pixels), notes)
        plain, plain_text = hashed(lambda: U.signature(facts))
        extra, extra_text = hashed(lambda: U.signature(facts, tuple(EXTRA)))
        one, one_text = hashed(lambda: U.signature(facts, tuple(ONE)))
        out["specs"].append({
            "metres": metres, "pixels": pixels,
            "facts": facts_json(facts), "no_ground": facts.no_ground,
            "label_counts": [[k, v] for k, v in facts.label_counts().items()],
            "sources": [{"all": source_json(f.source()),
                         "taught": source_json(f.source({"vessel"}))}
                        for f in facts.images],
            "signature": {"plain": plain, "plain_text": plain_text,
                          "extra": EXTRA, "with_extra": extra,
                          "extra_text": extra_text,
                          "one": ONE, "with_one": one,
                          "one_text": one_text}})
    D.set_resolver(None)
    return out


# -- tables and facts made by hand ------------------------------------------------

def image_facts(path, width, height, scale, mark, complete, labels=(),
                others=(), ignored=(), name=None, display=DEFAULT):
    return U.ImageFacts(
        path=path, name=name or Path(path).stem, group="g", width=width,
        height=height, scale=tuple(scale), display=display, mark=mark,
        complete=complete,
        labels=[U.FactLabel(i, o, float(x), float(y), c)
                for i, o, x, y, c in labels],
        others=[(float(x), float(y)) for x, y in others],
        ignored=[(float(x), float(y)) for x, y in ignored])


def table_of(classes, sources, rows):
    """rows: (source index, kind, class, x, y, label id, object id, split,
    removed)."""
    return ts.Table(
        classes=list(classes),
        labels=np.array([classes.index(r[2]) for r in rows], np.uint16),
        gt=np.array([r[1] == ts.LABEL for r in rows], bool),
        split=np.array([r[7] for r in rows], np.uint8),
        removed=np.array([r[8] for r in rows], bool),
        label_ids=np.array([r[5] for r in rows], np.int64),
        kinds=np.array([r[1] for r in rows], np.uint8),
        sources=np.array([r[0] for r in rows], np.int32),
        xs=np.array([r[3] for r in rows], np.float64),
        ys=np.array([r[4] for r in rows], np.float64),
        object_ids=[r[6] for r in rows],
        source_paths=[p for p, _m in sources],
        source_marks=[m for _p, m in sources])


def table_json(table: ts.Table) -> dict:
    return {"classes": list(table.classes),
            "labels": table.labels.tolist(), "gt": table.gt.tolist(),
            "split": table.split.tolist(), "removed": table.removed.tolist(),
            "label_ids": table.label_ids.tolist(),
            "kinds": table.kinds.tolist(), "sources": table.sources.tolist(),
            "xs": table.xs.tolist(), "ys": table.ys.tolist(),
            "object_ids": list(table.object_ids),
            "source_paths": [tokens(p) for p in table.source_paths],
            "source_marks": list(table.source_marks),
            "looked": np.asarray(table.looked).tolist()}


def rows_json(rows) -> list:
    return [[tokens(r.path), float(r.x), float(r.y), r.class_name,
             int(r.kind), int(r.split), int(r.label_id), r.object_id]
            for r in rows]


def plan_json(plan: U.Plan) -> dict:
    return {"remove": [int(r) for r in plan.remove], "add": rows_json(plan.add),
            "keep": int(plan.keep), "counts": plan.counts()}


HN = ts.HARD_NEGATIVE
LABEL, BACK, IGN, MIS = ts.LABEL, ts.BACKGROUND, ts.IGNORED, ts.MISTAKE
EMPTY = table_of([HN], [], [])


def rules_case():
    """Every rule at once (see the comment on each row)."""
    a = image_facts(
        "D:/p/a.tif", 600, 500, (0.8, 0.8), "mA", True,
        labels=[(1, "", 100, 100, "car"),
                (2, "", 200.3, 150, "car"),
                (3, "obj-a", 300, 300, "truck"),     # was a car
                (4, "", 50, 400, "car"),             # new
                (5, "", 60.6, 60, "car"),            # moved 0.6
                (6, "obj-b", 450, 100, "truck"),
                (7, "", 250.5, 249.5, "car")],      # moved 0.5 exactly
        others=[(400, 50)],
        ignored=[(500, 450), (500.2, 450.1), (20, 480), (300, 50),
                 (300.2, 50.3)])
    b = image_facts(
        "D:/p/b.tif", 1500, 1200, (0.6, 0.6), "mB2", True,
        labels=[(10, "obj-a", 700, 700, "car"),
                (11, "obj-b", 100, 1000, "truck")])
    c = image_facts("D:/p/c.tif", 800, 800, (1.0, 1.0), "mC", True)
    d = image_facts("D:/p/d.tif", 300, 300, (1.0, 1.0), "mD", False,
                    labels=[(20, "", 150, 150, "car")])
    facts = U.Facts([a, b, c, d])
    sources = [("D:/p/a.tif", "mA"), ("D:/p/b.tif", "mB1"),
               ("D:/p/d.tif", "mD"), ("D:/p/z.tif", "mZ"),
               ("D:/p/c.tif", "mC")]
    classes = ["car", "truck", HN]
    rows = [
        (0, LABEL, "car", 100, 100, 1, "", 0, False),        # kept
        (0, LABEL, "car", 200.0, 150.0, 2, "", 1, False),    # moved 0.3: kept
        (0, LABEL, "car", 200.3, 150.0, 2, "", 0, False),    # a second row
        (0, LABEL, "car", 300, 300, 3, "obj-a", 0, False),   # re-classed
        (0, LABEL, "car", 10, 10, 99, "", 0, False),         # deleted
        (0, LABEL, "car", 60, 60, 5, "", 2, False),          # moved 0.6
        (0, LABEL, "truck", 450, 100, 6, "obj-b", 2, False),  # kept
        (0, IGN, HN, 500.1, 450.4, -1, "", 0, False),        # kept
        (0, IGN, HN, 10, 10, -1, "", 0, False),              # not ignored now
        (0, BACK, HN, 300, 150, -1, "", 0, False),           # far: kept
        (0, BACK, HN, 60, 380, -1, "", 1, False),            # a new label near
        (0, MIS, HN, 550, 250, -1, "", 0, False),            # far: kept
        (0, MIS, HN, 410, 60, -1, "", 0, False),             # a rejected near
        (1, LABEL, "car", 700, 700, 10, "obj-a", 1, False),  # another mark
        (1, BACK, HN, 100, 100, -1, "", 0, False),           # another mark
        (2, BACK, HN, 10, 10, -1, "", 0, False),             # not complete
        (2, LABEL, "car", 150, 150, 20, "", 0, False),       # kept
        (3, LABEL, "car", 5, 5, 30, "", 0, False),           # image gone
        (0, LABEL, "car", 100, 100, 1, "", 0, True),         # removed before
        (4, BACK, HN, 400, 400, -1, "", 0, False),           # kept
        (4, BACK, HN, 100, 700, -1, "", 2, False),           # kept
        (0, IGN, HN, 20.3, 479.8, -1, "", 1, False),         # kept
        (0, BACK, HN, 400, 90, -1, "", 0, False),            # 40.0 down: near
        (0, BACK, HN, 440, 50, -1, "", 0, False),            # 40.0 across: on
                                                             # the line, near
        (0, BACK, HN, 440.0001, 50, -1, "", 0, False),       # just far
        (0, LABEL, "car", 250.0, 250.0, 7, "", 2, False),    # moved 0.5: kept
    ]
    return {"name": "rules", "table": table_of(classes, sources, rows),
            "facts": facts, "pixels": 64, "ratio": 3.0,
            "shares": [0.7, 0.15, 0.15], "seed": 11}


def fresh_case():
    """An empty file: linked objects across images, a crowded image that
    has no room for background, one not fully labelled."""
    a = image_facts(
        "D:/q/one.tif", 1200, 900, (0.9, 0.9), "m1", True,
        labels=[(1, "o1", 100, 100, "car"), (2, "o2", 500, 500, "car"),
                (3, "", 800, 200, "truck"), (4, "", 900, 800, "car"),
                (5, "o3", 50, 850, "truck")])
    b = image_facts(
        "D:/q/two.tif", 700, 700, (1.3, 1.3), "m2", True,
        labels=[(6, "o1", 300, 300, "car"), (7, "o2", 600, 100, "car"),
                (8, "o1", 100, 600, "car")],
        ignored=[(650, 650)])
    crowded = image_facts(
        "D:/q/crowded.tif", 200, 200, (1.0, 1.0), "m3", True,
        labels=[(20 + k, "", 20 + 40 * (k % 5), 20 + 40 * (k // 5), "boat")
                for k in range(25)])
    partial = image_facts(
        "D:/q/partial.tif", 400, 400, (1.0, 1.0), "m4", False,
        labels=[(60, "o3", 200, 200, "truck")], ignored=[(10, 10)])
    facts = U.Facts([crowded, a, partial, b])
    return {"name": "fresh", "table": EMPTY, "facts": facts, "pixels": 64,
            "ratio": 10.0, "shares": [2.0, 1.0, 1.0], "seed": 2026}


def held_case():
    """Background held beyond the image's share: none added there; none
    wanted at all with no ratio, or with no fully labelled image."""
    a = image_facts("D:/r/a.tif", 300, 300, (1.0, 1.0), "mA", True,
                    labels=[(1, "", 150, 150, "car")])
    b = image_facts("D:/r/b.tif", 300, 300, (1.0, 1.0), "mB", True)
    facts = U.Facts([a, b])
    rows = [(0, LABEL, "car", 150, 150, 1, "", 0, False)]
    rows += [(0, BACK, HN, 20 + k, 20, -1, "", 0, False) for k in range(5)]
    rows += [(1, BACK, HN, 250, 20 + k, -1, "", 1, False) for k in range(2)]
    table = table_of(["car", HN], [("D:/r/a.tif", "mA"),
                                   ("D:/r/b.tif", "mB")], rows)
    out = [{"name": "held", "table": table, "facts": facts, "pixels": 32,
            "ratio": 4.0, "shares": [0.7, 0.15, 0.15], "seed": 3},
           {"name": "no_ratio", "table": table, "facts": facts, "pixels": 32,
            "ratio": 0.0, "shares": [0.7, 0.15, 0.15], "seed": 4}]
    partial = U.Facts([image_facts("D:/r/a.tif", 300, 300, (1.0, 1.0), "mA",
                                   False, labels=[(1, "", 150, 150, "car"),
                                                  (2, "", 10, 10, "car")])])
    out.append({"name": "none_complete", "table": table, "facts": partial,
                "pixels": 32, "ratio": 5.0, "shares": [0.7, 0.15, 0.15],
                "seed": 5})
    return out


def relinked_case():
    """Labels linked or unlinked since their rows were cut (2026-12-09,
    python b8e88cd): cut again, so an object's views are in one split."""
    a = image_facts("D:/t/a.tif", 400, 400, (1.0, 1.0), "mA", True,
                    labels=[(1, "o1", 100, 100, "car"),
                            (2, "", 300, 300, "car"),
                            (3, "o2", 200, 50, "car")])
    b = image_facts("D:/t/b.tif", 400, 400, (1.0, 1.0), "mB", True,
                    labels=[(4, "o1", 150, 150, "car"),
                            (5, "o2", 50, 350, "car")])
    rows = [(0, LABEL, "car", 100, 100, 1, "", 0, False),     # linked since
            (0, LABEL, "car", 300, 300, 2, "o9", 1, False),   # unlinked since
            (0, LABEL, "car", 200, 50, 3, "o2", 2, False),    # as it was
            (1, LABEL, "car", 150, 150, 4, "", 2, False),     # linked since
            (1, LABEL, "car", 50, 350, 5, "o2", 2, False)]    # as it was
    table = table_of(["car", HN], [("D:/t/a.tif", "mA"),
                                   ("D:/t/b.tif", "mB")], rows)
    return {"name": "relinked", "table": table, "facts": U.Facts([a, b]),
            "pixels": 32, "ratio": 0.0, "shares": [0.7, 0.15, 0.15],
            "seed": 6}


def facts_of_plan(facts: U.Facts) -> list:
    return facts_json(facts)


def plan_cases():
    out = []
    for case in [rules_case(), fresh_case()] + held_case() + [
            relinked_case()]:
        rng = np.random.default_rng(case["seed"])
        plan = U.plan_update(case["table"], case["facts"], case["pixels"],
                             case["ratio"], case["shares"], rng)
        out.append({"name": case["name"], "table": table_json(case["table"]),
                    "facts": facts_of_plan(case["facts"]),
                    "pixels": case["pixels"], "ratio": case["ratio"],
                    "shares": case["shares"], "seed": case["seed"],
                    "plan": plan_json(plan)})
    return out


def background_cases():
    out = []
    for f, count, pixels, seed in (
            (image_facts("D:/s/big.tif", 2000, 1500, (0.7, 0.65), "m", True,
                         labels=[(1, "", 1000, 700, "car"),
                                 (2, "", 300, 300, "car")],
                         others=[(1500, 1200)]), 95, 100, 8),
            (image_facts("D:/s/small.tif", 300, 250, (1.25, 1.1), "m", True,
                         labels=[(1, "", 150, 120, "car")]), 41, 48, 9),
            (image_facts("D:/s/none.tif", 300, 250, (1.25, 1.1), "m", True),
             0, 48, 10)):
        rng = np.random.default_rng(seed)
        rows = U.background_places(f, count, pixels, rng)
        out.append({"facts": facts_json(U.Facts([f]))[0], "count": count,
                    "pixels": pixels, "seed": seed, "rows": rows_json(rows),
                    "after": float(rng.uniform(0, 1))})
    return out


def far_cases():
    out = {"far": [], "far_px": [], "keep_away": []}
    for xs, ys, nx, ny, distance in (
            ([0.0, 1.0, 2.0, 1.0000001, -1.0], [0.0] * 5, [0.0], [0.0], 1.0),
            ([5.0], [5.0], [], [], 2.0),
            ([], [], [1.0], [1.0], 2.0),
            ([3.0, 4.0, 10.0], [4.0, 3.0, 0.0], [0.0, 10.0], [0.0, 0.5], 5.0),
            ([0.1, 0.3], [0.2, 0.4], [0.0], [0.0], 0.3)):
        out["far"].append({"xs": xs, "ys": ys, "near_x": nx, "near_y": ny,
                           "distance": distance,
                           "far": U._far(xs, ys, nx, ny, distance).tolist()})
    for xs, ys, nx, ny, reach in (
            ([2.0, 0.0, 1.4, 1.5], [0.0, 0.5, 0.35, 0.36], [0.0], [0.0],
             (2.0, 0.5)),
            ([10.0, 13.0], [10.0, 10.0], [], [], (3.0, 3.0)),
            ([100.0, 140.0, 140.1], [50.0, 50.0, 50.0], [100.0], [90.0],
             (40.0, 40.0))):
        out["far_px"].append({"xs": xs, "ys": ys, "near_x": nx, "near_y": ny,
                              "reach": list(reach),
                              "far": U._far_px(xs, ys, nx, ny,
                                               reach).tolist()})
    for width, height, scale, pixels in ((600, 500, (0.8, 0.8), 64),
                                         (333, 777, (0.37, 1.9), 100),
                                         (10, 10, (0.05, 0.05), 48)):
        f = image_facts("D:/k.tif", width, height, scale, "m", True)
        out["keep_away"].append({
            "width": width, "height": height, "scale": list(scale),
            "pixels": pixels, "factors": list(f.factors()),
            "area": f.area(), "reach": list(U.keep_away_px(f, pixels))})
    return out


# -- apply_update on GeoTIFFs -------------------------------------------------------

def noise(seed, mod=256, offset=0):
    return {"kind": "noise", "seed": seed, "mod": mod, "offset": offset}


def north(pixel, east=500000.0, top=4650000.0):
    return [pixel, 0.0, east, 0.0, -pixel, top]


RECIPES = [
    {"name": "scene.tif", "width": 240, "height": 200, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": north(0.5),
     "options": {"tiled": True, "blockxsize": 64, "blockysize": 64},
     "pattern": {"kind": "ramp", "kx": 3, "ky": 5, "kb": 60, "kd": 7,
                 "mod": 256, "offset": 0},
     "patches": [{"bands": [1], "rows": [40, 90], "cols": [100, 160],
                  "value": 250},
                 {"rows": [150, 170], "cols": [20, 60], "value": 10}]},
    {"name": "plain.tif", "width": 200, "height": 160, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": north(1.0),
     "pattern": noise(32)},
    {"name": "nodata.tif", "width": 120, "height": 100, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": north(1.0),
     "nodata": 0, "pattern": {"kind": "constant", "value": 0}},
]

PIXELS = 40
METRES = 24.0
BRIGHTER = D.DisplaySettings(channels=(D.ChannelAdjust(brightness=30),
                                       D.ChannelAdjust(brightness=30),
                                       D.ChannelAdjust(brightness=30)))


def apply_facts(step):
    def mark(width, height, scale, display):
        image = types.SimpleNamespace(original_width=width,
                                      original_height=height)
        return U.image_mark(image, scale, display)

    def one(name, width, height, scale, complete, labels, display=DEFAULT,
            ignored=()):
        path = f"{SRC_TEXT}/{name}"
        return image_facts(path, width, height, scale,
                           mark(width, height, scale, display), complete,
                           labels=labels, ignored=ignored, display=display)

    if step == 1:
        scene = [(1, "", 40.5, 50.25, "car"), (2, "o1", 120, 100, "car"),
                 (3, "", 200.75, 30, "truck"), (4, "", 230, 190, "car")]
        plain_display = DEFAULT
        images = [one("missing.tif", 150, 150, (1.0, 1.0), False,
                      [(8, "", 10, 10, "truck")])]
    else:
        scene = [(1, "", 45.5, 50.25, "car"), (2, "o1", 120, 100, "car"),
                 (3, "", 200.75, 30, "car"), (5, "", 150, 60, "boat")]
        plain_display = BRIGHTER
        images = []
    images += [
        one("scene.tif", 240, 200, (0.83, 0.79), True, scene,
            ignored=[(100, 170)]),
        one("plain.tif", 200, 160, (1.1, 1.1), True, [],
            display=plain_display),
        one("nodata.tif", 120, 100, (1.0, 1.0), True,
            [(7, "", 60, 50, "car")]),
    ]
    images.sort(key=lambda f: f.path)
    return U.Facts(images)


def write_array(name, array, dtype):
    data = np.ascontiguousarray(array, dtype)
    (OUT / name).write_bytes(data.tobytes())
    return {"file": name, "shape": list(data.shape)}


def apply_cases(trunk):
    images = []
    for recipe in RECIPES:
        path = rr.write_image(recipe, SRC)
        images.append({"recipe": recipe, "describe": rr.describe(path)})
    set_path = WORK / "set.h5"
    steps = []
    with ts.TrainingSet(set_path, METRES, PIXELS) as tset:
        for step, seed, ratio in ((1, 5, 2.0), (2, 6, 2.0)):
            facts = apply_facts(step)
            table = tset.table()
            rng = np.random.default_rng(seed)
            shares = (0.7, 0.15, 0.15)
            plan = U.plan_update(table, facts, PIXELS, ratio, shares, rng)
            # What read_rows reads, image by image, as apply_update will.
            groups = {}
            for row in plan.add:
                groups.setdefault(row.path, []).append(row)
            by_path = facts.by_path()
            reads, described = [], []
            for path, rows in groups.items():
                try:
                    chips, desc, ok = U.read_rows(torch, trunk, by_path[path],
                                                  rows, PIXELS)
                except Exception as exc:  # noqa: BLE001 - the missing image
                    reads.append({"path": tokens(path), "error": tokens(str(exc))})
                    continue
                reads.append({
                    "path": tokens(path), "read": ok.tolist(),
                    "chips": [hashlib.sha256(c.tobytes()).hexdigest()
                              for c in chips]})
                described.append(desc)
            told = []
            applied = U.apply_update(
                torch, trunk, tset, plan, facts,
                progress=lambda text, done, total: told.append(
                    [tokens(text), done, total]))
            after = tset.table()
            n = len(after)
            file_features = tset.features(range(n)) if n else np.zeros(
                (0, ts.FEATURES), np.float32)
            file_images = tset.images(range(n)) if n else []
            steps.append({
                "step": step, "seed": seed, "ratio": ratio,
                "shares": list(shares), "facts": facts_json(facts),
                "plan": plan_json(plan), "reads": reads,
                "described": write_array(
                    f"describe_{step}.f32",
                    np.concatenate(described) if described
                    else np.zeros((0, ts.FEATURES)), "<f4"),
                "applied": {"added": applied.added,
                            "removed": applied.removed,
                            "unread": applied.unread,
                            "unreadable": [[name, tokens(why)] for name, why
                                           in applied.unreadable]},
                "progress": told,
                "table": table_json(after),
                "file_features": write_array(f"file_{step}.f16",
                                             file_features, "<f2"),
                "file_images": [hashlib.sha256(c.tobytes()).hexdigest()
                                for c in file_images]})
    return {"images": images, "metres": METRES, "pixels": PIXELS,
            "steps": steps}


def main():
    if F.NETWORK != "resnet18-imagenet-fp16":
        raise SystemExit(f"the Python app's network is {F.NETWORK}")
    OUT.mkdir(parents=True, exist_ok=True)
    trunk = F.load_trunk(torch)
    data = {
        "model_sha256": hashlib.sha256(MODEL.read_bytes()).hexdigest(),
        "network": F.NETWORK,
        "constants": {"same_place_px": U.SAME_PLACE_PX,
                      "keep_away": U.KEEP_AWAY,
                      "background_square": U.BACKGROUND_SQUARE,
                      "per_square": U.PER_SQUARE},
        "uniform": uniform_cases(),
        "marks": mark_cases(),
        "facts": facts_cases(),
        "far": far_cases(),
        "background": background_cases(),
        "plans": plan_cases(),
        "apply": apply_cases(trunk),
    }
    (OUT / "cases.json").write_text(json.dumps(data, indent=1) + "\n",
                                    encoding="utf-8")
    sizes = sum(p.stat().st_size for p in OUT.iterdir())
    print(f"wrote {OUT}: {len(data['marks'])} marks, "
          f"{len(data['plans'])} plans, "
          f"{len(data['apply']['steps'])} update steps, {sizes} bytes")


if __name__ == "__main__":
    main()
