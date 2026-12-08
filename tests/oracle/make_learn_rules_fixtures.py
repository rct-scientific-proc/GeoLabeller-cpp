"""Expected results for the C++ learning rules (core/learn_examples.h,
core/python_random.h, learn/chip_learner.h, learn/learn_report.h,
raster/chip_store.h), written by the Python app's
app/model_review/learner.py, snippet_store.py and learn_window.py, and by
the libraries they lean on: Python's random, numpy's default_rng, Pillow.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_learn_rules_fixtures.py

It writes tests/fixtures/learn_rules/. The files are committed, so a C++
test run needs no Python; run this again only when those modules change.

What it writes:
  random.json     random.Random(seed): its words, getrandbits and sample
                  (both of sample's ways); numpy's default_rng(seed): the
                  state it starts in, its raw words, shuffles one after
                  another on one generator, random()
  examples.json   gather_examples over projects and chips (every chip
                  field), with labels_per_class and seed; readiness
  *.geolabel      the projects examples.json names
  split.json      Learner.train up to the fit, through the app's own code
                  with the chips, the features and the fit stood in for:
                  the classes, what was left out and in what order, the
                  examples kept, the hold-out split, the order trained on,
                  the class weights; then the report from predictions
                  given for the held-out chips - every field, summary(),
                  precision_recall() and the Results window's cells
                  (LearnWindow.set_report); and the refusals' texts
  pixels.json     the eight views of a chip (_each_view); Pillow's BOX
                  resize to 64 px (snippet_store._resized); the store's
                  file names (SnippetStore.file_for) and chip keys
  texts.json      name_of, Suggestion.describe, threshold_line (the
                  Results window's last line)
  curves.json     what CurveView draws for a history, call by call

A chip's pixels are made by formulas the C++ test repeats; a picture is
compared by the SHA-256 of its bytes.
"""
import hashlib
import json
import math
import os
import random
import sys
import tempfile
from collections import Counter
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app, beside this repository (or beside the checkout a
# worktree under .worktrees/ belongs to).
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
import torch                                                # noqa: E402
from PIL import Image                                       # noqa: E402

import app  # noqa: E402,F401 - the C++ runtime before PyQt5
from PyQt5.QtWidgets import QApplication                    # noqa: E402

_qt = QApplication.instance() or QApplication(sys.argv)

from app import display_settings as ds                      # noqa: E402
from app import labels as L                                 # noqa: E402
from app.model_review import learn_window, learner          # noqa: E402
from app.model_review import snippet_store                  # noqa: E402
from app.model_review.ledger import IGNORE, Verdict         # noqa: E402
from app.model_review.source import Chip                    # noqa: E402

OUT = CPP / "tests" / "fixtures" / "learn_rules"
OUT.mkdir(parents=True, exist_ok=True)

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid


def num(value):
    value = float(value)
    if math.isnan(value):
        return "nan"
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    return value


def write(name, data):
    (OUT / name).write_text(json.dumps(data, indent=1) + "\n",
                            encoding="utf-8")


# -- random ------------------------------------------------------------------

def random_cases():
    out = {"python": [], "numpy": []}
    for seed in (0, 1, 12345, 2 ** 40 + 7):
        rng = random.Random(seed)
        words = [rng.getrandbits(32) for _ in range(8)]
        bits = []
        for k in (1, 5, 17, 31, 32, 33, 48, 64):
            bits.append([k, str(rng.getrandbits(k))])
        samples = []
        # One generator through every sample, as gather_examples draws
        # class after class: small populations take the pool way, large
        # ones (n above 21 + 4 ** ceil(log4(3k))) the set way.
        for n, k in ((10, 3), (21, 5), (22, 6), (100, 6), (85, 6), (86, 6),
                     (7, 7), (1, 1), (50, 0), (600, 500), (4200, 500),
                     (30000, 500), (5000, 1), (3, 2), (70000, 40)):
            samples.append({"n": n, "k": k,
                            "got": rng.sample(range(n), k)})
        out["python"].append({"seed": seed, "words": words, "bits": bits,
                              "samples": samples,
                              "after": rng.getrandbits(32)})
    for seed in (0, 1, 7, 2 ** 32 + 5, 2 ** 63 + 11):
        g = np.random.default_rng(seed)
        state = g.bit_generator.state["state"]
        record = {"seed": str(seed), "state": f"{state['state']:032x}",
                  "inc": f"{state['inc']:032x}"}
        record["raw"] = [f"{int(v):016x}"
                         for v in g.bit_generator.random_raw(4)]
        shuffles = []
        for n in (0, 1, 2, 5, 12, 64, 300, 7, 3, 1000):
            a = np.arange(n)
            g.shuffle(a)
            shuffles.append(a.tolist())
        record["shuffles"] = shuffles
        record["random"] = [float(g.random()) for _ in range(4)]
        after = np.arange(9)
        g.shuffle(after)
        record["after"] = after.tolist()
        out["numpy"].append(record)
    return out


# -- chips as the review oracles write them -----------------------------------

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


def chip_out(c):
    return {"key": c.key, "image_path": c.image_path,
            "image_name": c.image_name, "group": c.group,
            "pixel_x": num(c.pixel_x), "pixel_y": num(c.pixel_y),
            "predicted": c.predicted, "score": num(c.score),
            "rescaled": c.rescaled, "verdict": c.verdict,
            "earlier": verdict_out(c.earlier), "label_gone": c.label_gone,
            "near": [], "as_new": c.as_new,
            "image_width": c.image_width, "image_height": c.image_height,
            "source_x": num(c.source_x), "source_y": num(c.source_y),
            "file_x": num(c.file_x), "file_y": num(c.file_y),
            "description": c.description, "anchor_x": num(c.anchor_x),
            "anchor_y": num(c.anchor_y), "held": c.held}


def example_out(e):
    return [e.image_path, num(e.pixel_x), num(e.pixel_y), e.class_name,
            e.origin]


def chip(key, path, x, y, verdict=None, predicted="vessel", sx=None,
         sy=None):
    return Chip(key=key, image_path=path, image_name=Path(path).name,
                group="survey", pixel_x=float(x), pixel_y=float(y),
                predicted=predicted, score=0.9, verdict=verdict,
                image_width=512, image_height=512,
                source_x=float(x if sx is None else sx),
                source_y=float(y if sy is None else sy))


def note(c, became, label_id=None):
    c.earlier = Verdict(image=c.image_name, pixel_x=c.source_x,
                        pixel_y=c.source_y, predicted=c.predicted,
                        score=0.8, became=became, label_id=label_id)


def saved(project, name):
    """The project as its file gives it back (positions are kept as
    fractions of the image)."""
    path = OUT / f"{name}.geolabel"
    project.save(path)
    return L.LabelProject.load(path)


A, B, C = "D:/survey/a.tif", "D:/survey/b.tif", "D:/survey/c.tif"


def base_project(classes):
    project = L.LabelProject()
    project.classes = list(classes)
    for path in (A, B, C):
        project.add_image(path, Path(path).stem, "survey", 512, 512)
    return project


def gather_case(name, project_name, project, chips, **kwargs):
    examples = learner.gather_examples(project, chips, **kwargs)
    return {"name": name, "project": f"{project_name}.geolabel",
            "chips": [chip_out(c) for c in chips],
            "labels_per_class": kwargs.get("labels_per_class",
                                           learner.LABELS_PER_CLASS),
            "seed": kwargs.get("seed", 0),
            "examples": [example_out(e) for e in examples],
            "readiness": learner.readiness(examples)}


def example_cases():
    cases = []
    # The app's own test (GatherTest), on paths of its own.
    project = base_project(["vessel", "rock", "shadow"])
    shadow = project.add_label("shadow", 262.0, 251.0, 0.0, 0.0, "b",
                               "survey", B, description="model: vessel 0.80")
    project.add_label("vessel", 20.0, 20.0, 0.0, 0.0, "a", "survey", A)
    project.add_label("rock", 100.0, 100.0, 0.0, 0.0, "a", "survey", A)
    project = saved(project, "gather_app")
    chips = [chip(0, A, 100, 100, "rock"), chip(1, A, 200, 100, IGNORE),
             chip(2, A, 300, 100), chip(3, B, 100, 100), chip(4, B, 50, 60),
             chip(5, B, 250, 250), chip(6, B, 400, 400)]
    for c, became, label_id in ((chips[3], "rock", None),
                                (chips[4], IGNORE, None),
                                (chips[5], "shadow", shadow.id),
                                (chips[6], "shadow", None)):
        note(c, became, label_id)
    cases.append(gather_case("app test", "gather_app", project, chips))

    # A reviewed chip given a new verdict; the label it made outdated.
    project = base_project(["vessel", "rock", "shadow"])
    rock = project.add_label("rock", 100.0, 100.0, 0.0, 0.0, "a", "survey",
                             A)
    project = saved(project, "gather_outdated")
    c = chip(0, A, 100, 100, "shadow")
    note(c, "rock", rock.id)
    cases.append(gather_case("outdated", "gather_outdated", project, [c]))
    c = chip(0, A, 100, 100)
    note(c, "rock", rock.id)
    cases.append(gather_case("no new verdict", "gather_outdated", project,
                             [c]))
    c = chip(0, B, 50, 60)
    note(c, "rock", 99)
    c.label_gone = True
    cases.append(gather_case("label gone", "gather_outdated", project, [c]))

    # The cap, and the same draw for a seed.
    project = base_project(["vessel", "rock"])
    for i in range(6):
        project.add_label("rock", 30.0 + 40 * i, 30.0, 0.0, 0.0, "b",
                          "survey", B)
    project = saved(project, "gather_cap")
    for cap, seed in ((2, 0), (2, 3), (5, 0), (6, 0), (0, 0)):
        cases.append(gather_case(f"cap {cap} seed {seed}", "gather_cap",
                                 project,
                                 [chip(0, A, 100, 100, "rock")],
                                 labels_per_class=cap, seed=seed))

    # At random: many labels and chips, places on halves (Python's round
    # sends a half to the even neighbour), notes of every kind.
    rng = random.Random(20261208)
    classes = ["vessel", "rock", "shadow", "buoy", "wake", "ignore-ish"]
    project = base_project(classes)
    made = []
    for cls, n in (("rock", 140), ("shadow", 30), ("wake", 4),
                   ("vessel", 12), ("buoy", 9), ("ignore-ish", 7)):
        for _ in range(n):
            path = rng.choice((A, B, C))
            x = rng.choice((rng.randint(0, 200) + 0.5,
                            round(rng.uniform(0, 511), 3)))
            y = rng.choice((rng.randint(0, 200) + 0.5,
                            round(rng.uniform(0, 511), 3)))
            made.append(project.add_label(cls, x, y, 0.0, 0.0,
                                          Path(path).stem, "survey", path))
    project = saved(project, "gather_random")
    loaded_labels = [(image.path, label)
                     for image in project.images.values()
                     for label in image.labels]
    chips = []
    for key in range(60):
        if rng.random() < 0.3 and loaded_labels:
            path, label = rng.choice(loaded_labels)
            x, y = label.pixel_x, label.pixel_y
        else:
            path = rng.choice((A, B))
            x = rng.choice((rng.randint(0, 100) + 0.5,
                            round(rng.uniform(0, 511), 2)))
            y = rng.choice((rng.randint(0, 100) + 0.5,
                            round(rng.uniform(0, 511), 2)))
        c = chip(key, path, x, y,
                 verdict=rng.choice((None, None, "rock", "shadow", IGNORE,
                                     "wake", "vessel")),
                 predicted=rng.choice(("vessel", "buoy")),
                 sx=x + rng.choice((0, 0, 1.5)), sy=y)
        if rng.random() < 0.5:
            label_id = None
            if rng.random() < 0.6 and loaded_labels:
                label_id = rng.choice(loaded_labels)[1].id
            note(c, rng.choice(("rock", "shadow", IGNORE, "buoy")),
                 label_id)
            c.label_gone = rng.random() < 0.15
        chips.append(c)
    for cap, seed in ((500, 0), (6, 0), (6, 9), (3, 1), (40, 2)):
        cases.append(gather_case(f"random cap {cap} seed {seed}",
                                 "gather_random", project, chips,
                                 labels_per_class=cap, seed=seed))
    # Readiness on lists of examples given directly.
    readiness = []
    for counts in ([("rock", 5)], [("rock", 5), (IGNORE, 5)],
                   [("rock", 4), (IGNORE, 4), ("a", 9)], [],
                   [("b", 3), ("a", 3), ("c", 7), ("a", 4)],
                   [(IGNORE, 12), ("shadow", 2)]):
        examples = [learner.Example(A, float(i), 0.0, cls, "verdict")
                    for cls, n in counts for i in range(n)]
        readiness.append({"classes": [cls for cls, n in counts
                                      for _ in range(n)],
                          "text": learner.readiness(examples)})
    return {"cases": cases, "readiness": readiness}


# -- the split, through Learner.train with stand-ins --------------------------

class Stop(Exception):
    pass


class FakeStore:
    """Chips that say which place they are: every pixel the place's
    number (low byte in red, high in green); None for the unreadable."""

    def __init__(self, unreadable):
        self.unreadable = set(unreadable)
        self.ids = {}

    def fetch(self, places, chip_size, progress, should_stop):
        out = []
        for path, x, y in places:
            key = (path, int(round(x)), int(round(y)))
            if key in self.unreadable:
                out.append(None)
                continue
            place = self.ids.setdefault(key, len(self.ids))
            arr = np.zeros((64, 64, 3), np.uint8)
            arr[..., 0] = place % 256
            arr[..., 1] = place // 256
            out.append(arr)
        return out


def run_split(examples, unreadable, seed, predict):
    """Learner.train on ``examples`` with the chips at ``unreadable``
    places unreadable: what it chose, and the report from predictions
    ``predict(example index) -> class index`` for the held-out chips."""
    store = FakeStore(unreadable)
    learn = learner.Learner(64, device="cpu", seed=seed,
                            backbone=learner.RESNET18, store=store)
    captured = {}
    features_said = []

    def features(self, torch_, x, device, progress, should_stop, what):
        features_said.append([what, int(len(x))])
        place = torch_.round(x[:, 0, 0, 0] * 255) \
            + 256 * torch_.round(x[:, 1, 0, 0] * 255)
        out = torch_.zeros((len(x), 512), dtype=torch_.float32)
        out[:, 0] = place
        return out

    def fit(self, torch_, model, n_items, labels, make_batch, val_x, val_y,
            loss_fn, device, epochs, progress, should_stop, history):
        items = make_batch(torch_.arange(n_items))
        captured["items"] = [int(v) for v in items[:, 0]]
        captured["labels"] = [int(v) for v in labels]
        captured["val"] = ([] if val_x is None
                           else [int(v) for v in val_x[:, 0]])
        captured["val_y"] = [] if val_y is None else [int(v) for v in val_y]
        captured["weights"] = [float(w) for w in loss_fn.weight]
        history.extend([
            {"pass": 1, "step": 7, "loss": 1.25, "val_loss": 1.5,
             "val_acc": 0.25},
            {"pass": 2, "step": 14, "loss": 0.75, "val_loss": 1.0,
             "val_acc": 0.5}])
        return 2, 2, 14

    def example_of(place):
        for i, e in enumerate(examples):
            key = (e.image_path, int(round(e.pixel_x)),
                   int(round(e.pixel_y)))
            if store.ids.get(key) == place:
                return i
        raise KeyError(place)

    def logits(torch_, model, x, device):
        n = len(model[1].weight)
        out = torch_.zeros((len(x), n))
        for row, place in enumerate(x[:, 0]):
            out[row, predict(example_of(int(place)))] = 5.0
        return out

    clock = iter([100.0, 112.5])
    with mock.patch.object(learner, "_resnet18",
                           lambda torch_: SimpleNamespace(to=lambda d: None)), \
            mock.patch.object(learner.Learner, "_features", features), \
            mock.patch.object(learner.Learner, "_fit", fit), \
            mock.patch.object(learner, "_logits", logits), \
            mock.patch.object(learner, "time",
                              SimpleNamespace(time=lambda: next(clock))):
        try:
            report = learn.train(examples)
        except ValueError as exc:
            return {"refused": str(exc)}
    place_of = {}
    for i, e in enumerate(examples):
        key = (e.image_path, int(round(e.pixel_x)), int(round(e.pixel_y)))
        if key in store.ids:
            place_of[store.ids[key]] = i
    window = learn_window.LearnWindow()
    window.set_report(report)
    cells = [[window.per_class.item(r, c).text() for c in range(6)]
             for r in range(window.per_class.rowCount())]
    confusion = [[window.confusion.item(r, c).text()
                  for c in range(window.confusion.columnCount())]
                 for r in range(window.confusion.rowCount())]
    headers = [window.confusion.horizontalHeaderItem(c).text()
               for c in range(window.confusion.columnCount())]
    window.deleteLater()
    pr = report.precision_recall()
    return {
        "features_said": features_said,
        "items": [place_of[p] for p in captured["items"]],
        "labels": captured["labels"],
        "val": [place_of[p] for p in captured["val"]],
        "val_y": captured["val_y"],
        "weights": captured["weights"],
        "report": {
            "classes": report.classes,
            "counts": [[c, n] for c, n in report.counts.items()],
            "left_out": [[c, n] for c, n in report.left_out.items()],
            "held_out": report.held_out,
            "accuracy": num(report.accuracy),
            "per_class": [[c, list(v)] for c, v in report.per_class.items()],
            "confusion": [[t, p, n] for (t, p), n in
                          report.confusion.items()],
            "epochs": report.epochs, "steps": report.steps,
            "seconds": report.seconds, "device": report.device,
            "summary": report.summary(),
            "precision_recall": [[c, num(p), num(r)]
                                 for c, (p, r) in pr.items()],
            "cells": cells, "confusion_cells": confusion,
            "confusion_headers": headers,
            "predicted": [[place_of[p], predict(place_of[p])]
                          for p in captured["val"]],
        }}


def split_cases():
    cases = []
    rng = random.Random(77)

    def examples_of(spec, path=A):
        """[(class, n)] as examples at distinct places, interleaved."""
        out = []
        for cls, n in spec:
            out += [cls] * n
        rng.shuffle(out)
        return [learner.Example(path, float(10 + i % 40) * 9.0,
                                float(10 + i // 40) * 9.0, cls, "verdict")
                for i, cls in enumerate(out)]

    def add(name, examples, unreadable=(), seed=0, accuracy=0.7):
        guess = random.Random(len(cases))
        result = run_split(examples, unreadable, seed, lambda i: 0)
        if "refused" not in result:
            # Again, with predictions near the truth: the truth most of
            # the time, another class now and then.
            classes = result["report"]["classes"]
            truth_of = dict(zip(result["val"], result["val_y"]))
            made = {}

            def predict(i):
                if i not in made:
                    made[i] = (truth_of[i] if guess.random() < accuracy
                               else guess.randrange(len(classes)))
                return made[i]

            result = run_split(examples, unreadable, seed, predict)
        cases.append({
            "name": name, "seed": seed,
            "examples": [example_out(e) for e in examples],
            "unreadable": [list(k) for k in sorted(unreadable)],
            **result})

    scene = examples_of([("bar", 21), ("disc", 22), (IGNORE, 21)])
    add("scene-like", scene)
    add("scene-like seed 3", scene, seed=3)
    add("five of a class", examples_of([("a", 5), ("b", 25), ("c", 6)]))
    add("too few to hold out", examples_of([("a", 5), ("b", 6)]))
    add("twenty-nine", examples_of([("a", 14), ("b", 15)]))
    add("thirty", examples_of([("a", 15), ("b", 15)]))
    add("many classes", examples_of([("k1", 7), ("k2", 13), ("k3", 26),
                                     ("k4", 51), ("k5", 100), ("thin", 4),
                                     (IGNORE, 33)]), seed=11)
    thin = examples_of([("bar", 8), (IGNORE, 8), ("disc", 2)])
    add("thin class", thin)
    gone = examples_of([("bar", 21), ("disc", 22), (IGNORE, 21)])
    unreadable = {(e.image_path, int(round(e.pixel_x)),
                   int(round(e.pixel_y))) for e in gone
                  if e.class_name == "disc"}
    some = {(e.image_path, int(round(e.pixel_x)), int(round(e.pixel_y)))
            for i, e in enumerate(gone) if i % 5 == 0}
    add("unreadable class", gone, unreadable)
    add("some unreadable", gone, some)
    gone2 = examples_of([("bar", 21), (IGNORE, 21), ("c", 3)])
    unreadable2 = {(e.image_path, int(round(e.pixel_x)),
                    int(round(e.pixel_y))) for e in gone2
                   if e.class_name == IGNORE}
    add("too few readable", gone2, unreadable2)
    add("nothing", [])
    add("one class", examples_of([("a", 40)]))
    add("big", examples_of([("x", 300), ("y", 480), ("z", 220)]), seed=5)
    return cases


# -- pixels -------------------------------------------------------------------

def chip_formula(h, w, salt=0):
    yy, xx = np.mgrid[0:h, 0:w].astype(np.int64)
    out = np.zeros((h, w, 3), np.int64)
    for c in range(3):
        out[..., c] = (xx * 31 + yy * 17 + c * 59 + (xx * yy) % 23
                       + (xx ^ yy) + salt * 7) % 256
    return out.astype(np.uint8)


def sha(arr):
    return hashlib.sha256(np.ascontiguousarray(arr).tobytes()).hexdigest()


def pixel_cases():
    out = {}
    base = chip_formula(64, 64)
    batch = torch.from_numpy(base.astype(np.float32).transpose(2, 0, 1)
                             .copy())[None]
    views = []
    for view in learner._each_view(torch, batch):
        arr = view[0].numpy().transpose(1, 2, 0).astype(np.uint8)
        views.append(sha(arr))
    out["views"] = views
    resized = []
    for h, w, salt in ((224, 224, 0), (128, 128, 1), (96, 96, 2),
                       (48, 48, 3), (100, 37, 4), (37, 100, 5), (64, 40, 6),
                       (40, 64, 7), (1, 1, 8), (2, 3, 9), (65, 65, 10),
                       (63, 64, 11), (480, 480, 12), (13, 200, 13),
                       (64, 64, 14), (300, 17, 15),
                       # Six pixels a box: a sum that is 3 more than a
                       # multiple of 6 is a half, and only Pillow's rounded
                       # weights round it up.
                       (384, 384, 16), (384, 100, 17),
                       # Pillow runs the vertical pass first when the
                       # height shrinks by more than twice the width: the
                       # order shows in the bytes of these (and not in
                       # the last, horizontal first).
                       (420, 75, 18), (250, 140, 19), (224, 100, 20),
                       (500, 300, 21)):
        arr = chip_formula(h, w, salt)
        got = snippet_store._resized(arr, 64)
        entry = {"height": h, "width": w, "salt": salt, "sha256": sha(got)}
        if (h, w) in ((100, 37), (48, 48)):
            entry["bytes"] = got.tobytes().hex()
        resized.append(entry)
    out["resized"] = resized
    store = snippet_store.SnippetStore(Path(tempfile.mkdtemp()))
    files = []
    settings = [
        ("default", ds.DEFAULT),
        ("gamma", ds.DEFAULT.with_channel(0, ds.ChannelAdjust(gamma=2.5))),
        ("bands", ds.DisplaySettings.from_dict(
            {"mode": "rgb", "bands": [3, 2, 1],
             "channels": [{"brightness": 10, "contrast": -5,
                           "gamma": 1.25}] * 3,
             "stretch": {"kind": "range", "low": 0.0, "high": 4000.0}})),
        ("single", ds.DisplaySettings.from_dict(
            {"mode": "single", "band": 2,
             "channels": [{"brightness": 0, "contrast": 30,
                           "gamma": 0.8, "hidden": True}],
             "palette": False})),
    ]
    paths = ["D:/survey/a.tif", "d:\\Survey\\A.TIF", "D:/survey/x/../a.tif",
             "C:/Data/Ünïcode survey/ortho 01.tif",
             "//server/share/imagery/img.tiff"]
    for setting_name, setting in settings:
        ds.set_resolver(lambda _path, s=setting: s)
        try:
            for path in paths:
                for size in (64, 128, 224):
                    files.append({"path": path, "chip_size": size,
                                  "display": setting.to_dict(),
                                  "settings": setting_name,
                                  "file": store.file_for(path, size).name})
        finally:
            ds.set_resolver(None)
    out["files"] = files
    out["pixel_rule"] = snippet_store.PIXEL_RULE
    keys = []
    for x in (0.0, 0.5, 1.5, 2.5, -0.5, -1.5, 10.4999999, 10.5000001,
              1e6 + 0.5, 1e6 + 1.5, 511.5, 3.4999999999999996, 7.0):
        keys.append([x, int(round(x))])
    out["keys"] = keys
    return out


# -- texts ----------------------------------------------------------------------

def text_cases():
    out = {"name_of": [[n, learner.name_of(n)]
                       for n in (IGNORE, "rock", "Ignore", "")]}
    describe = []
    rng = random.Random(5)
    for classes in (["rock"], ["rock", IGNORE], ["rock", IGNORE, "shadow"],
                    ["a", "b", "c", "d", "e"]):
        for _ in range(4):
            raw = [rng.random() for _ in classes]
            total = sum(raw)
            probs = {c: float(np.float32(v / total))
                     for c, v in zip(classes, raw)}
            best = max(probs, key=probs.get)
            s = learner.Suggestion(best, probs[best], probs)
            describe.append({"class_name": best, "confidence": probs[best],
                             "probabilities": [[c, p] for c, p in
                                               probs.items()],
                             "text": s.describe()})
    # Ties and halves in the two digits.
    s = learner.Suggestion("a", 0.125, {"a": 0.125, "b": 0.125,
                                        "c": 0.625, "d": 0.005})
    describe.append({"class_name": "a", "confidence": 0.125,
                     "probabilities": [[c, p] for c, p in
                                       s.probabilities.items()],
                     "text": s.describe()})
    out["describe"] = describe
    lines = []
    for n, classes in ((0, ["rock"]), (5, ["rock", IGNORE]),
                       (4800, ["rock", IGNORE, "shadow"]),
                       (1500, ["b", "a"]), (12, ["x", "y", "z"])):
        suggestions = {}
        for key in range(n):
            c = rng.choice(classes)
            suggestions[key * 3 + 1] = learner.Suggestion(
                c, rng.choice((0.9, 0.95, 0.5, 0.899999, rng.random())))
        listed = [[k, s.class_name, s.confidence]
                  for k, s in suggestions.items()]
        lines.append({"suggestions": listed, "thresholds": [
            [t, learn_window.threshold_line(suggestions, t)]
            for t in (0.9, 0.5, 0.0, 1.0, 0.875, 0.995)]})
    out["threshold_line"] = lines
    return out


# -- curves -------------------------------------------------------------------

from PyQt5.QtGui import QPainter                            # noqa: E402


class Recorder(QPainter):
    calls = []

    def setPen(self, pen):
        try:
            colour = pen.color()
        except AttributeError:
            colour = pen
        Recorder.calls.append(["pen", colour.red(), colour.green(),
                               colour.blue()])
        super().setPen(pen)

    def drawLine(self, a, b):
        Recorder.calls.append(["line", a.x(), a.y(), b.x(), b.y()])
        super().drawLine(a, b)

    def drawRect(self, r):
        Recorder.calls.append(["rect", r.x(), r.y(), r.width(),
                               r.height()])
        super().drawRect(r)

    def drawText(self, rect, flags, text):
        x, y = rect.x(), rect.y()
        w, h = rect.width(), rect.height()
        Recorder.calls.append(["text", x, y, w, h, int(flags), text])
        super().drawText(rect, flags, text)

    def fillRect(self, rect, colour):
        Recorder.calls.append(["fill", rect.x(), rect.y(), rect.width(),
                               rect.height()])
        super().fillRect(rect, colour)


def curve_cases():
    rng = random.Random(9)
    histories = [[], [{"pass": 1, "step": 5, "loss": 0.9, "val_loss": None,
                       "val_acc": None}]]

    def history(n, val=True, nones=False):
        rows = []
        loss = 2.0
        for i in range(n):
            loss *= rng.uniform(0.7, 1.02)
            row = {"pass": i + 1, "step": 6 * (i + 1), "loss": loss,
                   "val_loss": None, "val_acc": None}
            if val and not (nones and i % 3 == 1):
                row["val_loss"] = loss * rng.uniform(0.8, 1.5)
                row["val_acc"] = rng.uniform(0.3, 1.0)
            rows.append(row)
        return rows

    histories += [history(2), history(5, val=False), history(20),
                  history(7, nones=True), history(60)]
    histories.append([{"pass": 1, "step": 1, "loss": 0.0, "val_loss": 0.0,
                       "val_acc": 0.0},
                      {"pass": 2, "step": 2, "loss": 0.0, "val_loss": 0.0,
                       "val_acc": 1.0}])
    histories.append([{"pass": 1, "step": 3, "loss": 3.0, "val_loss": 9.0,
                       "val_acc": 0.5},
                      {"pass": 2, "step": 6, "loss": 1.0, "val_loss": 0.5,
                       "val_acc": 1.0}])
    out = []
    with mock.patch.object(learn_window, "QPainter", Recorder):
        for rows in histories:
            for w, h in ((400, 160), (760, 140), (30, 40)):
                view = learn_window.CurveView()
                view.resize(w, h)
                view.set_history(rows)
                Recorder.calls = []
                view.grab()
                out.append({"history": rows, "width": w, "height": h,
                            "calls": list(Recorder.calls)})
                view.deleteLater()
    return out


def main():
    write("random.json", random_cases())
    write("examples.json", example_cases())
    write("split.json", {"cases": split_cases(),
                         "hold_out_from": learner.HOLD_OUT_FROM,
                         "min_per_class": learner.MIN_PER_CLASS})
    write("pixels.json", pixel_cases())
    write("texts.json", text_cases())
    write("curves.json", {"cases": curve_cases()})
    print("wrote", OUT)


if __name__ == "__main__":
    main()
