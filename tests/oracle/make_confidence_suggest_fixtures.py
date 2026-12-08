"""Expected behaviour of Suggested Confidence Ratings' grid, from the
Python app's own window (app/confidence_review/window.py, SuggestWindow).

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_confidence_suggest_fixtures.py

It writes tests/fixtures/confidence_suggest/: sessions.json and the
projects it names. The files are committed, so a C++ test run needs no
Python.

Each session opens the window offscreen on a project of its own and runs
random steps on it: a training's outcome handed in (the training itself
stood in for: random suggestions for the labels waiting, as
SuggestWindow._on_work_done takes them; sometimes with the project edited
while it "trained"), the Class, Show and Order boxes,
pages turned, snippets picked, the rating keys 1-5, 0 and A, Accept page
and Accept all shown at or above (answered as the main window answers:
each rating onto a label still unrated), the threshold box, and the
project edited behind the window's back (a label rated, removed, moved,
reclassed or rejected), most often followed by a sync. After every step it records
what the window shows: the boxes, the page, the snippets on it with their
captions, tints and tooltips, the picks, the counts line, the note and
what is pending. Pages are 8 snippets here (the window's PAGE), so a
session turns many.
"""
import json
import os
import random
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import app  # noqa: E402,F401 - the C++ runtime before PyQt5
from PyQt5.QtCore import Qt                                 # noqa: E402
from PyQt5.QtTest import QTest                              # noqa: E402
from PyQt5.QtWidgets import QApplication                    # noqa: E402

_qt = QApplication.instance() or QApplication(sys.argv)

from app import labels as L                                 # noqa: E402
from app import settings_scope                              # noqa: E402
from app.confidence_review import ratings                   # noqa: E402
from app.confidence_review import window as W               # noqa: E402

OUT = CPP / "tests" / "fixtures" / "confidence_suggest"
OUT.mkdir(parents=True, exist_ok=True)
PAGE = 8
W.PAGE = PAGE
# No PyTorch looked for: the training is stood in for.
W.learning_checked = lambda: (None, "No PyTorch here.")

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid

CLASSES = ["vessel", "buoy", "rock", "wake", "Éclair"]
PATHS = ["D:/survey/a.tif", "D:/survey/b.tif", "D:/survey/c.tif"]


def make_project(rng, name):
    project = L.LabelProject()
    project.classes = list(CLASSES)
    for path in PATHS:
        project.add_image(path, Path(path).stem, "survey", 512, 512)
    n = rng.choice((25, 60, 110))
    for _ in range(n):
        path = rng.choice(PATHS)
        label = project.add_label(rng.choice(CLASSES[:rng.randint(2, 5)]),
                                  float(rng.randint(0, 500)) + rng.choice((0.0, 0.5, 0.25)),
                                  float(rng.randint(0, 500)) + rng.choice((0.0, 0.5)),
                                  0.0, 0.0, Path(path).stem, "survey", path)
        if rng.random() < 0.25:
            label.confidence = rng.randint(1, 5)
        if rng.random() < 0.05:
            label.review = L.REVIEW_REJECTED
    path = OUT / f"{name}.geolabel"
    project.save(path)
    return L.LabelProject.load(path)


def colour(item):
    brush = item.background()
    if brush.style() == Qt.NoBrush:
        return None
    c = brush.color()
    return [c.red(), c.green(), c.blue(), c.alpha()]


def state(window):
    grid = window.grid
    items = [grid.item(row) for row in range(grid.count())]
    return {
        "classes": [window.class_combo.itemText(i)
                    for i in range(window.class_combo.count())],
        "class": window.class_combo.currentIndex(),
        "shows": [window.show_combo.itemText(i)
                  for i in range(window.show_combo.count())],
        "show": window.show_combo.currentIndex(),
        "order": window.order_combo.currentIndex(),
        "shown": list(window._shown),
        "page": window._page,
        "page_text": window.page_label.text(),
        "prev": window.prev_button.isEnabled(),
        "next": window.next_button.isEnabled(),
        "ids": [item.data(Qt.UserRole) for item in items],
        "captions": [item.text() for item in items],
        "tints": [colour(item) for item in items],
        "tips": [item.toolTip() for item in items],
        "picked": sorted(window.picked_ids()),
        "counts": window.counts.text(),
        "note": window._note,
        "pending": window.pending(),
        "accept_picked": window.accept_button.isEnabled(),
        "accept_page": window.accept_page_button.isEnabled(),
        "accept_sure": window.accept_sure_button.isEnabled(),
        "threshold": window.accept_spin.value(),
    }


def suggestion_out(s):
    return {"rating": s.rating, "certainty": s.certainty,
            "probabilities": [[r, p] for r, p in s.probabilities.items()]}


def session(seed):
    rng = random.Random(seed)
    # The window keeps its threshold in the settings: each session starts
    # from none.
    settings_scope.settings().clear()
    name = f"suggest_{seed}"
    project = make_project(rng, name)
    window = W.SuggestWindow(lambda: project)
    window.loader.request_many = lambda *args, **kwargs: None
    window.loader.request = lambda *args, **kwargs: None
    requests = []
    window.accept_requested.connect(
        lambda chosen, corrected: requests.append((dict(chosen), list(corrected))))
    steps = []

    def record(step):
        step["state"] = state(window)
        steps.append(step)

    def answer():
        """The main window's _accept_suggested_confidence, as far as the
        project and the window go."""
        if not requests:
            return None
        chosen, corrected = requests.pop()
        written = 0
        for label_id, rating in chosen.items():
            _image, label = project.get_label_by_id(label_id)
            if label is not None and label.confidence == L.CONFIDENCE_UNSET:
                label.confidence = rating
                written += 1
        window.accepted(list(chosen), written)
        return {"ratings": sorted([[k, v] for k, v in chosen.items()]),
                "corrected": sorted(corrected), "written": written}

    labels = lambda: [lb for image in project.images.values()
                      for lb in image.labels]

    def edit_label(label) -> dict:
        """One edit to a label: what, of which, and its value."""
        edit = rng.choice(("rate", "remove", "move", "class", "reject",
                           "rate"))
        out = {"edit": edit, "id": label.id}
        if edit == "rate":
            label.confidence = rng.randint(1, 5)
            out["value"] = label.confidence
        elif edit == "remove":
            project.remove_label(label.id)
        elif edit == "move":
            label.pixel_x += 1.0
            out["value"] = label.pixel_x
        elif edit == "class":
            label.class_name = rng.choice(CLASSES)
            out["value"] = label.class_name
        else:
            label.review = L.REVIEW_REJECTED
        return out

    def press_key():
        key = rng.choice(("1", "2", "3", "4", "5", "0", "0", "A"))
        window.grid.setFocus()
        QTest.keyClick(window.grid, getattr(Qt, f"Key_{key}"))
        step = {"op": "key", "key": key}
        if key == "A":
            step["answer"] = answer()
        record(step)

    for _ in range(45):
        roll = rng.random()
        if roll < 0.08 or (window._outcome is None and roll < 0.5):
            # A training done: suggestions for some of the labels waiting.
            views = [v for vs in ratings.unrated(project,
                                                 window._corrections).values()
                     for v in vs]
            suggestions = {}
            for view in views:
                if rng.random() < 0.8:
                    rating = rng.randint(1, 5)
                    probs = {r: rng.random() for r in range(1, 6)
                             if r == rating or rng.random() < 0.6}
                    total = sum(probs.values())
                    probs = {r: p / total for r, p in probs.items()}
                    certainty = rng.choice((probs[rating], round(probs[rating], 2),
                                            0.8, 0.805, 0.125))
                    suggestions[view.label_id] = ratings.Suggestion(
                        rating, certainty, probs)
            # The project edited while the model trained: a label it looked
            # at, or one corrected here, no longer as it was.
            meanwhile = []
            if rng.random() < 0.5:
                looked_at = {v.label_id for v in views} | set(window._corrections)
                for label_id in rng.sample(sorted(looked_at),
                                           min(len(looked_at), rng.randint(1, 3))):
                    _image, label = project.get_label_by_id(label_id)
                    if label is not None:
                        meanwhile.append(edit_label(label))
            note = rng.choice(("Trained 2 classes; 9 labels given a suggested "
                               "rating.", "No class was trained."))
            outcome = SimpleNamespace(suggestions=suggestions, results={},
                                      summary=lambda note=note: note)
            window._prepared = SimpleNamespace(
                views=lambda views=views: {v.label_id: v for v in views})
            window._on_work_done(outcome)
            record({"op": "outcome",
                    "views": [[v.label_id, v.image_path, v.pixel_x, v.pixel_y,
                               v.class_name] for v in views],
                    "suggestions": [[k, suggestion_out(s)]
                                    for k, s in suggestions.items()],
                    "meanwhile": meanwhile, "note": note})
        elif roll < 0.14:
            index = rng.randrange(max(1, window.class_combo.count()))
            window.class_combo.setCurrentIndex(index)
            record({"op": "class", "index": index})
        elif roll < 0.20:
            # Corrected by you, the last, chosen often: it shows something
            # only once there are corrections.
            count = window.show_combo.count()
            index = (count - 1 if count and rng.random() < 0.4
                     else rng.randrange(max(1, count)))
            window.show_combo.setCurrentIndex(index)
            record({"op": "show", "index": index})
        elif roll < 0.23:
            index = rng.randrange(2)
            window.order_combo.setCurrentIndex(index)
            record({"op": "order", "index": index})
        elif roll < 0.38:
            page = window._page + rng.choice((-1, 1, 1, 1, 2, 5, -9))
            window._turn_to(page)
            record({"op": "turn", "page": page})
        elif roll < 0.52:
            grid = window.grid
            grid.clearSelection()
            ids = []
            for row in range(grid.count()):
                if rng.random() < 0.3:
                    grid.item(row).setSelected(True)
                    ids.append(grid.item(row).data(Qt.UserRole))
            record({"op": "pick", "ids": ids})
            # Most often a key at once: the picks last only until the page
            # is made again.
            if ids and rng.random() < 0.7:
                press_key()
        elif roll < 0.67:
            press_key()
        elif roll < 0.73:
            what = rng.choice(("page", "sure"))
            if what == "page":
                window.accept_page()
            else:
                window.accept_sure()
            record({"op": "accept", "what": what, "answer": answer()})
        elif roll < 0.78:
            value = rng.choice((0.0, 0.5, 0.8, 0.805, 0.63, 1.0, 0.125))
            window.accept_spin.setValue(value)
            record({"op": "threshold", "value": value})
        else:
            # The project edited behind the window's back, then followed.
            everything = labels()
            if not everything:
                continue
            step = {"op": "edit", **edit_label(rng.choice(everything))}
            # Most edits are followed at once; the rest are found by what
            # comes next (an accept, a training done) - as an edit made
            # while the window's own sync has not run yet.
            step["sync"] = rng.random() < 0.7
            if step["sync"]:
                window.sync()
            record(step)
    window._discard_on_close = True
    window.close()
    window.deleteLater()
    _qt.processEvents()
    return {"seed": seed, "project": f"{name}.geolabel", "steps": steps}


def main():
    sessions = [session(seed) for seed in range(24)]
    path = OUT / "sessions.json"
    path.write_text(json.dumps({"page": PAGE, "sessions": sessions},
                               ensure_ascii=False, separators=(",", ":")),
                    encoding="utf-8")
    steps = sum(len(s["steps"]) for s in sessions)
    print(f"wrote {path} ({len(sessions)} sessions, {steps} steps, "
          f"{path.stat().st_size // 1024} KB)")


if __name__ == "__main__":
    main()
