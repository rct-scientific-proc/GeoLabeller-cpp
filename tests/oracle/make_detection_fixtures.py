"""Find Objects' files and scores, as the Python app's app/detection makes
them, for the C++ port (raster/detector_file, core/detections,
core/detection_settings, core/detection_scores, view/detection_session,
core/python_random's choice).

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_detection_fixtures.py

It writes tests/fixtures/detection/. The files are committed, so a C++
test run needs no Python; run this again only when those modules change.

  random.json      numpy's Generator: integers(0, m + 1) (bounded) and
                   choice(n, size, replace=False) - both of its ways - one
                   after another on one generator, random() between
  rows.json        session.taught_in and choose_rows (with _some's draws)
                   on tables given row by row, and on large ones made by a
                   formula (the C++ makes them the same way)
  scores.json      average_precision, detector_scores, namer_scores and
                   scores_summary: json.dumps of each, and the text
  evaluate.json    evaluate.match, summary and per_class_recall
  settings.json    session.Settings.from_dict of JSON texts (to_dict's
                   json.dumps of each) and shares()
  project.json     class_counts, class_order, taught_classes, is_complete,
                   needs_scan and square_px on projects given as plain facts
  detections.json  the paths, record_of, write (the file's bytes before and
                   after, and Written) and read_notes
  files/           detector files: written by the Python app (format 3, with
                   and without a second look, format 1 in HDF5), damaged
                   ones, PyTorch's (formats 1 and 2, and not a detector),
                   and others; expected.json says what model.load made of
                   each - every field, each array's SHA-256 and the
                   probabilities of a few rows - or how it refused it

Numbers that have to arrive exactly are written as JSON (NaN and Infinity
as Python writes them: the C++ reads these files as Python does).
"""
import hashlib
import json
import math
import os
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path, PureWindowsPath
from types import SimpleNamespace
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app beside it - beside the main checkout when this runs in a
# helper worktree (.worktrees/<name>).
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import h5py                                                 # noqa: E402
import numpy as np                                          # noqa: E402
import torch                                                # noqa: E402

from app.detection import detections as D                   # noqa: E402
from app.detection import evaluate as E                     # noqa: E402
from app.detection import model as M                        # noqa: E402
from app.detection import session as S                      # noqa: E402
from app.detection import train as T                        # noqa: E402
from app.detection import trainingset as TS                 # noqa: E402
from app.detection.classify import Classifier               # noqa: E402
from app.detection.scan import Proposal                     # noqa: E402
from app.detection.snippet import SnippetSpec               # noqa: E402

OUT = CPP / "tests" / "fixtures" / "detection"
FILES = OUT / "files"
CREATED = datetime(2026, 12, 9, 14, 41, 0, tzinfo=timezone.utc)
UNICODE = ["vessel", "na\u00efve wharf \u2603", "\u6c7d\u8f66"]


def dump(path, value):
    path.write_text(json.dumps(value, indent=1), encoding="utf-8")


def f32(values):
    return [float(v) for v in np.asarray(values, np.float32).ravel()]


def sha(array) -> str:
    return hashlib.sha256(np.ascontiguousarray(
        np.asarray(array, np.float32)).tobytes()).hexdigest()


# -- random ------------------------------------------------------------------------

def random_cases():
    cases = []
    for seed in (0, 1, 7, 20261209):
        g = np.random.default_rng(seed)
        steps = []
        for op in [("bounded", 0), ("bounded", 1), ("bounded", 6),
                   ("choice", 10, 3), ("random",), ("bounded", 2 ** 32 - 1),
                   ("choice", 10, 0), ("choice", 1, 1), ("bounded", 2 ** 32),
                   ("choice", 100, 37), ("bounded", 2 ** 40 + 12345),
                   ("choice", 5, 5), ("random",), ("choice", 20000, 401),
                   ("choice", 20000, 400), ("choice", 10001, 9000),
                   ("choice", 10000, 9000), ("bounded", 1000),
                   ("choice", 3, 1), ("choice", 25000, 24999),
                   ("bounded", 2 ** 63 + 5), ("bounded", 2 ** 64 - 1),
                   ("bounded", 2 ** 32 - 2), ("choice", 12000, 12000)]:
            if op[0] == "bounded":
                value = int(g.integers(0, op[1] + 1, dtype=np.uint64)) \
                    if op[1] >= 2 ** 63 else int(g.integers(0, op[1] + 1))
                steps.append({"op": "bounded", "max": str(op[1]),
                              "value": str(value)})
            elif op[0] == "choice":
                picks = [int(v) for v in g.choice(op[1], op[2],
                                                  replace=False)]
                step = {"op": "choice", "n": op[1], "size": op[2],
                        "count": len(picks),
                        "sha256": hashlib.sha256(json.dumps(picks).encode())
                        .hexdigest()}
                if len(picks) <= 50:
                    step["picks"] = picks
                steps.append(step)
            else:
                steps.append({"op": "random", "value": float(g.random())})
        cases.append({"seed": seed, "steps": steps})
    return cases


# -- rows -----------------------------------------------------------------------------

def table_of(spec) -> TS.Table:
    classes = spec["classes"]
    n = len(spec["labels"])
    return TS.Table(
        classes=list(classes),
        labels=np.asarray(spec["labels"], np.uint16),
        gt=np.asarray([k == TS.LABEL for k in spec["kinds"]], bool),
        split=np.asarray(spec["split"], np.uint8),
        removed=np.asarray(spec["removed"], bool),
        label_ids=np.full(n, -1, np.int64),
        kinds=np.asarray(spec["kinds"], np.uint8),
        sources=np.zeros(n, np.int32),
        xs=np.zeros(n), ys=np.zeros(n),
        object_ids=[""] * n, source_paths=[], source_marks=[])


def formula_table(n, classes, seed):
    """A table made row by row from a formula the C++ test repeats."""
    k = len(classes)
    labels, kinds, split, removed = [], [], [], []
    for r in range(n):
        h = (r * 2654435761 + seed * 97) % 4294967296
        kind = (0 if h % 13 < 2 else 1 + (h >> 8) % 3
                if (h >> 4) % 5 else 1)
        kinds.append(kind)
        labels.append((h >> 12) % (k - 1) if kind == 0 else k - 1)
        split.append((h >> 16) % 7 % 3)
        removed.append((h >> 20) % 23 == 0)
    return {"classes": classes, "labels": labels, "kinds": kinds,
            "split": split, "removed": removed}


def chosen_json(chosen):
    rows = [int(v) for v in chosen.rows]
    out = {"count": len(rows),
           "sha256": hashlib.sha256(json.dumps(
               [rows, [int(v) for v in chosen.y],
                [int(v) for v in chosen.split]]).encode()).hexdigest(),
           "counts": json.dumps(chosen.counts())}
    if len(rows) <= 80:
        out["rows"] = rows
        out["y"] = [int(v) for v in chosen.y]
        out["split"] = [int(v) for v in chosen.split]
    return out


def rows_cases():
    rng = np.random.default_rng(5)
    small = []
    classes = ["car", "\u8239", "tree", "hard_negative"]
    for name, n in [("small", 40), ("medium", 300)]:
        kinds = [int(v) for v in rng.choice([0, 0, 1, 1, 1, 2, 3], n)]
        small.append({
            "name": name,
            "table": {"classes": classes,
                      "labels": [int(rng.integers(0, 3)) if kd == 0 else 3
                                 for kd in kinds],
                      "kinds": kinds,
                      "split": [int(v) for v in rng.integers(0, 3, n)],
                      "removed": [bool(v) for v in rng.random(n) < 0.1]}})
    # Edge tables: nothing; labels only; no labels of a class; a split
    # without labels; only mistakes.
    small.append({"name": "empty", "table": {
        "classes": ["hard_negative"], "labels": [], "kinds": [],
        "split": [], "removed": []}})
    small.append({"name": "labels only", "table": {
        "classes": ["a", "b", "hard_negative"],
        "labels": [0, 1, 0, 1, 0], "kinds": [0] * 5,
        "split": [0, 0, 1, 2, 2], "removed": [False] * 5}})
    small.append({"name": "mistakes only", "table": {
        "classes": ["a", "hard_negative"],
        "labels": [0, 0, 1, 1, 1, 1, 1, 1, 1, 1],
        "kinds": [0, 0, 3, 3, 3, 3, 3, 3, 2, 3],
        "split": [0, 1, 0, 0, 0, 0, 1, 1, 0, 2],
        "removed": [False] * 9 + [True]}})
    small.append({"name": "big", "formula": {"n": 30000,
                  "classes": ["a", "b", "c", "hard_negative"], "seed": 3}})
    small.append({"name": "huge background", "formula": {
        "n": 60000, "classes": ["x", "hard_negative"], "seed": 11}})
    cases = []
    for t in small:
        spec = t["table"] if "table" in t else formula_table(**t["formula"])
        table = table_of(spec)
        names = [c for c in spec["classes"] if c != "hard_negative"]
        for classes_, ratio, seed in [
                (names, 10.0, 0), (names, 2.5, 1), (names[:1], 0.5, 2),
                (names[::-1], 1.0, 3), ([], 3.0, 4), (names, 0.0, 5),
                (names + ["nobody"], 100.0, 6), (names, 7.0, 20261209)]:
            g = np.random.default_rng(seed)
            chosen = S.choose_rows(table, list(classes_), ratio, g)
            cases.append({"table": t["name"], "classes": list(classes_),
                          "ratio": ratio, "seed": seed,
                          "chosen": chosen_json(chosen),
                          "after": float(g.random())})
    taught = []
    for t in small:
        spec = t["table"] if "table" in t else formula_table(**t["formula"])
        table = table_of(spec)
        for order, left_out in [([], []), (["b", "car", "zz"], []),
                                (["tree"], ["car"]),
                                (spec["classes"][::-1], ["x"])]:
            settings = S.Settings(left_out=list(left_out))
            taught.append({"table": t["name"], "order": order,
                           "left_out": left_out,
                           "taught": S.taught_in(table, settings,
                                                 list(order))})
    tables = {t["name"]: {k: v for k, v in t.items() if k != "name"}
              for t in small}
    return {"tables": tables, "choose": cases, "taught": taught}


# -- scores -------------------------------------------------------------------------

def softmax_rows(logits):
    e = np.exp(logits - logits.max(axis=1, keepdims=True))
    return (e / e.sum(axis=1, keepdims=True)).astype(np.float32)


def scores_cases():
    rng = np.random.default_rng(11)
    detector = []

    def add(name, probs, y, classes, threshold):
        probs = np.asarray(probs, np.float32)
        probs = probs.reshape(len(y), -1) if len(y) else probs
        y = np.asarray(y, np.int64)
        result = S.detector_scores(probs, y, list(classes), threshold)
        detector.append({"name": name, "outputs": int(probs.shape[1]),
                         "probs": f32(probs), "y": [int(v) for v in y],
                         "classes": list(classes), "threshold": threshold,
                         "json": json.dumps(result),
                         "summary": S.scores_summary({"detector": result,
                                                      "namer": None})})

    logits = rng.normal(0, 2, (200, 4))
    add("random", softmax_rows(logits),
        rng.integers(0, 4, 200), UNICODE, 0.5)
    add("random at 0.3", softmax_rows(logits),
        rng.integers(0, 4, 200), ["a", "b", "c"], 0.3)
    # Ties: many rows of the same probabilities.
    tie = softmax_rows(np.repeat(rng.normal(0, 1, (5, 3)), 8, axis=0))
    add("ties", tie, rng.integers(0, 3, 40), ["a", "b"], 0.5)
    # The threshold met exactly in 32 bits, which in 64 it is not.
    p0 = np.float32(1.0) - np.float32(0.7)
    rows = [[p0, 0.2, 1 - p0 - 0.2]] * 3 + [[0.9, 0.05, 0.05]] * 3
    add("threshold in 32 bits", rows, [1, 0, 2, 0, 1, 0], ["a", "b"], 0.7)
    add("no test rows", np.zeros((0, 3), np.float32), [], ["a", "b"], 0.5)
    add("one class", softmax_rows(rng.normal(0, 2, (30, 2))),
        rng.integers(0, 2, 30), ["only"], 0.5)
    add("background only", np.ones((4, 1), np.float32) * 0.25,
        [0, 1, 0, 1], [], 0.5)
    add("no positives", softmax_rows(rng.normal(0, 2, (20, 3))),
        [0] * 20, ["a", "b"], 0.5)
    add("a class with none", softmax_rows(rng.normal(0, 2, (25, 4))),
        [1, 0, 1, 3, 0] * 5, ["a", "b", "c"], 0.5)
    add("names twice", softmax_rows(rng.normal(0, 2, (25, 4))),
        rng.integers(0, 4, 25), ["a", "b", "a"], 0.45)
    add("sure of everything", softmax_rows(rng.normal(0, 1, (12, 3)) +
                                           np.array([-50.0, 0, 0])),
        [1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0], ["a", "b"], 0.99)

    namer = []

    def add_namer(name, probs, y, classes):
        probs = np.asarray(probs, np.float32).reshape(len(y), -1) \
            if len(y) else np.zeros((0, len(classes)), np.float32)
        y = np.asarray(y, np.int64)
        result = S.namer_scores(probs, y, list(classes))
        namer.append({"name": name, "outputs": int(probs.shape[1]),
                      "probs": f32(probs), "y": [int(v) for v in y],
                      "classes": list(classes), "json": json.dumps(result)})

    add_namer("random", softmax_rows(rng.normal(0, 2, (60, 3))),
              rng.integers(0, 3, 60), UNICODE)
    add_namer("none", [], [], ["a", "b"])
    add_namer("one class", softmax_rows(rng.normal(0, 2, (7, 1))),
              [0] * 7, ["only"])
    add_namer("ties", np.full((6, 3), 1 / 3, np.float32), [0, 1, 2, 0, 1, 2],
              ["a", "b", "c"])

    ap = []
    for name, scores, truth in [
            ("simple", [0.9, 0.8, 0.7, 0.6], [1, 0, 1, 0]),
            ("ties", [0.5, 0.5, 0.5, 0.2, 0.2], [0, 1, 1, 0, 1]),
            ("none true", [0.3, 0.2], [0, 0]),
            ("all true", [0.1, 0.4, 0.3], [1, 1, 1]),
            ("one", [0.5], [1]),
            ("zeros", [0.0, -0.0, 0.0, 1.0], [1, 0, 1, 0]),
            ("nan", [0.5, float("nan"), 0.7, float("nan"), 0.1],
             [1, 1, 0, 1, 0]),
            ("long", list(rng.random(1000)), list(rng.random(1000) < 0.3)),
            ("long ties", list(np.round(rng.random(700), 1)),
             list(rng.random(700) < 0.5))]:
        s = np.asarray(scores, np.float32)
        t = np.asarray(truth, bool)
        ap.append({"name": name, "scores": f32(s),
                   "truth": [bool(v) for v in t],
                   "value": S.average_precision(s, t)})

    summaries = []
    for name, scores in [
            ("none", None), ("empty", {}), ("no detector", {"detector": None}),
            ("crafted", {"detector": {
                "labels": 12, "hard_negatives": 120, "threshold": 0.5,
                "recall": 0.125, "precision": 0.135, "false_alarms": 0.005,
                "average_precision": 0.945, "class_right": None},
                "namer": {"labels": 3, "right": 0.6667}}),
            ("whole numbers", {"detector": {
                "labels": 1, "hard_negatives": 0, "threshold": 1,
                "recall": 1, "precision": 0, "false_alarms": None,
                "average_precision": 1, "class_right": 1},
                "namer": {"labels": 0, "right": None}}),
            ("halves", {"detector": {
                "labels": 2, "hard_negatives": 4, "threshold": 0.125,
                "recall": 0.005, "precision": 0.015, "false_alarms": 0.025,
                "average_precision": 0.125, "class_right": 0.995},
                "namer": None}),
            ("text counts", {"detector": {
                "labels": "12", "hard_negatives": 3.5, "threshold": 0.055,
                "recall": 0.999, "precision": 1.0, "false_alarms": 0.0,
                "average_precision": 0.995, "class_right": 0.5}})]:
        summaries.append({"name": name, "scores": json.dumps(scores),
                          "text": S.scores_summary(scores)})
    return {"detector": detector, "namer": namer, "average_precision": ap,
            "summary": summaries}


# -- evaluate -----------------------------------------------------------------------

def evaluate_cases():
    rng = np.random.default_rng(29)
    cases = []

    def add(name, proposals, known, images, threshold=0.5):
        props = [Proposal(SimpleNamespace(name=p[0]), p[1], p[2], p[3], p[4],
                          0.0) for p in proposals]
        knowns = [E.Known(*k) for k in known]
        records = E.match(props, knowns)
        cases.append({
            "name": name, "proposals": proposals,
            "known": [[k.image, k.x, k.y, k.class_name, k.radius, k.decoy]
                      for k in knowns],
            "images": images, "threshold": threshold,
            "records": json.dumps(records),
            "summary": json.dumps(E.summary(records, knowns, images)),
            "per_class": json.dumps(E.per_class_recall(records, knowns,
                                                       threshold))})

    names = ["scene_01", "scene_02", "\u573a\u666f_03"]
    classes = ["car", "boat", "plane"]
    known = []
    for name in names:
        for _ in range(12):
            known.append([name, float(rng.uniform(0, 1000)),
                          float(rng.uniform(0, 1000)),
                          classes[int(rng.integers(0, 3))],
                          float(rng.uniform(10, 40)),
                          bool(rng.random() < 0.2)])
    proposals = []
    for k in known:
        for _ in range(int(rng.integers(0, 3))):
            proposals.append([k[0], k[1] + float(rng.normal(0, 15)),
                              k[2] + float(rng.normal(0, 15)),
                              classes[int(rng.integers(0, 3))],
                              float(np.float32(rng.random()))])
    for _ in range(25):
        proposals.append([names[int(rng.integers(0, 3))],
                          float(rng.uniform(0, 1000)),
                          float(rng.uniform(0, 1000)),
                          classes[int(rng.integers(0, 3))],
                          float(rng.random())])
    proposals.append(["elsewhere", 5.0, 5.0, "car", 0.9])
    add("random", proposals, known, 4)
    add("random at 0.7", proposals, known, 4, 0.7)
    add("no proposals", [], known, 3)
    add("nothing known", proposals[:10], [], 3)
    add("nothing at all", [], [], 0)
    # Ties: equal scores, two objects in reach of one proposal, a whole
    # number radius, a proposal on the edge of the radius.
    add("ties", [["a", 10.0, 10.0, "car", 0.5], ["a", 10.0, 10.0, "boat", 0.5],
                 ["a", 13.0, 14.0, "car", 0.8], ["a", 30.0, 0.0, "car", 0.5],
                 ["a", 100.0, 100.0, "car", 0.3]],
        [["a", 10.0, 10.0, "car", 5, False], ["a", 12.0, 12.0, "boat", 5.0,
                                               False],
         ["a", 33.0, 4.0, "car", 5, False], ["a", 100.0, 103.0, "x", 3.0,
                                              True]], 1, 0.3)
    return cases


# -- settings -------------------------------------------------------------------------

def settings_cases():
    texts = [
        "{}", "null", "[1, 2]", '"text"',
        json.dumps(S.Settings().to_dict()),
        json.dumps({"metres": 24.5, "pixels": 64, "left_out": ["b", "a"],
                    "split": [60, 20, 20], "ratio": 5.0, "batch": 128,
                    "epochs": 30, "mining": 2, "second_look": False,
                    "views": 2, "threshold": 0.35, "seed": 42}),
        '{"metres": "25", "pixels": "64", "ratio": "7.5", "seed": "12"}',
        '{"metres": 0}', '{"metres": NaN}', '{"metres": Infinity}',
        '{"pixels": -3, "batch": 99999}', '{"pixels": 0.5}',
        '{"pixels": 12.9, "epochs": 0, "batch": 1}',
        '{"split": [50, 20, 20]}', '{"split": [0, 50, 50]}',
        '{"split": [100, 0, 0]}', '{"split": [70.9, 15, 15]}',
        '{"split": "abc"}', '{"split": [60, 20]}', '{"split": [60, 50, -10]}',
        '{"split": {"60": 1, "30": 2, "10": 3}}', '{"split": "721"}',
        '{"split": [60, "30", 10]}', '{"split": [60, null, 40]}',
        '{"views": 3}', '{"views": 2}', '{"views": true}', '{"views": "1"}',
        '{"mining": 9}', '{"mining": -1}', '{"mining": 2.7}',
        '{"ratio": 0.5}', '{"ratio": NaN}', '{"ratio": Infinity}',
        '{"ratio": -Infinity}', '{"ratio": 250}',
        '{"threshold": 2}', '{"threshold": null}', '{"threshold": 0.01}',
        '{"threshold": NaN}', '{"threshold": false}',
        '{"second_look": 0}', '{"second_look": "no"}',
        '{"second_look": []}', '{"second_look": {"a": 1}}',
        '{"left_out": ["a", 1, null, true, 2.5, "\\u00e9t\\u00e9"]}',
        '{"left_out": "abc"}', '{"left_out": {"a": 1}}',
        '{"seed": 7.9}', '{"seed": "x"}', '{"seed": -5}', '{"seed": true}',
        '{"unknown": 5, "spec": 3, "to_dict": 1, "shares": [1]}',
        '{"batch": "64.5", "epochs": " 12 ", "mining": "1_0"}',
        # 2026-12-09: an infinite number for a whole one escaped as
        # OverflowError, and "__class__" crashed in setattr.
        '{"pixels": Infinity, "metres": 12}', '{"seed": -Infinity}',
        '{"batch": Infinity, "epochs": 50}',
        '{"split": [Infinity, 15, 15]}', '{"mining": -Infinity}',
        '{"__class__": "x", "epochs": 7}',
        '{"__dict__": 1, "__init__": 2, "__module__": "m", "views": 1}',
        # 2026-12-10: "false" read as true, NaN passed for the ratio and
        # the threshold, and a negative seed made every training fail.
        '{"second_look": "false"}', '{"second_look": "TRUE"}',
        '{"second_look": " false"}', '{"second_look": ""}',
        '{"second_look": null}', '{"second_look": 2}',
        '{"second_look": 1.0}', '{"second_look": 0.0}',
        '{"second_look": NaN}', '{"second_look": "\\u00e9"}',
        '{"seed": 9223372036854775807}', '{"seed": 9223372036854775808}',
        '{"seed": -1, "ratio": NaN, "threshold": NaN, "epochs": 9}',
        '{"metres": -Infinity}',
    ]
    cases = []
    for text in texts:
        settings = S.Settings.from_dict(json.loads(text))
        cases.append({"input": text,
                      "output": json.dumps(settings.to_dict()),
                      "shares": list(settings.shares())})
    return cases


# -- the project ---------------------------------------------------------------------

def project_cases():
    def label(id_, name, review=""):
        return SimpleNamespace(id=id_, class_name=name, review=review)

    images = []
    lid = 1
    plan = [
        ("img_a", "", False, [("car", 12, ""), ("boat", 3, "rejected"),
                              ("tree", 2, "accepted")]),
        ("img_b", "g1", False, [("car", 4, "recheck"), ("\u8239", 11, "")]),
        ("img_c", "g1", True, []),
        ("img_d", "g2", False, []),
        ("img_e", "g2", True, [("boat", 9, "")]),
        ("img_f", "", False, [("zebra", 10, ""), ("apple", 3, "")]),
        ("img_g", "", False, [("car", 2, "")]),
    ]
    for name, group, hard, groups in plan:
        labels = []
        for cls, count, review in groups:
            for _ in range(count):
                labels.append(label(lid, cls, review))
                lid += 1
        images.append(SimpleNamespace(path=f"C:/data/{name}.tif", name=name,
                                      group=group, labels=labels,
                                      hard_negative_source=hard))
    project = SimpleNamespace(classes=["tree", "car", "boat"],
                              images={im.path: im for im in images})
    facts = {"classes": project.classes,
             "images": [{"path": im.path, "hard_negative_source":
                         im.hard_negative_source,
                         "labels": [[lb.id, lb.class_name, lb.review]
                                    for lb in im.labels]} for im in images]}
    # The labels of img_g all came from proposals; one of img_b's did.
    imported = {lb.id for lb in images[6].labels} | {images[1].labels[0].id}
    notes = D.Notes(imported=set(imported))
    out = {"project": facts, "imported": sorted(imported),
           "class_counts": dict(S.class_counts(project)),
           "class_order": S.class_order(project), "taught": [],
           "images": [{"path": im.path,
                       "complete": S.is_complete(im, notes),
                       "complete_without_notes": S.is_complete(im, D.Notes()),
                       "needs_scan": S.needs_scan(im, notes)}
                      for im in images],
           "square_px": []}
    for left_out in ([], ["car"], ["zebra", "\u8239", "nobody"]):
        out["taught"].append({"left_out": left_out, "taught": S.taught_classes(
            project, S.Settings(left_out=list(left_out)), notes)})
    for scale, metres, pixels in [((0.5, 0.25), 30.0, 100),
                                  ((3.0, 3.0), 12.5, 64),
                                  ((0.0, 1.0), 30.0, 100),
                                  ((-2.0, 1.0), 30.0, 100),
                                  ((1e-12, 1.0), 10.0, 7)]:
        source = SimpleNamespace(scale=scale)
        out["square_px"].append({"scale": list(scale), "metres": metres,
                                 "pixels": pixels, "value": S.square_px(
                                     source, SnippetSpec(metres, pixels))})
    return out


# -- the proposals file ---------------------------------------------------------------

class FixedTime:
    @staticmethod
    def now(tz=None):
        return CREATED


def proposal_records(items):
    """record_of's records for [path, width, height, x, y, class, score,
    class_score, square_px] - and, given a tenth, the record written with
    that note already (a run that kept a reviewed spot)."""
    out = []
    for item in items:
        path, width, height, x, y, cls, score, class_score, square = item[:9]
        source = SimpleNamespace(path=path, width=width, height=height)
        record = D.record_of(Proposal(source, x, y, cls, score, class_score),
                             source, square)
        if len(item) > 9:
            record["review"] = item[9]
        out.append(record)
    return out


def detections_cases(work: Path):
    paths = []
    for project in ["C:/p/survey.geolabel", "C:\\p\\a.b.geolabel",
                    "D:/x/no_suffix", "C:/p/.hidden", "relative/one.geolabel",
                    "C:/\u00e9t\u00e9/\u6c7d.geolabel"]:
        paths.append({"project": project,
                      "proposals": str(D.proposals_path(project)),
                      "detector": str(D.detector_path(project))})
    # kept_detector on real folders: h5, pt, both, none.
    kept = []
    for i, (h5, pt) in enumerate([(True, False), (False, True), (True, True),
                                  (False, False)]):
        project = work / f"kept{i}" / "survey.geolabel"
        project.parent.mkdir(parents=True, exist_ok=True)
        if h5:
            D.detector_path(project).write_bytes(b"x")
        if pt:
            project.with_name("survey" + D.OLD_DETECTOR_SUFFIX).write_bytes(b"x")
        found = D.kept_detector(project)
        kept.append({"case": i, "h5": h5, "pt": pt,
                     "found": None if found is None else found.name})

    record_inputs = [
        ["C:/data/scene_01.tif", 8192, 6144, 1812.4049, 640.915, "vessel",
         0.97314, 0.88125, 75.0],
        ["C:/data/scene_01.tif", 8192, 6144, 0.005, 2.675, "vessel",
         0.125, 0.135, 33.3],
        ["C:/data/\u573a\u666f.tif", 100, 50, 12.345, 99.995, "\u6c7d\u8f66",
         0.5, 0.995, 1.25],
        ["C:/data/scene_02.tif", 640, 480, 300.0, 200.0, "na\u00efve",
         0.00049999, 1.0, 101.0],
    ]
    records = proposal_records(record_inputs)

    writes = []

    def write_case(name, earlier, items, covered, images, meta=None,
                   tolerance=8.0):
        path = work / f"write_{len(writes)}.detections.json"
        if earlier is not None:
            path.write_bytes(earlier if isinstance(earlier, bytes)
                             else earlier.encode("utf-8"))
        with mock.patch.object(D, "datetime", FixedTime):
            written = D.write(path, proposal_records(items), covered, images,
                              meta, tolerance)
        writes.append({"name": name,
                       "earlier": None if earlier is None else
                       (earlier.decode("latin-1") if isinstance(earlier, bytes)
                        else earlier),
                       "earlier_bytes": earlier is None or
                       isinstance(earlier, bytes),
                       "proposals": items, "covered": covered,
                       "images": images, "meta": meta, "tolerance": tolerance,
                       "after": path.read_bytes().decode("utf-8"),
                       "written": [written.chips, written.kept,
                                   written.elsewhere],
                       "set_aside": written.set_aside})
        if written.set_aside:
            kept = (path.parent / written.set_aside).read_bytes()
            assert kept == (earlier if isinstance(earlier, bytes)
                            else earlier.encode("utf-8")), name

    A, B, C = ("C:/data/scene_01.tif", "C:/data/scene_02.tif",
               "C:/data/scene_03.tif")
    first = [[A, 1000, 800, 100.0, 100.0, "car", 0.9, 0.8, 40.0],
             [A, 1000, 800, 500.0, 300.0, "boat", 0.6, 0.7, 40.0],
             [B, 900, 700, 50.0, 60.0, "car", 0.7, 0.9, 40.0],
             [C, 900, 700, 10.0, 10.0, "car", 0.55, 0.5, 40.0]]
    write_case("fresh", None, first, [A, B, C], [A, B, C])
    earlier = json.dumps({"created": "2026-12-01T00:00:00Z",
                          "creator": "GeoLabeller 3.0.0",
                          "chips": [
        {**r, "review": rv} if rv else r for r, rv in zip(
            proposal_records(first + [[A, 1000, 800, 700.0, 700.0, "car",
                                       0.5, 0.5, 40.0],
                                      ["C:/elsewhere/scene_09.tif", 10, 10,
                                       1.0, 1.0, "car", 0.5, 0.5, 4.0]]),
            [{"became": "ignore", "by": "R", "at": "t1"},
             {"became": "boat", "label_id": 12, "label_x": 501.0,
              "label_y": 299.0, "by": "R", "at": "t2", "extra": [1]},
             None,
             {"became": "car", "label_id": 30, "by": "S", "at": "t3"},
             {"became": "ignore", "by": "R", "at": "t4"},
             None])], "x_tool": {"kept": True}}, indent=1)
    again = [[A, 1000, 800, 104.0, 98.0, "car", 0.92, 0.8, 40.0],
             [A, 1000, 800, 519.0, 300.0, "boat", 0.61, 0.7, 40.0],
             [A, 1000, 800, 50.0, 50.0, "car", 0.51, 0.7, 40.0],
             [B, 900, 700, 52.0, 61.0, "car", 0.71, 0.9, 40.0]]
    write_case("again on A and B", earlier, again, [A, B], [A, B, C])
    write_case("again, tolerance 2", earlier, again, [A, B], [A, B, C],
               tolerance=2.0)
    write_case("no proposals", earlier, [], [A, B, C], [A, B, C],
               {"model": "detector", "created": "kept"})
    write_case("images none: the covered", earlier, again[:2], [A], [])
    write_case("not json", "{ nope", first[:2], [A], [A, B])
    write_case("not utf-8", b"\xff\xfe\x00junk", first[:1], [A], [A])
    write_case("not chips", '{"items": 5}', first[:1], [A], [A])
    # A note whose label id is an infinite number: not a file to write
    # over either (2026-12-09).
    write_case("a note that cannot be read", json.dumps({"chips": [
        {**proposal_records(first[:1])[0],
         "review": {"became": "car", "label_id": float("inf")}}]}),
        first[:1], [A], [A])
    write_case("meta", None, first[:1], [A], [A],
               {"chips": "replaced", "creator": "someone", "\u00e9": 1})
    # Same-named images in two folders: the record names one by its tail.
    D1, D2 = "C:/one/x/scene.tif", "C:/two/y/scene.tif"
    earlier2 = json.dumps([
        {**proposal_records([["D:/y/scene.tif", 10, 10, 5.0, 5.0, "car",
                              0.5, 0.5, 8.0]])[0],
         "review": {"became": "ignore"}},
        {**proposal_records([["scene.tif", 10, 10, 9.0, 9.0, "car",
                              0.5, 0.5, 8.0]])[0],
         "review": {"became": "car", "label_id": 4}}], ensure_ascii=False)
    write_case("two of one name", earlier2,
               [[D2, 10, 10, 5.5, 5.5, "car", 0.6, 0.6, 8.0]], [D2], [D1, D2])
    # A record the run wrote with its note already takes the nearest note
    # in reach (merged in), before the others are given theirs.
    write_case("noted already", earlier, [
        [A, 1000, 800, 101.0, 101.0, "car", 0.9, 0.8, 40.0],
        [A, 1000, 800, 99.0, 99.0, "car", 0.9, 0.8, 40.0,
         {"became": "car", "label_id": 99, "by": "Q", "at": "t9",
          "other": 1}],
        [A, 1000, 800, 509.0, 301.0, "boat", 0.6, 0.7, 4.0]], [A], [A, B, C])
    write_case("unicode", None, [[
        "C:/\u00e9t\u00e9/\u573a.tif", 10, 10, 1.0, 2.0, "\u6c7d\u8f66",
        0.3, 0.4, 2.0]], ["C:/\u00e9t\u00e9/\u573a.tif"], [])

    notes = []
    for i, (text, images) in enumerate([
            (earlier, [A, B, C]), (earlier, [A]), (earlier2, ["C:/two/y/scene.tif",
                                                          "C:/one/x/scene.tif"]),
            ("[]", [A]), ("nonsense", [A]),
            (json.dumps([{"image": None, "file": A, "x": 1, "y": 2,
                          "class": "car", "review": {"became": "ignore"}},
                         {"file": A, "x": 3, "y": 4, "class": "car",
                          "review": {"became": "ignore"}},
                         {"image": A, "x": 5, "y": 6, "class": "car",
                          "review": {"became": "car", "label_id": 7.0}},
                         {"image": A, "x": 7, "y": 8, "class": "car",
                          "review": {"became": "car"}}]), [A, "C:/x/None"]),
            (None, [A])]):
        path = work / f"notes_{i}.json"
        if text is not None:
            path.write_text(text, encoding="utf-8")
        got = D.read_notes(path, images)
        notes.append({"text": text, "images": images,
                      "imported": sorted(got.imported),
                      "ignored": {k: [list(p) for p in v]
                                  for k, v in got.ignored.items()},
                      "noted": got.noted})
    return {"paths": paths, "kept": kept,
            "records": {"inputs": record_inputs,
                        "json": [json.dumps(r) for r in records]},
            "writes": writes, "notes": notes,
            "creator": f"GeoLabeller {D.app_version()}",
            "created": CREATED.strftime("%Y-%m-%dT%H:%M:%SZ")}


# -- detector files --------------------------------------------------------------------

def head_with(inputs, outputs, seed):
    torch.manual_seed(seed)
    head = T.make_head(torch, inputs, outputs)
    head.eval()
    return head


def detector_model(inputs, classes, namer_classes, seed, scores=True):
    rng = np.random.default_rng(seed)
    mean = rng.normal(0, 1, inputs).astype(np.float32)
    std = (rng.random(inputs) + 0.5).astype(np.float32)
    detector = T.Detector(
        SnippetSpec(24.5, 64), list(classes), mean, std,
        head_with(inputs, len(classes) + 1, seed),
        {"epochs": 12, "best_epoch": 9, "validation_loss": 0.01234,
         "labels": 40, "hard_negatives": 400, "mined": [17, 0],
         "split": {"train": {"labels": 28, "hard_negatives": 280}}})
    namer = None
    if namer_classes:
        namer = Classifier(list(namer_classes),
                           head_with(inputs, len(namer_classes), seed + 1),
                           rng.normal(0, 1, inputs).astype(np.float32),
                           (rng.random(inputs) + 0.5).astype(np.float32), 8)
    settings = S.Settings(metres=24.5, pixels=64, left_out=["\u00e9t\u00e9"],
                          seed=3).to_dict()
    score = None
    if scores:
        probs = softmax_rows(rng.normal(0, 2, (30, len(classes) + 1)))
        score = {"detector": S.detector_scores(
            probs, rng.integers(0, len(classes) + 1, 30), list(classes), 0.5),
            "namer": None}
    return M.Model(detector, namer, settings, "a1b2c3", None,
                   {"labels": 40, "hard_negatives": 400, "images": 7,
                    "split": {"train": {"labels": 28}}},
                   "2026-12-09T14:41:00Z", score,
                   "C:\\p\\survey.training-24.5m-64px.h5")


def describe_model(model, X):
    def head_json(head, mean, std):
        state = head.state_dict()
        return {name: {"shape": list(state[key].shape),
                       "sha256": sha(state[key].numpy())}
                for name, key in M._LAYERS} | {
            "mean": {"shape": list(np.shape(mean)), "sha256": sha(mean)},
            "std": {"shape": list(np.shape(std)), "sha256": sha(std)}}
    d = model.detector
    out = {"classes": d.classes, "metres": d.spec.metres,
           "pixels": d.spec.pixels, "report": json.dumps(d.report),
           "settings": json.dumps(model.settings),
           "signature": model.signature, "check": json.dumps(model.check),
           "counts": json.dumps(model.counts),
           "trained_at": model.trained_at,
           "scores": json.dumps(model.scores),
           "training_set": model.training_set,
           "detector": head_json(d.head, d.mean, d.std),
           "X": f32(X), "rows": int(X.shape[0]),
           "probabilities": f32(d.probabilities(torch, X))}
    if model.namer is not None:
        n = model.namer
        out["namer"] = {"classes": n.classes, "views": n.views,
                        "net_px": n.net_px,
                        "head": head_json(n.head, n.mean, n.std),
                        "probabilities": f32(n.probabilities(torch, [X]))}
    return out


def detector_files(work: Path):
    FILES.mkdir(parents=True, exist_ok=True)
    for old in FILES.iterdir():
        old.unlink()
    rng = np.random.default_rng(41)
    expected = {}

    def outcome(name, path):
        try:
            model = M.load(torch, path)
        except Exception as exc:  # noqa: BLE001 - what the C++ must match
            expected[name] = {"error": type(exc).__name__, "text": str(exc)}
            return
        X = rng.normal(0, 1, (5, model.detector.mean.shape[-1])).astype(
            np.float32)
        expected[name] = {"model": describe_model(model, X)}

    with mock.patch.object(M, "datetime", FixedTime):
        full = detector_model(8, UNICODE, UNICODE[:2] + ["\U0001f6a2 ship"],
                              7)
        M.save(torch, full, FILES / "python_full.h5")
        outcome("python_full.h5", FILES / "python_full.h5")
        plain = detector_model(6, ["only"], None, 9, scores=False)
        plain.settings, plain.counts, plain.detector.report = {}, {}, {}
        plain.trained_at, plain.training_set = "", ""
        M.save(torch, plain, FILES / "python_plain.h5")
        outcome("python_plain.h5", FILES / "python_plain.h5")

    # Damaged and odd files: python_full.h5 with edits, given as data so the
    # C++ test makes each file the same way (the files are not committed).
    edits = {
        "format1": [["set", "/", "format", 1]],
        "format4": [["set", "/", "format", 4]],
        "format_text": [["set", "/", "format", "3"]],
        "format_nan": [["set", "/", "format", float("nan")]],
        # 2026-12-09: an HDF5 file of format 1 or 2 read as 3, and a word or
        # an infinity escaped as int()'s own errors.
        "format2": [["set", "/", "format", 2]],
        "format_word": [["set", "/", "format", "three"]],
        "format_inf": [["set", "/", "format", float("inf")]],
        "no_mark": [["del_attr", "/", "mark"]],
        "other_mark": [["set", "/", "mark", "MIC"]],
        "fixed_text": [["set_bytes", "/", "mark", M.MARK],
                       ["set_bytes", "/", "signature", "fixed"]],
        "number_texts": [["set", "/", "signature", 12],
                         ["set", "/", "trained_at", 2.5],
                         ["set", "/", "metres", "30"],
                         ["set", "/", "pixels", 64.9]],
        "no_classes": [["del_attr", "/", "classes"]],
        "bad_json": [["set", "/", "classes", "[oops"]],
        "int_classes": [["set", "/", "classes", "5"]],
        "text_classes": [["set", "/", "classes", '"abc"']],
        "metres0": [["set", "/", "metres", 0.0]],
        "pixels_text": [["set", "/", "pixels", "6x"]],
        "pixels_nan": [["set", "/", "pixels", float("nan")]],
        "wrong_outputs": [["set", "/", "classes", '["a", "b"]']],
        "no_detector": [["del", "/detector"]],
        "no_bias": [["del", "/detector/layer1_bias"]],
        "no_std": [["del", "/detector/std"]],
        "bias5": [["zeros", "/detector/layer1_bias", [5]]],
        "two_mismatches": [["zeros", "/detector/layer1_bias", [5]],
                           ["zeros", "/detector/layer2_bias", [4, 1]]],
        "flat_weight": [["zeros", "/detector/layer1_weight", [256]]],
        # 2026-12-09: a mean or std of another size read, to fail at first
        # use (python_full's heads have 8 inputs).
        "mean_short": [["zeros", "/detector/mean", [7]]],
        "std_column": [["zeros", "/detector/std", [8, 1]]],
        "std_scalar": [["zeros", "/detector/std", []]],
        "namer_mean_long": [["zeros", "/namer/mean", [9]]],
        "mean_short_no_std": [["zeros", "/detector/mean", [7]],
                              ["del", "/detector/std"]],
        "float64_weights": [["float64", "/detector/layer2_bias", 1e-9]],
        "no_report": [["del_attr", "/", "report"]],
        "report_list": [["set", "/", "report", '[["a", 1], ["b", [2]]]']],
        "report_text": [["set", "/", "report", '"text"']],
        "report_pairs": [["set", "/", "report", '[["a", 1, 2]]']],
        "scores_list": [["set", "/", "scores", "[1]"]],
        "check_given": [["set", "/", "check", '{"recall": 0.5}']],
        "settings_false": [["set", "/", "settings", "0"]],
        "no_views": [["del_attr", "/namer", "views"]],
        "namer_outputs": [["set", "/namer", "classes", '["a"]']],
        "no_training_set": [["del_attr", "/", "training_set"]],
        "no_creator": [["del_attr", "/", "creator"],
                       ["del_attr", "/", "network"]],
        "no_namer": [["del", "/namer"]],
    }

    def apply(f, op):
        kind, where = op[0], op[1]
        if kind == "set":
            f[where].attrs[op[2]] = op[3]
        elif kind == "set_bytes":
            f[where].attrs[op[2]] = np.bytes_(op[3].encode("utf-8"))
        elif kind == "del_attr":
            del f[where].attrs[op[2]]
        elif kind == "del":
            del f[where]
        elif kind == "zeros":
            del f[where]
            f.create_dataset(where, data=np.zeros(op[2], np.float32))
        elif kind == "float64":
            data = np.asarray(f[where], np.float64) + op[2]
            del f[where]
            f.create_dataset(where, data=data)

    for name, ops in edits.items():
        target = work / f"{name}.h5"
        target.write_bytes((FILES / "python_full.h5").read_bytes())
        with h5py.File(target, "a") as f:
            for op in ops:
                apply(f, op)
        outcome(name, target)
    dump(FILES / "edits.json", edits)

    # Not format 3.
    (FILES / "empty.h5").write_bytes(b"")
    outcome("empty.h5", FILES / "empty.h5")
    (FILES / "text.h5").write_bytes(b"hello, not a detector\n")
    outcome("text.h5", FILES / "text.h5")
    with h5py.File(FILES / "training_set.h5", "w") as f:
        f.attrs["geolabeller_training"] = 1
        f.create_dataset("labels", data=np.zeros(3, np.uint16))
    outcome("training_set.h5", FILES / "training_set.h5")
    # PyTorch's: a detector of format 2 (and 1), and a list.
    small = head_with(4, 2, 3)
    namer = head_with(4, 1, 4)
    for fmt in (1, 2):
        data = {"format": fmt, "creator": "GeoLabeller 2.11.7",
                "trained_at": "2026-12-01T00:00:00Z", "metres": 30.0,
                "pixels": 100, "classes": ["car"],
                "head": {k: v.detach().clone()
                         for k, v in small.state_dict().items()},
                "mean": torch.zeros(4), "std": torch.ones(4),
                "report": {}, "settings": {}, "signature": "s",
                "check": None, "counts": {}, "scores": None,
                "training_set": ""}
        if fmt == 2:
            data["namer"] = {"classes": ["car"],
                             "head": {k: v.detach().clone()
                                      for k, v in namer.state_dict().items()},
                             "mean": torch.zeros(4), "std": torch.ones(4),
                             "views": 8, "net_px": 224}
        torch.save(data, FILES / f"old_format{fmt}.detector.pt")
        outcome(f"old_format{fmt}.detector.pt",
                FILES / f"old_format{fmt}.detector.pt")
    torch.save([1, 2, 3], FILES / "list.pt")
    outcome("list.pt", FILES / "list.pt")
    torch.save({"format": 7, "metres": 1}, FILES / "format7.pt")
    outcome("format7.pt", FILES / "format7.pt")
    # The text names the path that was asked for. It is recorded from this
    # repository's root, spelled as Windows spells it, so the fixture holds
    # no folder of the machine it was made on: the test makes the text for
    # its own path and checks the shape of this one.
    missing = PureWindowsPath(*(FILES / "missing.h5").relative_to(CPP).parts)
    expected["missing.h5"] = {"error": "FileNotFoundError",
                              "text": "no file " + str(missing)}
    dump(FILES / "expected.json", expected)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="geolabeller_detection_oracle_"))
    dump(OUT / "random.json", random_cases())
    dump(OUT / "rows.json", rows_cases())
    dump(OUT / "scores.json", scores_cases())
    dump(OUT / "evaluate.json", evaluate_cases())
    dump(OUT / "settings.json", settings_cases())
    dump(OUT / "project.json", project_cases())
    dump(OUT / "detections.json", detections_cases(work))
    detector_files(work)
    total = sum(p.stat().st_size for p in OUT.rglob("*") if p.is_file())
    print(f"wrote {OUT} ({total:,} bytes)")


if __name__ == "__main__":
    main()
