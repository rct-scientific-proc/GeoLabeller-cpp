"""Expected results for the Snippet Editor's edits, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_snippet_edit_fixtures.py

It writes tests/fixtures/snippet_edits/sessions.json. The file is
committed, so a C++ test run needs no Python.

Each session is a short list of edits, as the Snippet Editor (and Model
Review, and Suggest Confidence Ratings) ask the main window for them,
run through the Python app's own MainWindow handlers on a real window
(offscreen): _on_size_changed, _on_masks_changed, _on_orientation_changed,
_on_review_changed, _on_reviews_changed, _on_confidence_changed,
_on_confidences_changed, _accept_suggested_confidence,
_on_label_class_changed, _on_label_classes_changed,
_on_object_class_requested, _on_mask_names_changed,
_add_class_from_review, _undo and _redo. "end_turn" lets the event loop
turn, which closes the history's coalescing turn; between other edits it
does not turn. "user" switches the user name.

After every edit it records what the window then holds: the status line,
the undo and redo names, how many steps can be undone, the classes and
mask names, and every label's fields an edit can change, with its
attribution: who set each field ("at" is replaced by "AT", since the
clocks differ), and the masks with who drew each.

The labels are put in before the session starts, outside the history;
the C++ test puts them in through its session and counts steps from
there. Attribution "created" is left out: it is not these edits'.
"""
import json
import os
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "tests"))

from PyQt5.QtWidgets import QApplication                    # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv[:1])

from app import main_window as _mw                          # noqa: E402

_R = Path(tempfile.mkdtemp(prefix="geolabeller_recovery_"))
_mw.RECOVERY_DIR = _R
_mw.RECOVERY_FILE = _R / "recovery.geolabel"
_mw.CRASH_MARKER_FILE = _R / ".running"
import modal_guard                                          # noqa: E402

modal_guard.install()

from app import identity                                    # noqa: E402
from display_samples import make_folder                     # noqa: E402

OUT = CPP / "tests" / "fixtures" / "snippet_edits"
TMP = Path(tempfile.mkdtemp(prefix="geolabeller_snippet_edits_"))

FIELDS = ("class_name", "length_m", "width_m", "orientation_px_rad",
          "orientation_deg", "orientation_derived", "confidence", "review")


def turn():
    for _ in range(3):
        _app.processEvents()


def without_clock(value):
    """Attribution and masks with every "at" made "AT"."""
    if isinstance(value, dict):
        return {key: ("AT" if key == "at" else without_clock(item))
                for key, item in value.items()}
    if isinstance(value, list):
        return [without_clock(item) for item in value]
    return value


class Bench:
    """A window with two images and the labels of a session's setup."""

    def __init__(self, setup):
        folder = Path(tempfile.mkdtemp(dir=TMP)) / "survey"
        make_folder(folder, count=2)
        w = self.w = _mw.MainWindow()
        w._ask_save_changes = lambda *_a: "discard"
        files, _ = _mw.scan_directory_images(folder)
        w._add_directory_sync(folder, files)
        turn()
        identity.set_user("")
        w.project.classes = list(setup["classes"])
        w.project.mask_names = list(setup.get("mask_names", []))
        w._update_class_combo()
        images = sorted(w.project.images.values(), key=lambda i: i.path)
        for made in setup["labels"]:
            image = images[made["image"]]
            label = w.project.add_label(made["class"], float(made["x"]),
                                        float(made["y"]), -75.0, 40.0,
                                        image.name, image.group, image.path)
            for key, value in made.get("fields", {}).items():
                setattr(label, key, value)
            label.attribution.clear()
            label.attribution.update(made.get("attribution", {}))
        for first, second in setup.get("links", []):
            w.project.link_labels(first, second)
        w._refresh_label_markers()
        turn()
        w._history.clear()
        w.statusBar.clearMessage()

    def close(self):
        self.w.canvas.shutdown()
        self.w.deleteLater()
        turn()
        identity.set_user("")

    def state(self) -> dict:
        w = self.w
        labels = []
        for _image, label in sorted(w.project.get_all_labels(),
                                    key=lambda pair: pair[1].id):
            entry = {"id": label.id}
            for name in FIELDS:
                entry[name] = getattr(label, name)
            entry["masks"] = without_clock(label.masks)
            entry["attribution"] = without_clock(
                {key: value for key, value in label.attribution.items()
                 if key != "created"})
            labels.append(entry)
        return {
            "status": w.statusBar.currentMessage(),
            "undo": w._history.undo_name(),
            "redo": w._history.redo_name(),
            "depth": len(w._history),
            "classes": list(w.project.classes),
            "mask_names": list(w.project.mask_names),
            "labels": labels,
        }

    def run(self, op: list):
        w = self.w
        kind, *args = op
        if kind == "end_turn":
            turn()
        elif kind == "user":
            identity.set_user(args[0])
        elif kind == "size":
            w._on_size_changed(*args)
        elif kind == "masks":
            w._on_masks_changed(*args)
        elif kind == "orientation":
            w._on_orientation_changed(*args)
        elif kind == "review":
            w._on_review_changed(*args)
        elif kind == "reviews":
            w._on_reviews_changed(*args)
        elif kind == "confidence":
            w._on_confidence_changed(*args)
        elif kind == "confidences":
            w._on_confidences_changed(*args)
        elif kind == "accept":
            ratings = {int(label_id): rating for label_id, rating in args[0]}
            w._accept_suggested_confidence(ratings, list(args[1]))
        elif kind == "class":
            w._on_label_class_changed(args[0], args[1],
                                      whole_object=args[2])
        elif kind == "classes":
            w._on_label_classes_changed(*args)
        elif kind == "object_class":
            w._on_object_class_requested(*args)
        elif kind == "mask_names":
            w._on_mask_names_changed(*args)
        elif kind == "add_class":
            w._add_class_from_review(*args)
        elif kind == "undo":
            w._undo()
        elif kind == "redo":
            w._redo()
        else:
            raise SystemExit(f"unknown edit {kind}")


def session(about: str, setup: dict, ops: list) -> dict:
    bench = Bench(setup)
    try:
        states = []
        for op in ops:
            bench.run(op)
            states.append(bench.state())
    finally:
        bench.close()
    return {"about": about, "setup": setup, "ops": ops, "states": states}


TWO = {"classes": ["car", "boat"],
       "labels": [{"image": 0, "class": "car", "x": 100, "y": 200},
                  {"image": 1, "class": "car", "x": 300, "y": 200},
                  {"image": 0, "class": "boat", "x": 500, "y": 400}],
       "links": [[1, 2]]}

HULL = {"name": "hull", "rle": "5000,10,4990", "width": 100, "height": 100}
DECK = {"name": "deck", "rle": "100,5,9895", "width": 100, "height": 100}

SESSIONS = [
    session("size: set, the same again, coalesced in a turn, cleared", TWO, [
        ["user", "alice"],
        ["size", 1, 12.25, 4.04],
        ["size", 1, 12.25, 4.04],
        ["end_turn"],
        ["size", 1, 12.25, 4.04],
        ["end_turn"],
        # A size shared to the linked labels: a report per label, one turn.
        ["size", 1, 30.0, 8.0],
        ["size", 2, 30.0, 8.0],
        ["end_turn"],
        ["size", 2, 30.0, None],
        ["end_turn"],
        ["size", 2, None, 7.96],
        ["end_turn"],
        ["user", ""],
        ["size", 1, None, None],
        ["end_turn"],
        ["undo"], ["undo"], ["undo"], ["redo"],
        ["size", 999, 1.0, 1.0],
    ]),
    session("masks: authors kept for unchanged masks", TWO, [
        ["user", "alice"],
        ["masks", 1, [HULL]],
        ["user", "bob"],
        ["masks", 1, [HULL, DECK]],
        ["masks", 1, [HULL, DECK]],
        ["masks", 1, [dict(HULL, rle="4000,20,5980"), DECK]],
        # Stamps sent back in are not believed; the old ones are.
        ["masks", 1, [dict(HULL, rle="4000,20,5980", by="mallory",
                           at="2020-01-01T00:00:00Z"), DECK]],
        ["masks", 1, [{"rle": "1,2,9997", "width": 100, "height": 100}]],
        ["masks", 1, [{"rle": "1,2,9997", "width": 100, "height": 100}]],
        ["user", ""],
        ["masks", 1, [DECK, dict(DECK, rle="0,1,9999")]],
        ["masks", 1, []],
        ["undo"], ["undo"], ["redo"],
    ]),
    session("orientation: drawn, carried, cleared", TWO, [
        ["user", "carol"],
        ["orientation", 2, 0.5, 30.0, False],
        ["orientation", 3, -0.25, 30.0, True],
        ["end_turn"],
        ["orientation", 2, 0.5, 30.0, False],
        ["end_turn"],
        ["orientation", 2, -0.0001, None, False],
        ["end_turn"],
        ["orientation", 3, None, None, True],
        ["end_turn"],
        ["orientation", 1, 3.14159, 359.95, False],
        ["undo"], ["undo"], ["redo"],
    ]),
    session("reviews: one, many, cleared, refused", TWO, [
        ["user", "dave"],
        ["review", 1, "accepted"],
        ["review", 1, "accepted"],
        ["review", 1, "bogus"],
        ["review", 2, "rejected"],
        ["review", 3, "recheck"],
        ["reviews", [1, 2, 3], "accepted"],
        ["reviews", [1, 2, 999], "rejected"],
        ["reviews", [999], "rejected"],
        ["reviews", [3], "recheck"],
        ["confidences", [3], 2],
        ["reviews", [1], "maybe"],
        ["review", 1, ""],
        ["reviews", [1, 2, 3], ""],
        ["undo"], ["undo"], ["redo"],
    ]),
    session("ratings: one, many, cleared, refused, suggested mark", {
        "classes": ["car", "boat"],
        "labels": [
            {"image": 0, "class": "car", "x": 100, "y": 200,
             "fields": {"confidence": 3},
             "attribution": {"confidence_suggested": {
                 "by": "model", "at": "2026-11-24T10:00:00Z"}}},
            {"image": 1, "class": "car", "x": 300, "y": 200},
            {"image": 0, "class": "boat", "x": 500, "y": 400}],
        "links": [[1, 2]]}, [
        ["user", "erin"],
        # The same rating by hand: the suggestion's mark goes, one step.
        ["confidence", 1, 3],
        ["confidence", 1, 3],
        ["confidence", 1, 7],
        ["confidence", 2, 5],
        ["confidence", 2, 0],
        ["confidences", [1, 2, 3], 4],
        ["confidences", [1, 2, 3], 4],
        ["confidences", [1, 999], 0],
        ["confidences", [1, 2], 9],
        ["undo"], ["undo"], ["redo"],
    ]),
    session("accepted suggestions: only the unrated, corrected or not", {
        "classes": ["car", "boat"],
        "labels": [
            {"image": 0, "class": "car", "x": 100, "y": 200,
             "fields": {"confidence": 2}},
            {"image": 1, "class": "car", "x": 300, "y": 200},
            {"image": 0, "class": "boat", "x": 500, "y": 400},
            {"image": 1, "class": "boat", "x": 700, "y": 600}],
        "links": []}, [
        ["user", "fay"],
        ["accept", [[1, 5], [2, 4], [3, 1], [4, 9], [999, 3]], [3]],
        ["accept", [[1, 5], [2, 4]], []],
        ["user", ""],
        ["accept", [[4, 2]], [4]],
        ["undo"], ["redo"],
    ]),
    session("classes: picked, the object, a new class, the reserved name", {
        "classes": ["car", "boat"],
        "labels": [{"image": 0, "class": "car", "x": 100, "y": 200},
                   {"image": 1, "class": "car", "x": 300, "y": 200},
                   {"image": 0, "class": "boat", "x": 500, "y": 400},
                   {"image": 1, "class": "car", "x": 700, "y": 600}],
        "links": [[1, 2], [2, 4]]}, [
        ["user", "gus"],
        ["class", 1, "boat", True],
        ["class", 1, "car", False],
        ["class", 1, "  truck  ", False],
        ["class", 1, "hard_negative", True],
        ["classes", [2, 4], "boat"],
        ["classes", [2, 4], "boat"],
        ["classes", [2, 999], "van"],
        ["classes", [3], ""],
        ["object_class", [1, 2, 4], "car"],
        ["object_class", [1, 2], "hard_negative"],
        ["undo"], ["undo"], ["redo"],
    ]),
    session("mask names and classes typed in", TWO, [
        ["user", "hal"],
        ["mask_names", ["hull"]],
        ["mask_names", ["hull"]],
        ["mask_names", ["hull", "deck"]],
        ["add_class", "  rock   pile "],
        ["add_class", "rock pile"],
        ["add_class", "car"],
        ["add_class", "   "],
        ["undo"], ["undo"], ["redo"],
    ]),
]


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    data = {"sessions": SESSIONS}
    (OUT / "sessions.json").write_text(
        json.dumps(data, indent=1, ensure_ascii=False) + "\n",
        encoding="utf-8", newline="\n")
    steps = sum(len(s["ops"]) for s in SESSIONS)
    print(f"{len(SESSIONS)} sessions, {steps} edits -> "
          f"{(OUT / 'sessions.json').relative_to(CPP)}")


if __name__ == "__main__":
    main()
