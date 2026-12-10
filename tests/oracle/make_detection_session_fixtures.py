"""Expected results for view/detection_session's jobs, written by the Python
app's app/detection/session.py (and the numpy draws it makes).

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_detection_session_fixtures.py

It writes tests/fixtures/detection_session/cases.json. The file is
committed, so a C++ test run needs no Python; run this again only when
those modules change.

  constants   the session's numbers
  tiles       mining_tiles of images of given sizes and scales, from seeds,
              at several areas: the tiles taken and the generator's next
              draw after
  heads       the heads the cases use, made from seeds by numpy's uniform
              (head_weights below; the C++ makes them again the same way)
  images      the GeoTIFFs' recipes (raster_recipes.py) and what was written
  mine        mine() on a training set of rows given here (snippets and
              descriptions of noughts), the facts of four images (one
              missing, one not fully labelled) with the real trunk: rows
              added (places, kinds, splits), their snippets' SHA-256 and
              a digest of their descriptions, the progress told, and the
              generator's next draw; once with every tile, once with one,
              once stopped at the third ask
  mine_room   mine() on the wide image alone with mistakes held on its first
              tile until it keeps 99 there: the second tile has room for one
              of its two (checked against a mine() that does not cut it)
  mine_seam   mine() on the seam image alone: a mistake of its second tile
              is passed by for being within reach of one its first kept
              (checked against a mine() that does not hold them)
  namer       _fit_namer's inputs on a training set of rows given here
              (snippets and second-look views made by formulas, below):
              the rows chosen, the rows described (and a digest of their
              views), what fit_focal was given (X's SHA-256, classes,
              splits, class weights), the test split's views and classes,
              the progress told
  scan        scan_job on the GeoTIFFs (one missing) with a detector and a
              second look: the records, the images covered and passed by,
              the summary and the progress told; and once without the
              second look
  sources     scan_sources of tests/fixtures/detection_update/
              project.geolabel with its notes, at two squares
  signature   session.signature of the mine case's facts with settings

Paths of the GeoTIFFs are written with "{SRC}" for the folder they are in.
Every number is written as Python's repr, which reads back exactly. Places
and descriptions come from the network and are compared within a
tolerance; the oracle checks each case keeps clear of its thresholds by
more than that, so the C++ cannot fall the other side of one.
"""
import hashlib
import itertools
import json
import math
import os
import shutil
import sys
import tempfile
import types
from pathlib import Path
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np                                          # noqa: E402
import torch                                                # noqa: E402

from app import display_settings as D                       # noqa: E402
from app import labels as L                                 # noqa: E402
from app.detection import classify, scan, train             # noqa: E402
from app.detection import features as F                     # noqa: E402
from app.detection import session as S                      # noqa: E402
from app.detection import trainingset as ts                 # noqa: E402
from app.detection import update as U                       # noqa: E402
from app.detection.detections import Notes                  # noqa: E402
from app.detection.model import Model                       # noqa: E402
from app.detection.snippet import SnippetSpec               # noqa: E402
import raster_recipes as rr                                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "detection_session"
UPDATE = CPP / "tests" / "fixtures" / "detection_update"
MODEL = CPP / "models" / "resnet18_trunk.onnx"
WORK = Path(tempfile.mkdtemp(prefix="geolabeller_session_oracle_"))
SRC = WORK / "src"
SRC.mkdir()
SRC_TEXT = SRC.as_posix()
DEFAULT = D.DisplaySettings()

PIXELS = 40
METRES = 24.0
SCALE = (0.9, 0.9)
# How far the C++ may differ (the network's 1e-4, and what that moves).
PLACE_MARGIN = 2e-3     # a score kept this far from a threshold
NAMER_MARGIN = 2e-3     # the second look's best this far above the next


def tokens(text: str) -> str:
    return text.replace(SRC_TEXT, "{SRC}")


def sha(array) -> str:
    return hashlib.sha256(np.ascontiguousarray(array).tobytes()).hexdigest()


def floats(array) -> list:
    return [float(v) for v in np.asarray(array).ravel()]


# -- heads made by numpy, so the C++ can make them again --------------------------

def head_weights(seed, outputs, scale, bias0):
    """A head as PyTorch's Linear layers start (uniform within one over the
    square root of the inputs), from numpy's Generator: each number a
    uniform(-b, b) draw in turn - the first layer's weights row by row,
    its biases, the second layer's weights (times ``scale``), its biases
    (the first, the background's, plus ``bias0``) - made 32-bit last."""
    rng = np.random.default_rng(seed)
    b1 = 1.0 / math.sqrt(512.0)
    b2 = 1.0 / math.sqrt(256.0)
    w1 = rng.uniform(-b1, b1, 256 * 512).astype(np.float32).reshape(256, 512)
    c1 = rng.uniform(-b1, b1, 256).astype(np.float32)
    w2 = (rng.uniform(-b2, b2, outputs * 256) * scale).astype(
        np.float32).reshape(outputs, 256)
    c2 = rng.uniform(-b2, b2, outputs)
    c2[0] += bias0
    c2 = c2.astype(np.float32)
    head = train.make_head(torch, 512, outputs)
    head.load_state_dict({"0.weight": torch.from_numpy(w1),
                          "0.bias": torch.from_numpy(c1),
                          "3.weight": torch.from_numpy(w2),
                          "3.bias": torch.from_numpy(c2)})
    head.eval()
    return head


DETECTOR_HEAD = {"seed": 3, "outputs": 3, "scale": 10.0, "bias0": 4.35}
NAMER_HEAD = {"seed": 5, "outputs": 2, "scale": 6.0, "bias0": 0.0}
CLASSES = ["car", "truck"]


def detector():
    return train.Detector(SnippetSpec(METRES, PIXELS), list(CLASSES),
                          np.zeros(512, np.float32), np.ones(512, np.float32),
                          head_weights(**DETECTOR_HEAD))


def namer(views):
    return classify.Classifier(list(CLASSES), head_weights(**NAMER_HEAD),
                               np.zeros(512, np.float32),
                               np.ones(512, np.float32), views)


# -- mining_tiles -----------------------------------------------------------------

def tile_cases():
    sizes = [(5000, 3000, 1.0, 1.0), (900, 700, 0.5, 0.5),
             (4100, 2049, 0.8, 1.2), (300, 260, 0.9, 0.9)]
    images = [types.SimpleNamespace(width=w, height=h, scale=(sx, sy))
              for w, h, sx, sy in sizes]
    out = []
    for seed, area in ((1, S.MINING_AREA), (2, 0.0), (3, 1.0),
                       (4, 2048.0 * 2048.0 * 2.5), (5, 9e6)):
        for subset in (images, images[1:2], []):
            rng = np.random.default_rng(seed)
            taken = S.mining_tiles(subset, rng, area)
            out.append({
                "images": [[f.width, f.height, f.scale[0], f.scale[1]]
                           for f in subset],
                "seed": seed, "area": area,
                "taken": [[next(i for i, g in enumerate(subset) if g is f),
                           [int(v) for v in rect]] for f, rect in taken],
                "next": float(rng.random())})
    return out


# -- the GeoTIFFs -------------------------------------------------------------------

def north(pixel, east=500000.0, top=4650000.0):
    return [pixel, 0.0, east, 0.0, -pixel, top]


RECIPES = [
    {"name": "field.tif", "width": 300, "height": 260, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": north(0.5),
     "pattern": {"kind": "noise", "seed": 7, "mod": 200, "offset": 20},
     "patches": [{"rows": [40, 60], "cols": [50, 70], "value": 250},
                 {"bands": [2], "rows": [150, 175], "cols": [200, 222],
                  "value": 5},
                 {"rows": [200, 215], "cols": [30, 52], "value": 120}]},
    {"name": "wide.tif", "width": 2300, "height": 820, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": north(1.0),
     "pattern": {"kind": "ramp", "kx": 3, "ky": 5, "kb": 60, "kd": 7,
                 "mod": 256, "offset": 0},
     "patches": [{"rows": [30, 50], "cols": [300, 330], "value": 240},
                 {"rows": [60, 80], "cols": [2100, 2130], "value": 15}]},
    # Two tiles (at SCALE), a patch across where they meet: seam_case.
    {"name": "seam.tif", "width": 2400, "height": 190, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": north(1.0),
     "pattern": {"kind": "ramp", "kx": 3, "ky": 5, "kb": 60, "kd": 7,
                 "mod": 256, "offset": 0},
     "patches": [{"rows": [60, 100], "cols": [2240, 2310], "value": 240}]},
]


def write_images():
    out = []
    for recipe in RECIPES:
        path = rr.write_image(recipe, SRC)
        out.append({"recipe": recipe, "describe": rr.describe(path)})
    return out


def mark(width, height, scale, display=DEFAULT):
    image = types.SimpleNamespace(original_width=width, original_height=height)
    return U.image_mark(image, scale, display)


def facts_json(facts: U.Facts) -> list:
    return [{"path": tokens(f.path), "name": f.name, "group": f.group,
             "width": f.width, "height": f.height,
             "scale": [float(s) for s in f.scale],
             "display": f.display.to_dict(), "mark": f.mark,
             "complete": bool(f.complete),
             "labels": [[lab.id, lab.object_id, lab.x, lab.y, lab.class_name]
                        for lab in f.labels],
             "others": [[float(x), float(y)] for x, y in f.others],
             "ignored": [[float(x), float(y)] for x, y in f.ignored]}
            for f in facts.images]


def image_facts(name, width, height, complete, labels=(), others=()):
    path = f"{SRC_TEXT}/{name}"
    return U.ImageFacts(
        path=path, name=Path(name).stem, group="g", width=width,
        height=height, scale=SCALE, display=DEFAULT,
        mark=mark(width, height, SCALE), complete=complete,
        labels=[U.FactLabel(i, "", float(x), float(y), c)
                for i, x, y, c in labels],
        others=[(float(x), float(y)) for x, y in others])


def peaks_on(det, name, width, height, threshold):
    """find_objects' places on one of the GeoTIFFs (original pixels)."""
    source = train.Source(f"{SRC_TEXT}/{name}", name, "g", width, height,
                          SCALE, DEFAULT)
    return scan.find_objects(torch, TRUNK, det, source, threshold)


# -- mine ---------------------------------------------------------------------------

def mine_setup(det):
    """The facts and the training set's first rows, placed by where the
    detector finds things: a label and another's place beside two of the
    field's peaks (kept away from), an ignored place on a third and two
    mistakes on the wide image's (held, one of them removed)."""
    field = peaks_on(det, "field.tif", 300, 260, S.MINED_FLOOR)
    wide = peaks_on(det, "wide.tif", 2300, 820, S.MINED_FLOOR)
    assert len(field) >= 4 and len(wide) >= 4, (len(field), len(wide))
    labels = [(1, field[0].x + 3.0, field[0].y - 2.0, "car"),
              (2, 15.0, 240.0, "truck")]
    others = [(field[1].x + 1.0, field[1].y + 1.0)]
    facts = U.Facts(sorted([
        image_facts("field.tif", 300, 260, True, labels, others),
        image_facts("gone.tif", 500, 400, True),
        image_facts("notdone.tif", 400, 300, False),
        image_facts("wide.tif", 2300, 820, True)], key=lambda f: f.path))
    f_path, w_path = f"{SRC_TEXT}/field.tif", f"{SRC_TEXT}/wide.tif"
    rows = [
        [f_path, labels[0][1], labels[0][2], "car", ts.LABEL, ts.TRAIN],
        [f_path, 15.0, 240.0, "truck", ts.LABEL, ts.VALIDATE],
        [f_path, 100.0, 30.0, ts.HARD_NEGATIVE, ts.BACKGROUND, ts.TRAIN],
        [f_path, field[2].x, field[2].y, ts.HARD_NEGATIVE, ts.IGNORED,
         ts.TEST],
        [w_path, wide[0].x, wide[0].y, ts.HARD_NEGATIVE, ts.MISTAKE,
         ts.TRAIN],
        [w_path, wide[1].x, wide[1].y, ts.HARD_NEGATIVE, ts.MISTAKE,
         ts.TRAIN],
    ]
    removed = [5]
    return facts, rows, removed


def build_set(path, rows, removed, marks, looks=None, images=None):
    with ts.TrainingSet(path, METRES, PIXELS) as tset:
        n = len(rows)
        tset.append(
            [ts.NewRow(p, float(x), float(y), c, int(k), int(s))
             for p, x, y, c, k, s in rows],
            images if images is not None
            else np.zeros((n, PIXELS, PIXELS, 3), np.uint8),
            np.zeros((n, ts.FEATURES), np.float32), marks)
        if removed:
            tset.set_removed(removed)
        if looks:
            rows_, views = looks
            tset.add_looks(rows_, views)


def digest(features) -> list:
    """A row's description in short: its sum, the sum of its squares and
    its first four numbers."""
    f = np.asarray(features, np.float64)
    return [float(f.sum()), float((f * f).sum())] + [float(v) for v in f[:4]]


def clear_of_reach(facts, table, new):
    """Every mistake added is clear of the keep-away ellipse of every
    place it was judged against (labels, others, the hard negatives held
    and those added before it), by more than the network moves it."""
    by_path = facts.by_path()
    for r in new:
        path = table.source_paths[int(table.sources[r])]
        f = by_path[path]
        rx, ry = U.keep_away_px(f, PIXELS)
        nx, ny = f.near()
        others = [(x, y) for x, y in zip(nx, ny)]
        others += [(table.xs[q], table.ys[q]) for q in range(len(table))
                   if q != r and not table.removed[q]
                   and table.kinds[q] in (ts.MISTAKE, ts.IGNORED)
                   and table.source_paths[int(table.sources[q])] == path]
        for x, y in others:
            d = math.hypot((table.xs[r] - x) / rx, (table.ys[r] - y) / ry)
            assert abs(d - 1.0) > 1e-3, (r, d)


def floor_clear(det):
    """No peak on the GeoTIFFs lies within PLACE_MARGIN of the floor."""
    for name, width, height in (("field.tif", 300, 260),
                                ("wide.tif", 2300, 820),
                                ("seam.tif", 2400, 190)):
        for q in peaks_on(det, name, width, height, 0.01):
            assert abs(q.score - S.MINED_FLOOR) > PLACE_MARGIN, (name, q)


def counter(limit):
    """should_stop that says stop at its ``limit``-th ask."""
    asked = [0]

    def ask():
        asked[0] += 1
        return asked[0] >= limit
    return ask


MINE_SETTINGS = S.Settings(metres=METRES, pixels=PIXELS, split=[60, 25, 15])
MINE_RUNS = itertools.count()


def mine_run(det, facts, rows, removed, seed, area, stop_at=None,
             mine=None):
    """mine() from a set of ``rows`` (``removed`` taken out): the run as
    the fixture writes it."""
    marks = {f.path: f.mark for f in facts.images}
    path = WORK / f"mine_{next(MINE_RUNS)}.h5"
    build_set(path, rows, removed, marks)
    rng = np.random.default_rng(seed)
    told = []
    stopped = False
    with ts.TrainingSet(path, METRES, PIXELS) as tset:
        try:
            added = (mine or S.mine)(
                torch, TRUNK, det, tset, facts, CLASSES, MINE_SETTINGS, rng,
                lambda text, done, total: told.append(
                    [tokens(text), done, total]),
                counter(stop_at) if stop_at else None, area)
        except train.Stopped:
            added, stopped = None, True
        table = tset.table()
        new = list(range(len(rows), len(table)))
        feats = tset.features(new) if new else []
        images = tset.images(new) if new else []
    clear_of_reach(facts, table, new)
    return {
        "seed": seed, "area": area, "stop_at": stop_at,
        "added": added, "stopped": stopped, "progress": told,
        "rows": [[tokens(table.source_paths[int(table.sources[r])]),
                  float(table.xs[r]), float(table.ys[r]),
                  int(table.kinds[r]), int(table.split[r]),
                  table.classes[int(table.labels[r])],
                  bool(table.removed[r])] for r in new],
        "source_marks": list(table.source_marks),
        "chips": [sha(c) for c in images],
        "described": [digest(f) for f in feats],
        "next": None if stopped else float(rng.random())}


def mine_case(facts, rows, removed, runs) -> dict:
    return {"facts": facts_json(facts),
            "settings": MINE_SETTINGS.to_dict(),
            "rows": [[tokens(p), x, y, c, k, s] for p, x, y, c, k, s in rows],
            "removed": removed, "runs": runs}


def mine_cases(det):
    floor_clear(det)
    facts, rows, removed = mine_setup(det)
    # One tile, and that one of the wide image's.
    complete = [f for f in facts.images if f.complete]
    one = next(seed for seed in range(22, 200)
               if S.mining_tiles(complete, np.random.default_rng(seed),
                                 1.0)[0][0].name == "wide")
    runs = [mine_run(det, facts, rows, removed, seed, area, stop_at)
            for seed, area, stop_at in ((21, S.MINING_AREA, None),
                                        (one, 1.0, None),
                                        (21, S.MINING_AREA, 3))]
    return mine_case(facts, rows, removed, runs)


def mine_without(old, new=""):
    """mine() with its line ``old`` made ``new``: a mistake the C++ could
    make, which the case using it must tell apart from mine()."""
    import inspect
    source = inspect.getsource(S.mine)
    assert source.count(old) == 1, "session.mine has changed"
    space = dict(S.__dict__)
    exec(compile(source.replace(old, new), "mutated", "exec"), space)
    return space["mine"]


def room_case(det):
    """The wide image alone, with mistakes held on its first tile until
    it keeps 99 there: its second tile (a strip) has two, and room for
    only one of them."""
    facts = U.Facts([image_facts("wide.tif", 2300, 820, True)])
    w_path = facts.images[0].path
    seam = scan.SCAN_CORE / SCALE[0]          # the tiles' edge, original px
    found = [q for q in peaks_on(det, "wide.tif", 2300, 820, S.MINED_FLOOR)
             if q.x < seam - 2 * PIXELS / SCALE[0]]
    mutated = mine_without("[:MINED_PER_IMAGE - len(rows)]",
                           "[:MINED_PER_IMAGE]")
    held = []
    for q in sorted(found, key=lambda q: q.x):
        trial = held + [[w_path, q.x, q.y, ts.HARD_NEGATIVE, ts.MISTAKE,
                         ts.TRAIN]]
        run = mine_run(det, facts, trial, [], 1, S.MINING_AREA)
        first = sum(1 for r in run["rows"] if r[1] < seam)
        if first < 99:
            continue                  # held one too many: try another
        held = trial
        if first > 99:
            continue
        other = mine_run(det, facts, held, [], 1, S.MINING_AREA,
                         mine=mutated)
        assert run["added"] == 100 and other["added"] == 101, (
            run["added"], other["added"])
        return mine_case(facts, held, [], [run])
    raise AssertionError("no way found to keep 99 on the first tile")


def seam_case(det):
    """The seam image alone: a patch across its tiles' edge, so a mistake
    of its second tile is within reach of one its first kept - passed by,
    as it would not be were a tile's mistakes not held for the next."""
    facts = U.Facts([image_facts("seam.tif", 2400, 190, True)])
    run = mine_run(det, facts, [], [], 1, S.MINING_AREA)
    other = mine_run(det, facts, [], [], 1, S.MINING_AREA, mine=mine_without(
        "there += [(float(px[k]), float(py[k])) for k in keep]", "pass"))
    seam = scan.SCAN_CORE / SCALE[0]
    kept = [(r[1], r[2]) for r in run["rows"] if r[1] < seam]
    extra = [r for r in other["rows"] if r not in run["rows"]]
    assert extra and run["added"] < other["added"], (run["added"],
                                                     other["added"])
    reach = PIXELS * U.KEEP_AWAY / SCALE[0]
    for r in extra:
        d = min(math.hypot(r[1] - x, r[2] - y) for x, y in kept) / reach
        assert d < 0.99, ("only just within reach", r, d)
    return mine_case(facts, [], [], [run])


# -- the second look's inputs -------------------------------------------------------

def chip_bytes(row):
    """The snippet of row ``row`` of the namer's set: a hash of the row and
    each byte's place, as the C++ makes it."""
    i = np.arange(PIXELS * PIXELS * 3, dtype=np.uint64)
    x = ((np.uint64(row) * np.uint64(131) + i) * np.uint64(2654435761)) \
        & np.uint64(0xFFFFFFFF)
    return (x >> np.uint64(24)).astype(np.uint8).reshape(PIXELS, PIXELS, 3)


def look_values(row, klass):
    """The views kept for row ``row`` of class ``klass`` (0..): a hash in
    [0, 1) and one more on every third feature from the class's."""
    v = np.arange(ts.VIEWS, dtype=np.uint64)[:, None]
    k = np.arange(ts.FEATURES, dtype=np.uint64)[None, :]
    h = ((np.uint64(row) * np.uint64(7919) + v * np.uint64(613) + k)
         * np.uint64(2246822519)) & np.uint64(0xFFFFFFFF)
    out = (h % np.uint64(1000)).astype(np.float64) / 1000.0
    out = out + ((k.astype(np.int64) % 3) == klass).astype(np.float64)
    return out.astype(np.float32)


NAMER_PLAN = [
    # class, rows, of them already described, split of row i: i % 7
    # (0-4 train, 5 validate, 6 test); every 50th removed.
    ("car", 520, 515),
    ("truck", 38, 10),
    ("van", 24, 24),
    ("boat", 5, 0),
]


def namer_set():
    rows, looked, removed = [], [], []
    paths = [f"{SRC_TEXT}/a.tif", f"{SRC_TEXT}/b.tif"]
    klass_of = {}
    for k, (name, count, described) in enumerate(NAMER_PLAN):
        for i in range(count):
            r = len(rows)
            split = (ts.TRAIN if i % 7 < 5 else
                     ts.VALIDATE if i % 7 == 5 else ts.TEST)
            rows.append([paths[i % 2], float(i), float(k), name, ts.LABEL,
                         split])
            klass_of[r] = k
            if i < described:
                looked.append(r)
            if i % 50 == 49:
                removed.append(r)
    for i in range(12):
        rows.append([paths[i % 2], 500.0 + i, 0.0, ts.HARD_NEGATIVE,
                     ts.BACKGROUND if i % 3 else ts.MISTAKE, i % 3])
    rows.append([paths[0], 7.0, 7.0, "left", ts.LABEL, ts.TRAIN])
    images = np.stack([chip_bytes(r) for r in range(len(rows))])
    views = np.stack([look_values(r, klass_of[r]) for r in looked])
    return rows, removed, looked, views, images


def namer_cases():
    rows, removed, looked, views, images = namer_set()
    marks = {f"{SRC_TEXT}/a.tif": "m", f"{SRC_TEXT}/b.tif": "m"}
    start = WORK / "namer_start.h5"
    build_set(start, rows, removed, marks, (looked, views), images)
    out = []
    for classes, view_count, seed in ((["car", "van"], 2, 31),
                                      (["truck", "boat", "car"], 1, 32),
                                      (["van", "truck"], 8, 33)):
        path = WORK / f"namer_{len(out)}.h5"
        shutil.copy(start, path)
        settings = S.Settings(metres=METRES, pixels=PIXELS, views=view_count,
                              epochs=2, batch=64, seed=seed)
        rng = np.random.default_rng(seed)
        seen = {}
        real_fit, real_looks = train.fit_focal, ts.TrainingSet.looks
        real_probs = classify.Classifier.probabilities
        real_scores = S.namer_scores

        def fit(torch_, X, y, split, outputs, **kw):
            seen["fit"] = {
                "X_sha256": sha(np.asarray(X, np.float32)),
                "X_shape": list(np.shape(X)),
                "y": np.asarray(y).tolist(),
                "split": np.asarray(split).tolist(), "outputs": outputs,
                "alpha": floats(np.asarray(kw["alpha"], np.float32)),
                "batch": kw["batch"], "max_epochs": kw["max_epochs"],
                "seed": kw["seed"]}
            return real_fit(torch_, X, y, split, outputs, **kw)

        def looks(self, rows_):
            seen["chosen"] = [int(r) for r in rows_]
            return real_looks(self, rows_)

        def probabilities(self, torch_, described):
            seen["test_views"] = [sha(np.asarray(d, np.float32))
                                  for d in described]
            return real_probs(self, torch_, described)

        def scores(probs, y, classes_):
            seen["test_y"] = np.asarray(y).tolist()
            return real_scores(probs, y, classes_)

        told = []
        with ts.TrainingSet(path, METRES, PIXELS) as tset, \
                mock.patch.object(train, "fit_focal", fit), \
                mock.patch.object(ts.TrainingSet, "looks", looks), \
                mock.patch.object(classify.Classifier, "probabilities",
                                  probabilities), \
                mock.patch.object(S, "namer_scores", scores):
            table = tset.table()
            made, _scores = S._fit_namer(
                torch, TRUNK, tset, table, classes, settings, rng,
                lambda text, done, total: told.append([text, done, total]),
                None)
            after = tset.table()
            described = [int(r) for r in after.looked[len(table.looked):]]
            kept = real_looks(tset, described) if described else {}
        out.append({
            "classes": classes, "settings": settings.to_dict(),
            "chosen": seen["chosen"], "described": described,
            "described_views": [[digest(kept[r][v]) for v in
                                 range(ts.VIEWS)] for r in described],
            "fit": seen["fit"], "test_views": seen.get("test_views"),
            "test_y": seen.get("test_y"), "progress": told,
            "namer": made is not None, "next": float(rng.random())})
    return {"plan": [list(p) for p in NAMER_PLAN],
            "rows": [[tokens(p), x, y, c, k, s] for p, x, y, c, k, s in rows],
            "removed": removed, "looked": looked, "cases": out}


# -- scan_job -------------------------------------------------------------------------

THRESHOLD = 0.6


def scan_sources_here():
    out = []
    for name, width, height in (("field.tif", 300, 260),
                                ("gone.tif", 500, 400),
                                ("wide.tif", 2300, 820)):
        out.append(train.Source(f"{SRC_TEXT}/{name}", Path(name).stem, "g",
                                width, height, SCALE, DEFAULT))
    return out


def record_json(record) -> dict:
    out = dict(record)
    out["image"] = tokens(out["image"])
    return out


def scan_cases(det):
    sources = scan_sources_here()
    out = []
    for views in (2, None):
        model = Model(det, namer(views) if views else None)
        told = []
        result = S.scan_job(sources, model, THRESHOLD,
                            lambda text, done, total: told.append(
                                [text, done, total]))
        for record in result.records:
            assert abs(record["score"] - THRESHOLD) > PLACE_MARGIN, record
        if views:
            # The second look decides clearly.
            for source in sources[0:1] + sources[2:3]:
                with source.resampled() as reader:
                    found = scan.find_objects(torch, TRUNK, det, source,
                                              THRESHOLD, reader=reader)
                    chips = reader.chips([q.x for q in found],
                                         [q.y for q in found], PIXELS)
                probs = model.namer.name(torch, TRUNK, chips)
                top = np.sort(probs, axis=1)
                gaps = top[:, -1] - top[:, -2]
                assert (gaps > NAMER_MARGIN).all(), gaps
        out.append({
            "views": views, "threshold": THRESHOLD,
            "records": [record_json(r) for r in result.records],
            "covered": [tokens(p) for p in result.covered],
            "unreadable": [name for name, _why in result.unreadable],
            "stopped": result.stopped, "summary": result.summary(),
            "by_image": {tokens(k): len(v) for k, v in result.by_image.items()},
            "progress": told})
    return {"sources": [{"path": tokens(s.path), "name": s.name,
                         "group": s.group, "width": s.width,
                         "height": s.height, "scale": list(s.scale)}
                        for s in sources],
            "runs": out}


# -- scan_sources ---------------------------------------------------------------------

def sources_cases():
    data = json.loads((UPDATE / "cases.json").read_text(encoding="utf-8"))
    notes_json = data["facts"]["notes"]
    notes = Notes(imported=set(notes_json["imported"]),
                  ignored={k: [tuple(p) for p in v]
                           for k, v in notes_json["ignored"].items()})
    loaded = L.LabelProject.load(UPDATE / "project.geolabel")
    D.set_resolver(lambda p: D.resolve(
        loaded.display_settings,
        loaded.images[p].group if p in loaded.images else ""))
    out = []
    try:
        for metres, pixels in ((24.0, 100), (7.5, 64)):
            sources, no_ground = S.scan_sources(
                list(loaded.images.values()), SnippetSpec(metres, pixels),
                notes)
            out.append({
                "metres": metres, "pixels": pixels, "no_ground": no_ground,
                "sources": [{"path": s.path, "name": s.name, "group": s.group,
                             "width": s.width, "height": s.height,
                             "scale": [float(v) for v in s.scale],
                             "display": s.display.to_dict(),
                             "square_px": S.square_px(
                                 s, SnippetSpec(metres, pixels))}
                            for s in sources]})
    finally:
        D.set_resolver(None)
    return out


def signature_cases(facts_list):
    facts = U.Facts([U.ImageFacts(**f) for f in facts_list])
    out = []
    for settings, classes in (
            (S.Settings(), ["car"]),
            (S.Settings(metres=7.5, pixels=64, split=[80, 10, 10], ratio=2.5,
                        batch=32, epochs=7, mining=0, second_look=False,
                        views=2), ["truck", "it's", "car"])):
        out.append({"settings": settings.to_dict(), "classes": classes,
                    "signature": S.signature(facts, settings, classes)})
    return out


def main():
    global TRUNK
    if F.NETWORK != "resnet18-imagenet-fp16":
        raise SystemExit(f"the Python app's network is {F.NETWORK}")
    OUT.mkdir(parents=True, exist_ok=True)
    TRUNK = F.load_trunk(torch)
    images = write_images()
    det = detector()
    mine = mine_cases(det)
    facts_list = []
    for f in mine["facts"]:
        g = dict(f)       # its path "{SRC}/...", the same in both apps
        g["scale"] = tuple(g["scale"])
        g["display"] = D.DisplaySettings.from_dict(g["display"])
        g["labels"] = [U.FactLabel(*lab) for lab in g["labels"]]
        g["others"] = [tuple(p) for p in g["others"]]
        g["ignored"] = [tuple(p) for p in g["ignored"]]
        facts_list.append(g)
    data = {
        "model_sha256": hashlib.sha256(MODEL.read_bytes()).hexdigest(),
        "network": F.NETWORK,
        "constants": {"min_labels": S.MIN_LABELS,
                      "mining_area": S.MINING_AREA,
                      "mined_per_image": S.MINED_PER_IMAGE,
                      "mined_floor": S.MINED_FLOOR,
                      "namer_per_class": S.NAMER_PER_CLASS,
                      "look_batch": S.LOOK_BATCH},
        "tiles": tile_cases(),
        "heads": {"detector": DETECTOR_HEAD, "namer": NAMER_HEAD,
                  "classes": CLASSES, "metres": METRES, "pixels": PIXELS},
        "images": images,
        "mine": mine,
        "mine_room": room_case(det),
        "mine_seam": seam_case(det),
        "namer": namer_cases(),
        "scan": scan_cases(det),
        "sources": sources_cases(),
        "signature": signature_cases(facts_list),
    }
    (OUT / "cases.json").write_text(json.dumps(data, indent=1) + "\n",
                                    encoding="utf-8")
    runs = data["mine"]["runs"]
    print(f"wrote {OUT}: {len(data['tiles'])} tile cases; mined "
          f"{[r['added'] for r in runs]}; "
          f"{[len(r['records']) for r in data['scan']['runs']]} proposals; "
          f"{(OUT / 'cases.json').stat().st_size} bytes")


TRUNK = None

if __name__ == "__main__":
    main()
