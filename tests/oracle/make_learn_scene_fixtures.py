"""Whole trainings for the C++ learner (learn/chip_learner.h,
learn/confidence_trainer.h), and the chips its store reads
(raster/chip_store.h), from the Python app's app/model_review/learner.py,
snippet_store.py and app/confidence_review/ratings.py with ResNet18.

Run from the repository root with the app's own environment (torchvision
and ResNet18's weights must be there):

    ../python/.venv/Scripts/python.exe tests/oracle/make_learn_scene_fixtures.py

It writes tests/fixtures/learn_scene/scenes.json. The images are recipes
(tests/oracle/raster_recipes.py): the C++ tests write the same files.

The scenes are those of the app's own test_model_review_learner.py, made
of what a recipe can hold: water of noise with a bright bar, a bright disc
or nothing in each 64 px cell of a grid (a disc as a row of rectangles,
the same pixels as the test's circle); "train" and "test" differ in the
seed of their noise and which cell holds what. The confidence image is
confidence_fixture.py's: per label a blob on a noisy ground, a clear one
for a 5 and a faint one for a 2 - each blob a stack of rectangles, a
little brighter each nearer the middle, since a recipe cannot hold a
Gaussian.

What it records:
  - the recipes, and every scene's places with their kinds;
  - the chips SnippetStore.fetch gives at chip size 64 (the scene) and
    224 (the confidence image, scaled down to 64 by Pillow's BOX filter),
    by SHA-256 of their bytes;
  - a ResNet18 Learner trained on "train" (seed 0, the default passes):
    its report, and its suggestions for "test" and how many are right;
  - ratings.Trainer with ResNet18 on the confidence layout: each class's
    report and within_one, and every suggestion.

A C++ training is judged by what it gets right, in a band around these
(its first weights, order and dropout are its own); the chips must agree
to the byte.
"""
import hashlib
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
sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np                                          # noqa: E402

import app  # noqa: E402,F401 - the C++ runtime before PyQt5
from PyQt5.QtWidgets import QApplication                    # noqa: E402

_qt = QApplication.instance() or QApplication(sys.argv)

import raster_recipes                                       # noqa: E402
from app import labels as L                                 # noqa: E402
from app.confidence_review import ratings                   # noqa: E402
from app.model_review import learner                        # noqa: E402
from app.model_review.ledger import IGNORE                  # noqa: E402
from app.model_review.snippet_store import SnippetStore     # noqa: E402

OUT = CPP / "tests" / "fixtures" / "learn_scene"
OUT.mkdir(parents=True, exist_ok=True)
TMP = Path(tempfile.mkdtemp(prefix="gl_learn_scene_"))

CELL = 64           # the scenes' grid
CONF_CELL = 224     # the confidence image's
CONF_COLUMNS = 10
# confidence_fixture.LABELS: (class, rating or 0, strength of the blob).
CONF_LABELS = ([("vessel", 5, 1.0)] * 20 + [("vessel", 2, 0.12)] * 15
               + [("vessel", 3, 0.5)] * 3
               + [("vessel", 0, 1.0)] * 8 + [("vessel", 0, 0.12)] * 8
               + [("buoy", 4, 0.8)] * 6 + [("buoy", 0, 0.8)] * 4)
TRANSFORM = [0.5, 0.0, 500000.0, 0.0, -0.5, 4650000.0]


def num(value):
    value = float(value)
    if math.isnan(value):
        return "nan"
    return value


def scene_recipe(name, seed):
    """The scene as a recipe, and its (x, y, kind) places."""
    size = CELL * 8
    patches = []
    places = []
    for r in range(8):
        for c in range(8):
            cy, cx = r * CELL + CELL // 2, c * CELL + CELL // 2
            kind = ("bar", "disc", IGNORE)[(r + c + seed) % 3]
            if kind == "bar":
                patches.append({"rows": [cy - 6, cy + 6],
                                "cols": [cx - 10, cx + 10], "value": 220})
            elif kind == "disc":
                # (row - cy)^2 + (col - cx)^2 <= 49, a row at a time.
                for dy in range(-7, 8):
                    half = math.isqrt(49 - dy * dy)
                    patches.append({"rows": [cy + dy, cy + dy + 1],
                                    "cols": [cx - half, cx + half + 1],
                                    "value": 200})
            places.append([float(cx), float(cy), kind])
    recipe = {"name": name, "width": size, "height": size, "bands": 3,
              "dtype": "uint8", "crs": "EPSG:32618",
              "transform": TRANSFORM,
              "pattern": {"kind": "noise", "seed": 1000 + seed, "mod": 7,
                          "offset": 37},
              "patches": patches}
    return recipe, places


def conf_centre(index):
    return (index % CONF_COLUMNS * CONF_CELL + CONF_CELL // 2,
            index // CONF_COLUMNS * CONF_CELL + CONF_CELL // 2)


def confidence_recipe():
    rows = -(-len(CONF_LABELS) // CONF_COLUMNS)
    rng = random.Random(7)
    patches = []
    for index, (_cls, _rating, strength) in enumerate(CONF_LABELS):
        cx, cy = conf_centre(index)
        width = rng.uniform(14, 22)
        # Outermost first: each nearer the middle is set over the last.
        for t in (2.5, 1.2, 0.5, 0.15):
            half_x = max(1, round(width * math.sqrt(t)))
            half_y = max(1, round(0.6 * width * math.sqrt(t)))
            value = min(255, round(90 + 150 * strength * math.exp(-t)))
            patches.append({"rows": [cy - half_y, cy + half_y],
                            "cols": [cx - half_x, cx + half_x],
                            "value": value})
    return {"name": "survey.tif", "width": CONF_COLUMNS * CONF_CELL,
            "height": rows * CONF_CELL, "bands": 3, "dtype": "uint8",
            "crs": "EPSG:32618", "transform": TRANSFORM,
            "pattern": {"kind": "noise", "seed": 77, "mod": 41,
                        "offset": 70},
            "patches": patches}


def digest(chip):
    if chip is None:
        return None
    return hashlib.sha256(np.ascontiguousarray(chip, dtype=np.uint8)
                          .tobytes()).hexdigest()


def report_out(report):
    return {"classes": report.classes,
            "counts": [[k, v] for k, v in report.counts.items()],
            "left_out": [[k, v] for k, v in report.left_out.items()],
            "held_out": report.held_out, "accuracy": num(report.accuracy),
            "epochs": report.epochs, "steps": report.steps,
            "confusion": [[t, s, n] for (t, s), n
                          in report.confusion.items()],
            "summary": report.summary()}


def main():
    train, train_places = scene_recipe("train.tif", 0)
    test, test_places = scene_recipe("test.tif", 1)
    conf = confidence_recipe()
    paths = {}
    described = {}
    for recipe in (train, test, conf):
        path = raster_recipes.write_image(recipe, TMP)
        paths[recipe["name"]] = path
        described[recipe["name"]] = raster_recipes.describe(path)

    # The chips, as the store reads them. A few off the grid: one at the
    # corner (half outside), one on a half pixel.
    store = SnippetStore(TMP / "store")
    scene_chips = [(paths["train.tif"], x, y) for x, y, _k in train_places]
    scene_chips += [(paths["train.tif"], 3.0, 3.0),
                    (paths["train.tif"], 509.5, 200.25),
                    (paths["train.tif"], 100.5, 0.5)]
    conf_chips = [(paths["survey.tif"],) + tuple(map(float, conf_centre(i)))
                  for i in range(len(CONF_LABELS))]
    conf_chips += [(paths["survey.tif"], 5.0, 1700.5)]
    chips = {"scene": [[x, y, digest(c)] for (_p, x, y), c
                       in zip(scene_chips, store.fetch(scene_chips, CELL))],
             "confidence": [[x, y, digest(c)] for (_p, x, y), c
                            in zip(conf_chips,
                                   store.fetch(conf_chips,
                                               ratings.CHIP_PX))]}

    # A ResNet18 learner on the scene.
    learn = learner.Learner(chip_size=CELL, device="cpu", seed=0,
                            backbone=learner.RESNET18,
                            store=SnippetStore(TMP / "store2"))
    examples = [learner.Example(paths["train.tif"], x, y, kind, "verdict")
                for x, y, kind in train_places]
    report = learn.train(examples)
    suggestions = learn.suggest([(paths["test.tif"], x, y)
                                 for x, y, _k in test_places])
    right = sum(s is not None and s.class_name == kind
                for s, (_x, _y, kind) in zip(suggestions, test_places))
    scene_run = {"report": report_out(report), "right": right,
                 "suggested": [[s.class_name, num(s.confidence)]
                               for s in suggestions]}

    # The confidence trainer on its layout.
    project = L.LabelProject()
    made = []
    for index, (cls, rating, strength) in enumerate(CONF_LABELS):
        if cls not in project.classes:
            project.classes.append(cls)
        x, y = conf_centre(index)
        label = project.add_label(
            class_name=cls, pixel_x=float(x), pixel_y=float(y),
            lon=-75.0 + index * 1e-5, lat=42.0, image_name="survey.tif",
            image_group="", image_path=paths["survey.tif"])
        label.confidence = rating
        made.append(label.id)
    trainer = ratings.Trainer(backbone=learner.RESNET18, device="cpu",
                              store=SnippetStore(TMP / "store3"))
    outcome = trainer.run(ratings.prepare(project))
    by_id = {label_id: index for index, label_id in enumerate(made)}
    wrong = [by_id[i] for i, s in outcome.suggestions.items()
             if s.rating != (5 if CONF_LABELS[by_id[i]][2] > 0.5 else 2)]
    conf_run = {
        "results": [{"class": name,
                     "report": None if r.report is None
                     else report_out(r.report),
                     "within_one": num(r.within_one()),
                     "failed": r.failed, "suggested": r.suggested}
                    for name, r in outcome.results.items()],
        "suggestions": [[by_id[i], s.rating, num(s.certainty)]
                        for i, s in outcome.suggestions.items()],
        "wrong": wrong, "summary": outcome.summary()}

    data = {"recipes": {"train": train, "test": test, "confidence": conf},
            "described": described,
            "train_places": train_places, "test_places": test_places,
            "confidence_labels": [[cls, rating, strength]
                                  + list(conf_centre(i))
                                  for i, (cls, rating, strength)
                                  in enumerate(CONF_LABELS)],
            "chips": chips, "scene_run": scene_run,
            "confidence_run": conf_run}
    (OUT / "scenes.json").write_text(json.dumps(data, indent=1) + "\n",
                                     encoding="utf-8")
    print("scene:", report.summary(), f"test right {right} of 64")
    print("confidence:", outcome.summary(), "wrong", wrong)
    for r in conf_run["results"]:
        print(" ", r["class"], r["report"] and r["report"]["summary"],
              r["within_one"], r["failed"])


if __name__ == "__main__":
    main()
