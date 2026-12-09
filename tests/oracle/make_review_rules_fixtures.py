"""Expected results for the C++ Model Review rules (core/review_rules.h),
the class order (core/class_order.h) and Auto-center
(core/review_centering.h), written by the Python app's
app/model_review/window.py, detail.py, class_order.py and centering.py.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_review_rules_fixtures.py

It writes tests/fixtures/review_rules/. The files are committed, so a C++
test run needs no Python; run this again only when those modules change.

The window's methods are the window's own, called on a stand-in for the
window that has what they read (the spin boxes' values, the chips, the
borrowed set) and does nothing for what they draw: _migrate_memory,
refresh_earlier, _seat, _at_its_place, _note_places, _write_outcomes,
_place_labels, record_outcomes and rename_verdicts run as the app runs
them.

What it writes:
  standing.json     chips of every standing: pending, effective_verdict,
                    _passes for each Show: entry, standing_of
  iso.json          datetime.fromisoformat on texts, as an instant
                    (microseconds from 0001-01-01 UTC) or null; and
                    _made_after on labels and notes
  seat.json         _seat on chips against a project's labels, with
                    _at_its_place's answer; _migrate_memory's pairing,
                    with the entry each note came from and the entries the
                    file holds already (3.0.0)
  session.json      a review session as data: a project with an old
                    memory, a review file, and steps (open, map edits,
                    verdicts, import, rename, an image removed) with the
                    chips, the borrowed set, the file's bytes and the
                    project after each; and the memory after the open's
                    write - the entries the file then holds gone (3.0.0,
                    "Keep them until moved")
  session*.geolabel    its project, as opened and after an import or
                       a rename (the review file is in session.json)
  measure.json      length_text on a georeferenced image, a plain one, none
  class_order.json  ordered, load_order on stored texts, save_order,
                    with_rename
  centering.json    numpy sums and medians, smoothed and anomaly_weights
                    (FNV-1a of their float32 bytes), find_centre
"""
import json
import math
import os
import random
import struct
import sys
import tempfile
import types
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app, beside this repository (or beside the checkout a
# worktree under .worktrees/ belongs to).
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402

from app import identity                                    # noqa: E402
from app import labels as L                                 # noqa: E402
from app.model_review import (centering, class_order,       # noqa: E402
                              detail, importer, labelled, source)
from app.model_review import window as W                    # noqa: E402
from app.model_review.ledger import Verdict                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "review_rules"
OUT.mkdir(parents=True, exist_ok=True)

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid

STAMP = {"by": "Tester", "at": "2026-12-08T10:00:00Z"}
identity.stamp = lambda user=None: dict(STAMP)

rng = random.Random(20261208)
GEO = "D:/survey/a/geo.tif"
PLAIN = "D:/survey/b/plain.tif"
TWIN = "D:/survey/c/geo.tif"
GONE = "D:/survey/z/gone.tif"
GROUPS = {GEO: "north", PLAIN: "south", TWIN: "east", GONE: ""}
REACH = labelled.default_distance()
CHIP_PX = 64
TOLERANCE = 8
LABELLED_PX = 10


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


def plain_chip(key, path, x, y, predicted="vessel", **more):
    chip = source.Chip(key=key, image_path=path,
                       image_name=path.rsplit("/", 1)[-1],
                       group=GROUPS.get(path, ""), pixel_x=x, pixel_y=y,
                       predicted=predicted, score=0.875, image_width=1000,
                       image_height=800, source_x=x, source_y=y, anchor_x=x,
                       anchor_y=y, file_x=x, file_y=y)
    for name, value in more.items():
        setattr(chip, name, value)
    return chip


def note_for(chip, became, label_id, **more):
    note = Verdict(image=chip.image_name, pixel_x=chip.source_x,
                   pixel_y=chip.source_y, predicted=chip.predicted,
                   score=chip.score, became=became, label_id=label_id,
                   by="Ann", at="2026-11-01T09:00:00Z", group=chip.group)
    for name, value in more.items():
        setattr(note, name, value)
    return note


# -- the window, standing in ---------------------------------------------------------

class Spin:
    def __init__(self, value):
        self._value = value

    def value(self):
        return self._value


_near_changed = []
_mark_near = labelled.mark_near


def _recording_mark_near(chips, project, radius):
    changed = _mark_near(chips, project, radius)
    _near_changed.append(changed)
    return changed


W.labelled.mark_near = _recording_mark_near


def stand_in(project, path=None, chips=(), name="review.json"):
    s = types.SimpleNamespace()
    s._project = lambda: project
    s._path = str(path) if path else ""
    s._source = name
    s._chips = list(chips)
    s._by_key = {c.key: c for c in s._chips}
    s._borrowed = set()
    s._write_failed = False
    s._misplaced_said = False
    s._suggestions = {}
    s._note = ""
    s._said = []
    s._notes = []
    s._page_start = 0
    s._reference_dirty = False
    s.tolerance_spin = Spin(TOLERANCE)
    s.chip_spin = Spin(CHIP_PX)
    s.labelled_spin = Spin(LABELLED_PX)
    s._say = s._said.append
    s.note = s._notes.append
    s._memory_moved = []
    s.memory_moved = types.SimpleNamespace(
        emit=lambda: s._memory_moved.append(True))
    s.listed_keys = lambda: []
    s._listed_chips = lambda: []
    for name_ in ("_fill_filter", "_rebuild", "_refresh_cells",
                  "_show_counts", "_fill_suggested_filter"):
        setattr(s, name_, lambda: None)
    s._reload = lambda chip: None
    for name_ in ("_seat", "_at_its_place", "_image_of", "_migrate_memory",
                  "_note_places", "_write_outcomes", "_place_labels",
                  "record_outcomes", "rename_verdicts", "refresh_earlier",
                  "_landing"):
        setattr(s, name_, types.MethodType(
            getattr(W.ModelReviewWindow, name_), s))
    return s


def refresh(s):
    """refresh_earlier, and what came of it as the C++ reports it."""
    s._note = ""
    _near_changed.clear()
    placed = {c.key: (c.pixel_x, c.pixel_y) for c in s._chips}
    before = [(c.key, c.reviewed_before(), c.verdict) for c in s._chips]
    images = s._project().images
    before = [b for b, c in zip(before, s._chips) if c.image_path in images]
    s.refresh_earlier()
    after = [(c.key, c.reviewed_before(), c.verdict) for c in s._chips]
    return {"note": s._note,
            "moved": [c.key for c in s._chips
                      if (c.pixel_x, c.pixel_y) != placed[c.key]],
            "near_changed": _near_changed[-1],
            "standing_changed": before != after}


# -- standings ---------------------------------------------------------------------

STANDINGS = [None, "", "reviewed", "changed", "already", "labelled:vessel",
             "labelled:ignore", "labelled:buoy", "labelled:", "todo",
             "labelled", "ignored", "other"]


def standing_cases():
    out = []
    key = 0
    near = labelled.Near(7, "buoy", 12.0, 10.0, 2.0)
    for verdict in (None, "vessel", "ignore", "buoy"):
        for became in (None, "vessel", "ignore", "buoy"):
            for gone in (False, True):
                for has_near in (False, True):
                    for as_new in (False, True):
                        for moved in (False, True):
                            chip = plain_chip(key, GEO, 10.0, 10.0,
                                              verdict=verdict,
                                              as_new=as_new)
                            key += 1
                            if became is not None:
                                chip.earlier = note_for(chip, became, 5)
                                chip.label_gone = gone
                            elif gone:
                                continue
                            if has_near:
                                chip.near = [near]
                            if moved:
                                chip.pixel_x += 1.5
                            out.append({
                                "chip": chip_out(chip),
                                "pending": W.pending(chip),
                                "effective": W.effective_verdict(chip),
                                "passes": [W._passes(chip, s)
                                           for s in STANDINGS],
                                "standing_of": detail.standing_of(chip)})
    return {"standings": STANDINGS, "chips": out}


# -- times ---------------------------------------------------------------------------

ISO_TEXTS = [
    "2026-10-27T10:00:00Z", "2026-10-27T10:00:00+00:00",
    "2026-10-27T10:00:00", "2026-10-27 10:00:00", "2026-10-27",
    "20261027", "20261027T100000", "2026-10-27T10", "2026-10-27T1000",
    "2026-10-27T10:00", "2026-10-27T10:00:00.5", "2026-10-27T10:00:00.123",
    "2026-10-27T10:00:00.123456", "2026-10-27T10:00:00.1234567",
    "2026-10-27T10:00:00,5", "2026-10-27T10:00:00.", "2026-10-27T24:00:00",
    "2026-12-31T24:00", "2026-10-27T24:00:01", "2026-10-27T23:59:60",
    "2026-10-27T10:00:00+05:30", "2026-10-27T10:00:00-0800",
    "2026-10-27T10:00:00+05", "2026-10-27T10:00:00+24:00",
    "2026-10-27T10:00:00+23:59:59.999999", "2026-10-27T10:00:00z",
    "2026-10-27T10:00:00 Z", "2026-W43-2", "2026W432", "2026-W43",
    "2026-W53-1", "2020-W53-7T12:00", "2026-W00-1", "2026-W43-8",
    "2026-02-29", "2024-02-29T00:00", "2026-13-01", "2026-00-10",
    "0001-01-01T00:00:00", "0001-01-01T00:00:00+01:00",
    "9999-12-31T23:59:59.999999", "9999-12-31T23:59:59-01:00",
    "", "x", "2026", "2026-1-1", "2026-10-27T", "2026-10-27TT10:00",
    "2026-10-27T10:00:00Zjunk", "2026-10-27X10:00", "2026-10-27\u00d710:00",
    "\uff12\uff10\uff12\uff16-10-27", "2026-10-27T1:00", "2026-10-2710:00",
    "2026-10-27T10:00:00.12345678901", "2026-10-27T10:00:00+0530",
    "2026-10-27T10:00:00+05:3", "2026-10-27T10:00:00-00:00",
    "2026-10-27T10:00:00+00:00:00.5", "2026-10-27T10:0000",
    "2026-10-27T10:00:00.000Z", "2026-10-27T10:00:00.5+01:00",
    "2026-10-27t10:00:00", " 2026-10-27", "2026-10-27 ",
    "2026-10-27T10:00:00+1:00", "2026W43", "2026-W432", "2026W43-2",
    "2026-1027", "202610-27", "2026-10-27T10:00:00.123+05:30:15",
    "2026-10-27T10:00:00\u00b9", "2026-10-27T10:00+01",
]


# Texts that tell CPython's C parser (Modules/_datetimemodule.c, the one
# the app runs) from Lib/_pydatetime.py: the two differ, and the C++
# follows the C.
import _datetime                                            # noqa: E402
import datetime as _dt                                      # noqa: E402
assert _dt.datetime is _datetime.datetime, "the C parser, as the app runs it"

ISO_C_TEXTS = [
    "2026-10-27T", "2026-10-27 ", "20261027T", "2026-W432", "2026W43T",
    "2026-10-27T10:00:00 Z", "2026-10-27T10:00:00xZ",
    "2026-10-27T10:00:00x+05:00", "2026-10-27T10:00:00.+05:00",
    "2026-10-27T10:00:00.", "2026-10-27T10:00:00.Z", "2026-10-27T10.+05",
    "2026-10-27T10x+05", "2026-10-27T10:+05", "2026-10-27T10::+05",
    "2026-10-27T10:00:00:+05", "2026-10-27T100000123",
    "2026-10-27T10:00:00.1234567x+05", "2026-10-27T10:00:00.1234567xZ",
    "2026-10-27T10:00:00.12x45", "2026-10-27T10:00:00\x00",
    "2026-10-27T10:00:00\x00+05", "2026-10-27T10:00:00Z\x00",
    "2026-10-27T10:00:00.5\x00", "2026-10-27\u00e910:00",
    "2026-10-27\u20ac10:00", "2026-10-27\U0001F60010:00",
    "2026-10-27\u00e9", "2026-10-27T10:00+00:00:00.5",
    "2026-10-27T10:00-00:00:00.5", "2026-10-27T10:00+16:80",
    "2026-10-27T10:00+04019762", "2026-10-27T10:00+23:59:59.999999",
    "2026-10-27T10:00+23:99:99", "2026-10-27T10:00+24",
    "2026-10-27T10:00-17:60:00.153", "2026-01-00T24:00",
    "2026-12-00T24:00", "0000-12-31T24:00", "0000-01-31T24:00",
    "2026-00-00T24:00", "2026-00-05T24:00", "9999-12-31T24:00",
    "2024-02-29T24:00", "2026-02-29T24:00", "2026-01-00T24:01",
    "9999-W52-5", "9999-W52-6", "0001-W01-1", "2026-W53", "2020-W53-7",
    "2015-W53", "2026-W00", "2026-W01-0", "2026-W01-8", "2026-W01-",
    "2026W011T10", "2026W0110", "2026W01100000", "2026W011100000",
]


def iso_fuzz(r):
    """A near-valid text: each date form, a separator, each time form, a
    zone, and now and then a character put in, taken out or changed."""
    def two(lo, hi):
        return "%02d" % r.randint(lo, hi)

    def digits(lo, hi):
        return "".join(r.choice("0123456789") for _ in range(r.randint(lo, hi)))

    def mutate(text):
        chars = list(text)
        pool = list("0123456789") * 3 + list("-:.,WTZ+ x") + [
            "\u00e9", "\x00", "\u0661", "\u20ac", "\U0001F600"]
        for _ in range(r.randint(1, 3)):
            op = r.randrange(3)
            at = r.randint(0, len(chars))
            if op == 0:
                chars.insert(at, r.choice(pool))
            elif chars:
                at = min(at, len(chars) - 1)
                if op == 1:
                    del chars[at]
                else:
                    chars[at] = r.choice(pool)
        return "".join(chars)

    year = r.choice(["0000", "0001", "2026", "2024", "2015", "2020", "9999",
                     "%04d" % r.randint(0, 9999)])
    kind = r.randrange(6)
    if kind == 0:
        date = year + "-" + two(0, 13) + "-" + two(0, 32)
    elif kind == 1:
        date = year + two(0, 13) + two(0, 32)
    elif kind == 2:
        date = year + "-W" + two(0, 54)
    elif kind == 3:
        date = year + "W" + two(0, 54)
    elif kind == 4:
        date = year + "-W" + two(0, 54) + "-" + str(r.randint(0, 9))
    else:
        date = year + "W" + two(0, 54) + str(r.randint(0, 9))
    if r.random() < 0.15:
        return mutate(date)
    sep = r.choice(["T", "T", "T", " ", "x", "-", "2", "\u00e9", "\x00",
                    "W", ":", "\u20ac", "\U0001F600"])
    h = two(0, 25) if r.random() < 0.9 else "24"
    m = two(0, 60) if r.random() < 0.8 else "00"
    s = two(0, 61) if r.random() < 0.8 else "00"
    form = r.randrange(7)
    clock = [h, h + m, h + ":" + m, h + m + s, h + ":" + m + ":" + s,
             h + ":" + m + ":" + s + r.choice(".,") + digits(0, 9),
             h + m + s + r.choice([".", ",", ""]) + digits(0, 9)][form]
    zone = ""
    z = r.randrange(8)
    if z == 1:
        zone = "Z"
    elif z >= 2:
        sign = r.choice("+-")
        th = two(0, 25)
        tm = two(0, 60) if r.random() < 0.7 else "00"
        ts = two(0, 60) if r.random() < 0.6 else "00"
        zone = sign + [th, th + tm, th + ":" + tm, th + tm + ts,
                       th + ":" + tm + ":" + ts,
                       th + ":" + tm + ":" + ts + "." + digits(0, 8)][r.randrange(6)]
        if r.random() < 0.15:
            zone = sign + "00:00:00." + digits(1, 6)
    text = date + sep + clock + zone
    if r.random() < 0.1:
        text = date + sep
    if r.random() < 0.35:
        text = mutate(text)
    return text


def iso_instant(text):
    from datetime import datetime, timezone, timedelta
    try:
        t = datetime.fromisoformat(text)
    except (TypeError, ValueError):
        return None
    if t.tzinfo is None:
        t = t.replace(tzinfo=timezone.utc)
    origin = datetime(1, 1, 1, tzinfo=timezone.utc)
    return (t - origin) // timedelta(microseconds=1)


def iso_cases():
    texts = list(ISO_TEXTS)
    # Each valid one cut short and with a character changed.
    for text in ISO_TEXTS[:14]:
        for at in range(len(text)):
            texts.append(text[:at])
            texts.append(text[:at] + rng.choice("0189:-T. +Z") + text[at + 1:])
    texts += ISO_C_TEXTS
    fuzz = random.Random(15)
    texts += [iso_fuzz(fuzz) for _ in range(6000)]
    out = [[text, iso_instant(text)] for text in texts]
    made = []
    for created in ["2026-11-01T09:00:00Z", "2026-11-01T09:00:01Z",
                    "2026-11-01T08:59:59Z", "2026-11-01T10:00:00+01:00",
                    "2026-11-01T10:00:01+01:00", "2026-11-01T09:00:00",
                    "2026-11-01", "garbage", "", None]:
        for at in ["2026-11-01T09:00:00Z", "2026-11-01T09:00:00",
                   "2026-11-01T09:00:00-00:30", "", "garbage"]:
            for shape in ("created", "no at", "no created", "none"):
                label = L.PointLabel(id=1, class_name="v", pixel_x=0.0,
                                     pixel_y=0.0, lon=0.0, lat=0.0)
                if shape == "created":
                    entry = {"by": "Ann"}
                    if created is not None:
                        entry["at"] = created
                    label.attribution["created"] = entry
                elif shape == "no at":
                    label.attribution["created"] = {"by": "Ann"}
                elif shape == "no created":
                    label.attribution["class"] = {"by": "Ann",
                                                  "at": created or ""}
                note = Verdict(image="a.tif", pixel_x=0.0, pixel_y=0.0,
                               predicted="v", score=0.0, became="v", at=at)
                made.append({"attribution": label.attribution, "at": at,
                             "after": W._made_after(label, note)})
    return {"instants": out, "made_after": made}


# -- the project of the seat and the session -----------------------------------------

def survey(memory=()):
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
    return project


def add(project, path, cls, x, y, created=None, description=""):
    image = project.images[path]
    label = project.add_label(cls, x, y, 0.0, 0.0, image.name, image.group,
                              path, description=description)
    if created is not None:
        label.attribution["created"] = {"by": "Ann", "at": created}
    return label.id


def saved(project, name, memory=()):
    """The project as its file gives it back - positions are kept as
    fractions of the image - with an old review memory put in as formats
    5.0 to 5.2 kept it."""
    path = OUT / f"{name}.geolabel"
    project.save(path)
    if memory:
        data = json.loads(path.read_text(encoding="utf-8"))
        data["model_review"] = [v.to_dict() for v in memory]
        path.write_text(json.dumps(data, indent=2), encoding="utf-8")
    return L.LabelProject.load(path)


def seat_cases():
    project = survey()
    lab = []
    times = ["2026-10-01T00:00:00Z", "2026-11-01T09:00:00Z",
             "2026-12-01T00:00:00Z", None]
    for i in range(60):
        path = rng.choice([GEO, GEO, PLAIN, TWIN])
        x = rng.choice([100.0, 100.25, rng.uniform(0, 999)])
        y = rng.choice([100.0, rng.uniform(0, 799)])
        lab.append((path, add(project, path, rng.choice(["vessel", "buoy"]),
                              x, y, rng.choice(times))))
    project = saved(project, "seat")
    s = stand_in(project)
    labels = {lid: (path, project.get_label_by_id(lid)[1])
              for path, lid in lab}
    cases = []
    for key in range(150):
        lid = rng.choice(list(labels) + [None, 9999])
        if lid in labels:
            path, label = labels[lid]
            x = label.pixel_x + rng.choice([0.0, 3.0, 9.9, 40.0, 70.0,
                                            rng.uniform(-80, 80)])
            y = label.pixel_y + rng.choice([0.0, 2.0, rng.uniform(-80, 80)])
            path = rng.choice([path, path, path, GEO, TWIN])
            became = rng.choice([label.class_name, label.class_name,
                                 "rock", "ignore"])
        else:
            path = rng.choice([GEO, PLAIN])
            x, y = rng.uniform(0, 500), rng.uniform(0, 400)
            became = rng.choice(["vessel", "ignore"])
        chip = plain_chip(key, path, x, y)
        if rng.random() < 0.9:
            note = note_for(chip, became, lid)
            note.at = rng.choice(["2026-11-01T09:00:00Z", "", "bad"])
            if rng.random() < 0.6 and lid in labels:
                where = labels[lid][1]
                note.label_x = where.pixel_x + rng.choice(
                    [0.0, 5.0, 10.0, 10.5, 30.0])
                note.label_y = where.pixel_y
            elif rng.random() < 0.2:
                note.label_x = rng.uniform(0, 500)
                note.label_y = rng.uniform(0, 400)
            chip.earlier = note
            chip.label_gone = rng.random() < 0.15
        chip.verdict = rng.choice([None, None, became, "vessel", "ignore"])
        if rng.random() < 0.3:
            chip.held = rng.choice([lid, None, 9999])
        if rng.random() < 0.3:
            chip.pixel_x += rng.choice([1.5, -20.0])
        if rng.random() < 0.2:
            s._borrowed.add(key)
        borrowed_before = key in s._borrowed
        before = chip_out(chip)
        at_place = None
        if chip.earlier is not None and lid in labels:
            at_place = s._at_its_place(chip, labels[lid][1], REACH)
        s._seat(chip, project, REACH)
        cases.append({"before": before, "borrowed_before": borrowed_before,
                      "at_its_place": at_place, "after": chip_out(chip),
                      "borrowed_after": key in s._borrowed})
    return {"project": "seat.geolabel", "reach": REACH, "chip_px": CHIP_PX,
            "cases": cases, "migrate": migrate_cases()}


def migrate_cases():
    out = []
    names = ["geo.tif", "GEO.TIF", "plain.tif", "other.tif"]
    for trial in range(3):
        memory = []
        for i in range(50):
            memory.append(Verdict(
                image=rng.choice(names),
                pixel_x=rng.choice([100.0, 104.0, rng.uniform(0, 300)]),
                pixel_y=rng.choice([100.0, rng.uniform(0, 300)]),
                predicted=rng.choice(["vessel", "buoy"]), score=rng.random(),
                became=rng.choice(["vessel", "buoy", "ignore"]),
                source="old.json",
                label_id=rng.choice([None, rng.randint(1, 60)]),
                by=rng.choice(["", "Ann"]), at=rng.choice(["", "t"]),
                group=rng.choice(["", "north", "south", "east"])))
        chips = []
        for key in range(40):
            near = rng.choice(memory)
            path = rng.choice([GEO, PLAIN, TWIN])
            x = near.pixel_x + rng.choice([0.0, 2.0, 7.9, 8.0, 12.0])
            y = near.pixel_y + rng.choice([0.0, -3.0])
            chip = plain_chip(key * 3 % 41, path, x, y,
                              rng.choice(["vessel", "buoy"]))
            if rng.random() < 0.15:
                chip.earlier = note_for(chip, "vessel", 1)
            chips.append(chip)
        out.append(migrate_case(memory, chips))
    out.append(migrate_case(*held_case()))
    return out


def migrate_case(memory, chips):
    before = [chip_out(c) for c in chips]
    s = stand_in(types.SimpleNamespace(model_review=memory), chips=chips)
    moved = s._migrate_memory(chips, s._project())
    where = {id(v): i for i, v in enumerate(memory)}
    return {"tolerance": TOLERANCE,
            "memory": [verdict_out(v) for v in memory],
            "chips": before,
            "moved": [[k, verdict_out(v)] for k, v in moved.items()],
            "moving": [[k, where[id(v)]] for k, v in s._moving.items()],
            "held": [where[id(v)] for v in s._moved_before],
            "after": [chip_out(c) for c in chips]}


def held_case():
    """Chips the file has notes on, and entries that say the same - the
    memory of a project not saved after it moved - or not quite (3.0.0)."""
    memory, chips = [], []

    def entry(x, became="vessel", label_id=1, by="Ann",
              at="2026-11-01T09:00:00Z", **more):
        memory.append(Verdict(
            image="geo.tif", pixel_x=x, pixel_y=100.0, predicted="vessel",
            score=0.5, became=became, source="old.json", label_id=label_id,
            by=by, at=at, group=more.pop("group", "north"), **more))

    def chip(key, x, **note):
        c = plain_chip(key, GEO, x, 100.0)
        c.earlier = note_for(c, **{"became": "vessel", "label_id": 1,
                                   **note})
        chips.append(c)

    entry(100.0)                                # held
    chip(0, 100.0)
    entry(200.0, at="2026-12-01T00:00:00Z")     # another time: not held
    chip(1, 200.0)
    entry(300.0, by="", at="")                  # no person: time not asked
    chip(2, 302.0, by="", at="2026-11-01T09:00:00Z")
    entry(400.0, became="ignore", label_id=None)    # another verdict
    chip(3, 400.0)
    entry(500.0, label_id=2)                    # another label
    chip(4, 500.0)
    entry(600.0)                                # two entries, one chip:
    entry(603.0)                                # the nearer is held
    chip(5, 604.0)
    entry(700.0)                                # one entry, two chips:
    chip(6, 700.0)                              # the first in turn holds
    chip(7, 701.0)
    entry(800.0)                                # taken by a plain chip
    c = plain_chip(8, GEO, 800.0, 100.0)
    chips.append(c)
    chip(9, 801.0)
    entry(900.0, group="south")                 # another group: still
    chip(10, 900.0)
    entry(1000.0, by="Bob")                     # another person
    chip(11, 1000.0)
    return memory, chips


# -- a session ---------------------------------------------------------------------

def session_case():
    project = survey()
    ids = {}
    ids["a"] = add(project, GEO, "vessel", 100.0, 100.0,
                   "2026-10-01T00:00:00Z")
    ids["b"] = add(project, GEO, "buoy", 300.0, 300.0,
                   "2026-10-01T00:00:00Z")
    ids["c"] = add(project, GEO, "vessel", 500.0, 400.0)
    ids["d"] = add(project, PLAIN, "rock", 50.0, 50.0)
    ids["e"] = add(project, PLAIN, "vessel", 200.0, 100.0)
    ids["f"] = add(project, TWIN, "vessel", 100.0, 100.0)
    ids["g"] = add(project, GEO, "vessel", 700.0, 700.0,
                   "2026-12-01T00:00:00Z")          # made after its note
    ids["h"] = add(project, PLAIN, "buoy", 400.0, 300.0)
    ids["near"] = add(project, GEO, "rock", 905.0, 100.0)
    memory = [
        # Two entries for one chip: the chip's group first.
        Verdict(image="plain.tif", pixel_x=200.0, pixel_y=100.0,
                predicted="vessel", score=0.5, became="vessel",
                source="old.json", label_id=ids["e"], by="Ann",
                at="2026-09-01T00:00:00Z", group="north"),
        Verdict(image="PLAIN.TIF", pixel_x=201.0, pixel_y=100.0,
                predicted="vessel", score=0.5, became="vessel",
                source="old.json", label_id=ids["e"], by="Ann",
                at="2026-09-01T00:00:00Z", group="south"),
        Verdict(image="plain.tif", pixel_x=400.0, pixel_y=303.0,
                predicted="buoy", score=0.5, became="ignore",
                source="old.json", group=""),
        # A chip the file has a note on: the memory does not answer.
        Verdict(image="geo.tif", pixel_x=100.0, pixel_y=100.0,
                predicted="vessel", score=0.5, became="buoy",
                label_id=ids["b"], group="north"),
        Verdict(image="nowhere.tif", pixel_x=1.0, pixel_y=1.0,
                predicted="vessel", score=0.5, became="vessel"),
        "not an entry",
    ]
    note = {"by": "Ann", "at": "2026-11-01T09:00:00Z"}
    records = [
        {"image": "a/geo.tif", "x": 200.0, "y": 200.0, "class": "vessel",
         "score": 0.9,
         "review": {"became": "vessel", "label_id": ids["a"],
                    "label_x": 100.0, "label_y": 100.0, **note}},
        {"image": "a/geo.tif", "x": 310.0, "y": 300.0, "class": "buoy",
         "score": 0.8, "review": {"became": "buoy", "label_id": ids["b"],
                                  **note}},
        {"image": "a/geo.tif", "x": 520.0, "y": 400.0, "class": "vessel",
         "score": 0.7, "review": {"became": "vessel", "label_id": ids["c"],
                                  "label_x": 480.0, "label_y": 400.0,
                                  **note}},
        {"image": "plain.tif", "x": 50.0, "y": 50.0, "class": "rock",
         "score": 0.6, "review": {"became": "rock", "label_id": ids["d"],
                                  "tool": {"kept": True}, **note}},
        {"image": "plain.tif", "x": 200.0, "y": 100.0, "class": "vessel",
         "score": 0.55},
        {"image": "plain.tif", "x": 400.0, "y": 300.0, "class": "buoy",
         "score": 0.5},
        {"image": "c/geo.tif", "x": 100.0, "y": 100.0, "class": "vessel",
         "score": 0.45, "review": {"became": "vessel",
                                   "label_id": ids["a"], **note}},
        {"image": "a/geo.tif", "x": 700.0, "y": 690.0, "class": "vessel",
         "score": 0.4, "review": {"became": "vessel", "label_id": ids["g"],
                                  **note}},
        {"image": "a/geo.tif", "x": 900.0, "y": 100.0, "class": "vessel",
         "score": 0.35},
        {"image": "a/geo.tif", "x": 950.0, "y": 600.0, "class": "buoy",
         "score": 0.3, "review": {"became": "ignore", **note}},
        {"image": "a/geo.tif", "x": 100.0, "y": 100.0, "class": "vessel",
         "score": 0.25, "review": {"became": "vessel", "label_id": ids["a"],
                                   "label_x": 100.0, "label_y": 100.0,
                                   **note}},
        {"image": "geo.tif", "x": 960.0, "y": 610.0, "class": "rock",
         "score": 0.2},
    ]
    return project, ids, memory, records


def snapshot(s, project, path, last_file, step, extra=None):
    out = {"chips": [chip_out(c) for c in s._chips],
           "borrowed": sorted(s._borrowed)}
    data = path.read_bytes()
    out["file"] = None if data == last_file[0] else data.hex()
    last_file[0] = data
    if extra:
        out.update(extra)
    return out


def session_cases():
    project, ids, memory, records = session_case()
    good_memory = [v for v in memory if isinstance(v, Verdict)]
    project = saved(project, "session", good_memory)
    # The text-only entry, for the reader to leave out.
    path = OUT / "session.geolabel"
    data = json.loads(path.read_text(encoding="utf-8"))
    data["model_review"].append("not an entry")
    path.write_text(json.dumps(data, indent=2), encoding="utf-8")
    project = L.LabelProject.load(path)
    # The old memory as the project opened with it (the renames below
    # change it).
    opened_memory = [verdict_out(v) for v in project.model_review]

    # The team's file as their tool wrote it: LF, two-space indent.
    review_bytes = json.dumps(records, indent=2).encode("utf-8")
    work = Path(tempfile.mkdtemp()) / "review.json"
    work.write_bytes(review_bytes)
    last_file = [work.read_bytes()]

    candidates, malformed = source.read_candidates(work)
    chips, report = source.match_candidates(candidates, project, malformed,
                                            lambda p: None)
    s = stand_in(project, work, chips)
    steps = []

    # Open: the memory moved in, the chips seated, the places written,
    # and the entries the file now holds gone from the project (3.0.0).
    moved = s._migrate_memory(chips, project)
    places = {c.key: (c.earlier.label_x, c.earlier.label_y)
              for c in chips if c.earlier is not None}
    found = refresh(s)
    s._note_places(moved, places)
    steps.append({"op": "open", **snapshot(s, project, work, last_file, 0, {
        "moved": [[k, verdict_out(v)] for k, v in moved.items()],
        "places": [[k, [None if a is None else num(a),
                        None if b is None else num(b)]]
                   for k, (a, b) in places.items()],
        "refresh": found,
        "memory_moved": bool(s._memory_moved),
        "memory_after": [verdict_out(v) for v in project.model_review]})})

    def do(op, **args):
        extra = {}
        if op == "move":
            project.move_label(args["id"], args["x"], args["y"], 0.0, 0.0)
        elif op == "remove":
            project.remove_label(args["id"])
        elif op == "class":
            project.get_label_by_id(args["id"])[1].class_name = args["class"]
        elif op == "add":
            image = project.images[args["path"]]
            project.add_label(args["class"], args["x"], args["y"], 0.0, 0.0,
                              image.name, image.group, args["path"])
        elif op == "drop_image":
            project.remove_image(args["path"])
        elif op == "verdict":
            s._by_key[args["key"]].verdict = args["verdict"]
        elif op == "recenter":
            s._by_key[args["key"]].recenter(args["x"], args["y"])
        elif op == "as_new":
            s._by_key[args["key"]].as_new = True
        elif op == "import":
            result = importer.apply_verdicts(project, s._chips,
                                             s._source)
            s.record_outcomes(result.outcomes)
            extra["summary"] = result.summary(s._source)
            extra["outcomes"] = [[k, verdict_out(v)]
                                 for k, v in result.outcomes.items()]
            name = f"session.after{len(steps)}.geolabel"
            project.save(OUT / name)
            extra["project"] = name
        elif op == "rename":
            s.rename_verdicts(args["old"], args["new"])
            project.rename_class(args["old"], args["new"])
            name = f"session.after{len(steps)}.geolabel"
            project.save(OUT / name)
            extra["project"] = name
            extra["memory"] = [verdict_out(v) for v in project.model_review]
        if op in ("refresh", "import", "rename", "drop_image"):
            extra["refresh"] = refresh(s)
        steps.append({"op": op, "args": args,
                      **snapshot(s, project, work, last_file, len(steps),
                                 extra)})

    do("refresh")
    do("move", id=ids["a"], x=103.0, y=100.0)       # within reach of place
    do("refresh")
    do("move", id=ids["c"], x=470.0, y=400.0)       # off its place
    do("move", id=ids["d"], x=60.0, y=50.0)
    do("refresh")
    do("remove", id=ids["b"])                       # its label gone
    do("class", id=ids["e"], **{"class": "rock"})   # its label renamed
    do("add", path=GEO, **{"class": "buoy"}, x=955.0, y=603.0)
    do("refresh")
    keys = [c.key for c in s._chips]
    do("verdict", key=keys[4], verdict="vessel")
    do("verdict", key=keys[5], verdict="ignore")
    do("verdict", key=keys[8], verdict="vessel")
    do("as_new", key=keys[8])
    do("recenter", key=keys[0], x=104.5, y=101.0)
    do("verdict", key=keys[-1], verdict="kelp")
    do("verdict", key=keys[3], verdict="ignore")
    do("import")
    do("remove", id=max(lab.id for img in project.images.values()
                        for lab in img.labels))
    do("refresh")
    do("rename", old="vessel", new="ship")
    do("rename", old="buoy", new="rock")
    do("drop_image", path=PLAIN)
    return {"project": "session.geolabel", "review": review_bytes.hex(),
            "reach": REACH, "chip_px": CHIP_PX, "tolerance": TOLERANCE,
            "labelled_px": LABELLED_PX, "ids": ids,
            "memory": opened_memory,
            "report": report.summary(), "steps": steps}


# -- the Measure line ----------------------------------------------------------------

def measure_cases():
    project = saved(survey(), "measure")
    out = []
    for path in (GEO, PLAIN, None):
        image = project.images.get(path) if path else None
        for p1, p2 in [((0, 0), (0, 0)), ((0, 0), (3, 4)),
                       ((10.5, 20.25), (11.0, 20.0)), ((0, 0), (999, 799)),
                       ((0, 0), (20, 0)), ((100, 100), (100, 120.06)),
                       ((0, 0), (1999.9, 0)), ((0, 0), (5000, 4000)),
                       ((0, 0), (0.05, 0)), ((-50, -50), (50, 50))]:
            out.append([path, list(p1), list(p2),
                        detail.length_text(image, p1, p2)])
    return {"project": "measure.geolabel", "cases": out}


# -- class order -----------------------------------------------------------------

class FakeSettings:
    def __init__(self, raw=None):
        self.values = {} if raw is None else {class_order.ORDER_KEY: raw}

    def value(self, key, default=None):
        return self.values.get(key, default)

    def setValue(self, key, value):
        self.values[key] = value


def class_order_cases():
    ordered = []
    lists = [[], ["a"], ["a", "b", "c"], ["c", "a"], ["a", "a", "b"],
             ["x", "b"], ["b", "b", "x", "a"], ["\u00e9", "a"]]
    for project in lists:
        for saved_ in lists:
            ordered.append([project, saved_,
                            class_order.ordered(project, saved_)])
    raws = ["", '["a", "b"]', '["a", 1, null, true, false, 2.5, [1, "x"], '
            '{"x": 1}]', "not json", '{"a": 1}', '"text"', "[]",
            "\ufeff[\"a\"]", '["a", "a"]', "NaN", "[NaN, Infinity]",
            "[-0.0, 1.0, 1e16, 1e-05]", '["\u00e9t\u00e9", "\\u00e9"]',
            "[1, 2", " [\"a\"] ", '[{"a": [1, "x", null, 2.5]}]',
            '["it\'s", "say \\"x\\""]']
    loads = [[raw, class_order.load_order(FakeSettings(raw))]
             for raw in raws]
    saves = []
    for names in [[], ["a", "b"], ["\u00e9t\u00e9", "\U0001f600", "a\"b",
                                    "\\", "\x7f", "\n"]]:
        settings = FakeSettings()
        class_order.save_order(settings, names)
        saves.append([names, settings.values[class_order.ORDER_KEY]])
    renames = [[names, old, new, class_order.with_rename(names, old, new)]
               for names, old, new in [(["a", "b", "a"], "a", "z"),
                                        (["a", "b"], "c", "z"),
                                        ([], "a", "b"),
                                        (["a", "b"], "a", "b")]]
    return {"ordered": ordered, "load": loads, "save": saves,
            "rename": renames}


# -- Auto-center -----------------------------------------------------------------

def fnv(data: bytes) -> str:
    value = 0xCBF29CE484222325
    for byte in data:
        value ^= byte
        value = (value * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{value:016x}"


def f32(values) -> bytes:
    return np.asarray(values, dtype="<f4").tobytes()


def centering_cases():
    sums = []
    for n in [0, 1, 2, 7, 8, 9, 15, 16, 17, 127, 128, 129, 255, 256, 257,
              1000, 4099]:
        values = (np.random.default_rng(n).standard_normal(n) * 1000
                  ).astype(np.float32)
        values[::7] *= 1e-6
        sums.append({"values": f32(values).hex(),
                     "sum": float(values.sum()),
                     "median": None if n == 0 else
                     float(np.median(values))})
    chips = []
    gen = np.random.default_rng(20261208)

    def blob(h, w, cx, cy, r, value, noise, base=100.0, dtype=np.uint8):
        rows, cols = np.indices((h, w))
        img = base + gen.standard_normal((h, w)) * noise
        img[(cols - cx) ** 2 + (rows - cy) ** 2 <= r * r] += value
        if dtype == np.uint8:
            img = np.clip(np.round(img), 0, 255).astype(np.uint8)
        else:
            img = img.astype(np.float32)
        return img

    specs = [
        (64, 64, 40, 30, 5, 80, 4), (64, 64, 32, 32, 3, -60, 3),
        (48, 80, 10, 40, 6, 50, 6), (80, 80, 60, 20, 8, 40, 10),
        (32, 32, 16, 16, 2, 15, 5), (64, 64, 5, 60, 4, 90, 2),
        (7, 5, 2, 3, 1, 100, 1), (1, 1, 0, 0, 0, 0, 0),
        (3, 200, 150, 1, 2, 120, 3), (64, 64, 32, 32, 0, 0, 0),
        (96, 96, 70, 70, 10, 30, 8), (64, 64, 20, 20, 6, 200, 1),
    ]
    for i, (h, w, cx, cy, r, value, noise) in enumerate(specs):
        dtype = np.float32 if i % 3 == 2 else np.uint8
        img = blob(h, w, cx, cy, r, value, noise, dtype=dtype)
        gray32 = np.asarray(img, dtype=np.float32)
        smooth = centering._smoothed(gray32)
        weights = centering.anomaly_weights(img)
        finds = []
        for start, radius in [((w / 2, h / 2), max(w, h) / 4),
                              ((cx + 3, cy - 2), 6.0), ((0, 0), 0.5),
                              ((-10, 1e9), 16.0), ((w - 1, h - 1), 100.0)]:
            found = centering.find_centre(img, start, radius)
            finds.append([list(map(float, start)), float(radius),
                          None if found is None else
                          [float(found[0]), float(found[1])]])
        chips.append({"width": w, "height": h,
                      "pixels": f32(gray32).hex(),
                      "smoothed": fnv(f32(smooth)),
                      "weights": fnv(f32(weights)),
                      "weights_sum": float(weights.sum()),
                      "find": finds})
    return {"sums": sums, "chips": chips}


def main():
    (OUT / "standing.json").write_text(json.dumps(standing_cases(),
                                                  indent=1),
                                       encoding="utf-8")
    (OUT / "iso.json").write_text(json.dumps(iso_cases(), indent=1),
                                  encoding="utf-8")
    (OUT / "seat.json").write_text(json.dumps(seat_cases(), indent=1),
                                   encoding="utf-8")
    (OUT / "session.json").write_text(json.dumps(session_cases(), indent=1),
                                      encoding="utf-8")
    (OUT / "measure.json").write_text(json.dumps(measure_cases(), indent=1),
                                      encoding="utf-8")
    (OUT / "class_order.json").write_text(json.dumps(class_order_cases(),
                                                     indent=1),
                                          encoding="utf-8")
    (OUT / "centering.json").write_text(json.dumps(centering_cases(),
                                                   indent=1),
                                        encoding="utf-8")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
