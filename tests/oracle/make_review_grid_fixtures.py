"""Expected behaviour of the Model Review window's grid, from the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_review_grid_fixtures.py

It writes tests/fixtures/review_grid/sessions.json. The file is committed,
so a C++ test run needs no Python.

Each session drives the Python app's own ModelReviewWindow
(app/model_review/window.py) - its widgets offscreen, no pictures read -
on a project made up for it and a review file written for it, through
random steps: clicks with Ctrl and Shift, right-clicks, double-clicks and
re-centres, the window's keys, the page buttons and the per-page box, the
Predicted, Show, Order and Suggested boxes, the score floor, Show reviewed
and Show already in project, the New label box, Ignore, Add class, the
Labels panel (a click, its filter box, Enter and Escape in it, a class
dragged into place), Ignore the rest of the page, Accept and Accept the
page, Auto-center, as new, the hover, suggestions handed in, an import
(the main window's part played by the script: apply_verdicts, then the
window told), the project's undo of it, labels edited on the map, an
image removed, a class renamed, added or removed, the window refreshed
while hidden and shown again. Scripted sessions go where random ones
rarely do: the last page, Accept the page with pages after it, a refill
that keeps the page, a file whose chips all go, an undo across a page
turn, a long class list and the Labels panel.

After every step it records everything the window shows of the grid:
the chips listed and those on the page, the page, its text and buttons,
the cursor, the anchor, the pick, the active label (the New label box and
the Ignore button), the chip in hand, the Predicted, Show, Order and
Suggested boxes (entries and choice), each cell's score, verdict, colour,
frame flags, tooltip and hover text, the status line and the Import
button, the Labels panel's rows, its current row and filter, the local
undo and redo, every chip's own state, and what the window told its host.
A list the same as at the step before is written as null.

The window's settings live in a temporary folder (GEOLABELLER_SETTINGS_DIR,
set before the app is imported), cleared before each session; a session's
starting settings are recorded on its first step.
"""
import copy
import json
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ["GEOLABELLER_SETTINGS_DIR"] = tempfile.mkdtemp(
    prefix="review_grid_settings_")
os.environ["QT_QPA_PLATFORM"] = "offscreen"
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app, beside this repository (or beside the checkout a
# worktree under .worktrees/ belongs to).
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
from PyQt5.QtCore import QEvent, Qt                         # noqa: E402
from PyQt5.QtGui import QColor, QKeyEvent, QShowEvent       # noqa: E402
from PyQt5.QtWidgets import QApplication                    # noqa: E402

_app = QApplication.instance() or QApplication([])

from app import identity                                    # noqa: E402
from app import labels as L                                 # noqa: E402
from app import snippets as _snippets                       # noqa: E402
from app.model_review import importer                       # noqa: E402
from app.model_review import window as W                    # noqa: E402
from app.model_review.class_order import load_order         # noqa: E402
from app.model_review.learner import Suggestion             # noqa: E402
from app.settings_scope import settings as app_settings     # noqa: E402

OUT = CPP / "tests" / "fixtures" / "review_grid"
WORK = Path(tempfile.mkdtemp(prefix="review_grid_files_"))

# No pictures: nothing is read, nothing arrives.
for _name in ("request", "request_many", "cancel_all", "reprioritise"):
    setattr(_snippets.SnippetLoader, _name,
            lambda self, *args, **kwargs: None)
# No PyTorch looked for: the probe would import it on a thread.
W.learning_checked = lambda: (None, "No PyTorch here.")

STAMP = {"by": "Tester", "at": "2026-12-08T10:00:00Z"}
identity.stamp = lambda user=None: dict(STAMP)

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid

EVENTS: list = []


class FakeImageWindow:
    """The image window: told what it would show, shows nothing."""

    def __init__(self, parent=None):
        self._chip = None

    def show_chip(self, chip, size, standing):
        self._chip = chip
        EVENTS.append(["image", chip.key])

    def isVisible(self):
        return False

    def refresh(self, *args):
        pass

    def chip(self):
        return self._chip

    def close(self):
        pass


W.ImageWindow = FakeImageWindow

CLASS_POOL = ["vessel", "rock", "wake", "buoy", "aircraft", "Ögat båt",
              "oil rig", "kelp", "whale", "pier", "crane", "tank", "barge",
              "tug", "kayak", "debris", "ice", "foam", "cloud", "glint",
              "Wake", "ROCK"]
PALETTE = [(230, 25, 75), (60, 180, 75), (255, 225, 25), (0, 130, 200),
           (245, 130, 48), (145, 30, 180), (70, 240, 240)]
GROUPS = ["north", "south", "east/far", ""]
SIZES = [(1000, 800), (640, 480), (2000, 1500)]
WORDS = ["a dark patch", "two hulls", "", "glint on the water", "Ögat"]


# -- what is recorded -------------------------------------------------------------

def num(value):
    return float(value)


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


def note_out(v):
    """An earlier round's note as matched: the fields a list."""
    if v is None:
        return None
    return [v.image, num(v.pixel_x), num(v.pixel_y), v.predicted,
            num(v.score), v.became, v.source, v.label_id, v.by, v.at,
            v.group, None if v.label_x is None else num(v.label_x),
            None if v.label_y is None else num(v.label_y)]


def matched_out(c):
    """A chip as match_candidates gives it: the fields a list. What a
    match always leaves the same is checked here, not written: no
    verdict, nothing near, the centre the file's and the anchor."""
    assert c.verdict is None and not c.label_gone and not c.near
    assert not c.as_new and c.held is None
    assert (c.source_x, c.source_y) == (c.pixel_x, c.pixel_y)
    assert (c.anchor_x, c.anchor_y) == (c.pixel_x, c.pixel_y)
    return [c.key, c.image_path, c.image_name, c.group, num(c.pixel_x),
            num(c.pixel_y), c.predicted, num(c.score), c.rescaled,
            note_out(c.earlier), c.image_width, c.image_height,
            num(c.file_x), num(c.file_y), c.description]


def chip_digest(c):
    """What a chip has become: what the grid's work changes on it."""
    e = c.earlier
    return [c.key, c.verdict, num(c.pixel_x), num(c.pixel_y),
            num(c.anchor_x), num(c.anchor_y), c.as_new, c.label_gone,
            c.held, [n.label_id for n in c.near],
            None if e is None else [e.became, e.label_id,
                                    None if e.label_x is None
                                    else num(e.label_x),
                                    None if e.label_y is None
                                    else num(e.label_y)]]


def project_out(project):
    """The project as the C++ test builds it again: classes, and each
    image with its labels (id, class, x, y, when created)."""
    images = []
    for image in project.images.values():
        labels = []
        for label in image.labels:
            created = ((label.attribution or {}).get("created") or {}).get(
                "at")
            labels.append([label.id, label.class_name, num(label.pixel_x),
                           num(label.pixel_y), created])
        images.append([image.path, image.name, image.group,
                       image.original_width, image.original_height, labels])
    return {"classes": list(project.classes), "images": images}


def colour(c):
    if c is None:
        return None
    return f"{c.red()},{c.green()},{c.blue()}"


def combo_items(combo, enabled=False):
    out = []
    for i in range(combo.count()):
        item = [combo.itemText(i), combo.itemData(i)]
        if enabled:
            item.append(combo.model().item(i).isEnabled())
        out.append(item)
    return out


def state(w):
    cells, tips = [], []
    for key in w.shown_keys():
        cell = w._cells[key]
        flags = ((1 if cell._selected else 0) | (2 if cell._earlier else 0)
                 | (4 if cell._cursor else 0) | (8 if cell._labelled else 0))
        cells.append([key, cell._score, cell._verdict, colour(cell._colour),
                      flags])
        tips.append([cell.hover_text, cell.toolTip() == cell.hover_text])
    panel = w.labels_panel
    rows = [[verdict, text, colour(panel._colour_of(verdict))]
            for verdict, text in panel.rows()]
    out = {
        "listed": w.listed_keys(),
        "shown": w.shown_keys(),
        "page": w.page(),
        "pages": w.page_count(),
        "page_text": w.page_label.text(),
        "back": w.prev_button.isEnabled(),
        "on": w.next_button.isEnabled(),
        "cursor": w.cursor(),
        "anchor": w._anchor,
        "selected": sorted(w.selected()),
        "active": w.active(),
        "detail": w.detail_key(),
        "classes": list(w._classes),
        "label_index": w.label_combo.currentIndex(),
        "ignore": w.ignore_button.isChecked(),
        "status": w.status.text(),
        "import": [w.import_button.text(), w.import_button.isEnabled()],
        "predicted": combo_items(w.class_filter),
        "predicted_index": w.class_filter.currentIndex(),
        "show": combo_items(w.verdict_filter, enabled=True),
        "show_index": w.verdict_filter.currentIndex(),
        "suggested": combo_items(w.suggested_filter),
        "suggested_index": w.suggested_filter.currentIndex(),
        "order_index": w.order_combo.currentIndex(),
        "cells": cells,
        "tips": tips,
        "panel": rows,
        "panel_current": panel.list.currentRow(),
        "panel_filter": panel.filter.text(),
        # The classes' order as the user left it, kept for every project.
        "order_saved": load_order(app_settings()),
        "undo":[len(w._undo), w._undo[-1]["what"] if w._undo else None,
                 len(w._redo), w._redo[-1]["what"] if w._redo else None],
        "chips": [chip_digest(c) for c in w._chips],
        "events": list(EVENTS),
    }
    EVENTS.clear()
    return out




# -- the project and the file -------------------------------------------------------

def colours_for(rng, classes):
    """The main window's marker colours, one per class - or fewer, or
    none at all, as a stand-in may give."""
    roll = rng.random()
    if roll < 0.1:
        return []
    n = len(classes) if roll < 0.8 else max(1, len(classes) // 2)
    start = rng.randrange(len(PALETTE))
    return [PALETTE[(start + i) % len(PALETTE)] for i in range(n)]


def qcolours(colours):
    return [QColor(*c) for c in colours]


def make_project(rng, n_classes=None, n_images=None):
    project = L.LabelProject()
    if n_classes is None:
        n_classes = rng.choice([1, 2, 3, 4, 6, 9, 12, 20])
    project.classes = rng.sample(CLASS_POOL, n_classes)
    if n_images is None:
        n_images = rng.randint(1, 3)
    for i in range(n_images):
        group = rng.choice(GROUPS)
        folder = group or "top"
        width, height = rng.choice(SIZES)
        project.add_image(f"C:/review/{folder}/img{i}.tif", f"img{i}",
                          group, width, height)
    for _ in range(rng.randint(0, 10)):
        image = rng.choice(list(project.images.values()))
        add_label(project, image, rng.choice(project.classes),
                  rng.uniform(0, image.original_width),
                  rng.uniform(0, image.original_height))
    return project


def add_label(project, image, class_name, x, y, stamp=None):
    label = project.add_label(class_name, float(x), float(y), 0.0, 0.0,
                              image.name, image.group, image.path)
    if stamp:
        label.attribution["created"] = dict(stamp)
    return label


def make_records(rng, project, n, noted=0.25, near=0.2):
    """A review file's records: chips on the project's images, some near
    a label already there, some with a note from an earlier round (its
    label made in the project, or long gone)."""
    images = list(project.images.values())
    records = []
    for i in range(n):
        image = rng.choice(images)
        width, height = image.original_width, image.original_height
        x = round(rng.uniform(0, width - 1), 1)
        y = round(rng.uniform(0, height - 1), 1)
        if image.labels and rng.random() < near:
            label = rng.choice(image.labels)
            x = round(min(max(label.pixel_x + rng.uniform(-7, 7), 0), width - 1), 1)
            y = round(min(max(label.pixel_y + rng.uniform(-7, 7), 0), height - 1), 1)
        if rng.random() < 0.06:
            cls = "not a class"
        else:
            cls = rng.choice(project.classes)
        score = rng.choice([round(rng.random(), 3), round(rng.random(), 2),
                            0.5, 0.9, 0.99])
        record = {"image": Path(image.path).name, "x": x, "y": y,
                  "class": cls, "score": score}
        if rng.random() < 0.1:
            record["image_width"] = width * 2
            record["image_height"] = height * 2
            record["x"] = x * 2
            record["y"] = y * 2
        if rng.random() < 0.2:
            record["description"] = rng.choice(WORDS)
        if rng.random() < noted:
            became = rng.choice(project.classes + ["ignore", "ignore"])
            note = {"became": became, "by": "Ann",
                    "at": "2026-11-01T09:00:00Z"}
            if became != "ignore":
                if rng.random() < 0.8:
                    label = add_label(project, image, became,
                                      x + rng.uniform(-3, 3),
                                      y + rng.uniform(-3, 3))
                    note["label_id"] = label.id
                    if rng.random() < 0.5:
                        note["label_x"] = label.pixel_x
                        note["label_y"] = label.pixel_y
                else:
                    note["label_id"] = 900000 + i      # long gone
            record["review"] = note
        records.append(record)
    return records


def write_file(name, records):
    path = WORK / name
    path.write_text(json.dumps(records), encoding="utf-8")
    return path


# -- the window and its host -----------------------------------------------------------

class Host:
    """The main window's part: the project, the import, its undo."""

    def __init__(self, project, rng):
        self.project = project
        self.rng = rng
        self.undo: list = []
        self.redo: list = []
        self.colours = colours_for(rng, project.classes)
        self.confirm = True
        self.typed = ""
        self.window = None
        self.step = None            # the step being recorded

    def classes_to_window(self):
        self.window.set_classes(self.project.classes, qcolours(self.colours))

    def remember(self):
        self.undo.append(copy.deepcopy(self.project))
        self.redo.clear()

    def on_import(self, chips, source):
        EVENTS.append(["import", [c.key for c in chips], source])
        self.remember()
        result = importer.apply_verdicts(self.project, chips, source)
        step = self.step
        step["outcomes"] = [[k, verdict_out(v)]
                            for k, v in result.outcomes.items()]
        w = self.window
        w.record_outcomes(result.outcomes)
        self.colours = self.colours_after()
        step["colours"] = self.colours
        self.classes_to_window()
        w.refresh_earlier()
        note = "Imported: " + result.summary(source) + "."
        w.note(note)
        step["project"] = project_out(self.project)
        step["note"] = note

    def colours_after(self):
        """One colour a class, as many as the project has now."""
        if not self.colours:
            return []
        return [PALETTE[i % len(PALETTE)]
                for i in range(len(self.project.classes))]

    def on_class(self, name):
        EVENTS.append(["class", name])
        name = identity.clean(name)
        if not name or name in self.project.classes:
            return
        self.project.classes.append(name)
        self.colours = self.colours_after()
        self.step["colours"] = self.colours
        self.classes_to_window()

    def history(self, back: bool):
        EVENTS.append(["undo" if back else "redo"])
        source, target = ((self.undo, self.redo) if back
                          else (self.redo, self.undo))
        if not source:
            return
        target.append(self.project)
        before = list(self.project.classes)
        self.project = source.pop()
        step = self.step
        if self.project.classes != before:
            self.colours = self.colours_after()
            step["colours"] = self.colours
            step["classes_changed"] = True
            self.classes_to_window()
        self.window.refresh_earlier(rebuild=False)
        step["project"] = project_out(self.project)


def new_window(host):
    w = W.ModelReviewWindow(lambda: host.project)
    host.window = w
    w.import_requested.connect(host.on_import)
    w.class_requested.connect(host.on_class)
    w.save_requested.connect(lambda: EVENTS.append(["save"]))
    w.undo_requested.connect(lambda: host.history(True))
    w.redo_requested.connect(lambda: host.history(False))
    w.open_dialog = lambda: EVENTS.append(["open_dialog"])
    w._say = lambda text: EVENTS.append(["say", text])
    w._confirm_import = lambda text: (EVENTS.append(["confirm", text])
                                      or host.confirm)
    w._ask_class_name = lambda: host.typed
    w.detail.measure_button.toggled.connect(
        lambda _on: EVENTS.append(["measure"]))
    return w


def reset_settings(rng, options=None):
    """Settings cleared; some set, as a user's might be; the values set
    are returned for the first step."""
    s = app_settings()
    s.clear()
    chosen = {}
    if options is None:
        options = {}
        if rng.random() < 0.92:
            options["per_page"] = rng.choice([6, 7, 8, 10, 12, 20])
        if rng.random() < 0.4:
            options["columns"] = rng.randint(1, 8)
        if rng.random() < 0.3:
            options["show_reviewed"] = rng.random() < 0.6
        if rng.random() < 0.3:
            options["show_labelled"] = rng.random() < 0.5
        if rng.random() < 0.15:
            options["score_floor"] = rng.choice([0.25, 0.5])
        if rng.random() < 0.2:
            options["chip_px"] = rng.choice([32, 64, 128])
        if rng.random() < 0.2:
            options["labelled_px"] = rng.choice([4, 20, 40])
        if rng.random() < 0.2:
            options["order"] = rng.sample(CLASS_POOL, rng.randint(1, 6))
    keys = {"per_page": "model_review/per_page",
            "columns": "model_review/columns",
            "chip_px": "model_review/chip_size",
            "labelled_px": "model_review/labelled_px",
            "score_floor": "model_review/min_score"}
    for name, key in keys.items():
        if name in options:
            s.setValue(key, options[name])
            chosen[name] = options[name]
    if "show_reviewed" in options:
        s.setValue("model_review/show_reviewed",
                   "true" if options["show_reviewed"] else "false")
        chosen["show_reviewed"] = options["show_reviewed"]
    if "show_labelled" in options:
        s.setValue("model_review/show_labelled",
                   "true" if options["show_labelled"] else "false")
        chosen["show_labelled"] = options["show_labelled"]
    if "order" in options:
        s.setValue("model_review/class_order", json.dumps(options["order"]))
        chosen["order"] = options["order"]
    s.sync()
    return chosen


# -- the keys --------------------------------------------------------------------------

CTRL = int(Qt.ControlModifier)
SHIFT = int(Qt.ShiftModifier)
ALT = int(Qt.AltModifier)

KEYS = {
    **{str(d): getattr(Qt, f"Key_{d}") for d in range(10)},
    "Delete": Qt.Key_Delete, "Backspace": Qt.Key_Backspace,
    "Escape": Qt.Key_Escape, "PageDown": Qt.Key_PageDown,
    "PageUp": Qt.Key_PageUp, "Left": Qt.Key_Left, "Right": Qt.Key_Right,
    "Up": Qt.Key_Up, "Down": Qt.Key_Down, "Home": Qt.Key_Home,
    "End": Qt.Key_End, "Space": Qt.Key_Space, "Enter": Qt.Key_Return,
    "A": Qt.Key_A, "I": Qt.Key_I, "M": Qt.Key_M, "R": Qt.Key_R,
    "S": Qt.Key_S, "O": Qt.Key_O, "Z": Qt.Key_Z, "Y": Qt.Key_Y,
    "X": Qt.Key_X, "B": Qt.Key_B,
}
# The shifted digits as a US layout reports them: the symbol, not the digit.
SHIFTED = {"1": Qt.Key_Exclam, "2": Qt.Key_At, "3": Qt.Key_NumberSign,
           "4": Qt.Key_Dollar, "5": Qt.Key_Percent, "6": Qt.Key_AsciiCircum,
           "7": Qt.Key_Ampersand, "8": Qt.Key_Asterisk,
           "9": Qt.Key_ParenLeft, "0": Qt.Key_ParenRight}

PLAIN_KEYS = (["1", "2", "3", "4", "5", "9", "0", "Delete", "Backspace",
               "Escape", "PageDown", "PageUp", "Left", "Right", "Right",
               "Right", "Up", "Down", "Home", "End", "Space", "Enter",
               "Enter", "I", "M", "R", "S", "X"])
CTRL_KEYS = ["A", "Z", "Z", "Y", "S", "O", "Enter", "B"]


def press(w, name, ctrl=False, shift=False, alt=False, symbol=False):
    mods = (CTRL if ctrl else 0) | (SHIFT if shift else 0) | (ALT if alt else 0)
    key = SHIFTED[name] if symbol else KEYS[name]
    w.keyPressEvent(QKeyEvent(QEvent.KeyPress, key, Qt.KeyboardModifiers(mods)))


# -- a session --------------------------------------------------------------------------

class Session:
    def __init__(self, seed, kind="random", project=None, records=None,
                 options=None):
        self.seed = seed
        self.kind = kind
        self.rng = rng = random.Random(seed)
        self.steps = []
        self.last = {}
        self.last_keys = None
        self.last_chips = {}
        chosen = reset_settings(rng, options)
        self.host = host = Host(project or make_project(rng), rng)
        EVENTS.clear()
        self.w = new_window(host)
        self.record({"op": "new", "options": chosen})
        host.classes_to_window()
        self.record({"op": "classes", "names": list(host.project.classes),
                     "colours": host.colours})
        if records is None:
            records = make_records(rng, host.project,
                                   rng.choice([3, 12, 25, 40, 40, 60, 80])
                                   if rng.random() < 0.95 else 0)
        self.open(records)

    def open(self, records):
        captured = []
        match = W.match_candidates

        def recording(candidates, project, malformed=0):
            chips, report = match(candidates, project, malformed)
            captured.append([matched_out(c) for c in chips])
            return chips, report
        W.match_candidates = recording
        path = write_file(f"s{self.seed}_{len(self.steps)}.json", records)
        step = {"op": "open", "name": path.name,
                "project": project_out(self.host.project)}
        self.host.step = step
        try:
            opened = self.w.open_file(path, ask=False)
        finally:
            W.match_candidates = match
        step["opened"] = opened
        step["chips"] = captured[0] if opened else []
        self.record(step)

    def record(self, step):
        """Only what changed since the step before: a value the same as
        then is left out, the chips by key (their order when it moved),
        the events when there were any."""
        now = state(self.w)
        digests = now.pop("chips")
        events = now.pop("events")
        out = {}
        for key, value in now.items():
            if key not in self.last or self.last[key] != value:
                out[key] = value
                self.last[key] = value
        keys = [d[0] for d in digests]
        if keys != self.last_keys:
            out["chip_keys"] = keys
            self.last_keys = keys
        changed = [d for d in digests if self.last_chips.get(d[0]) != d]
        if changed:
            out["chips"] = changed
        self.last_chips = {d[0]: d for d in digests}
        if events:
            out["events"] = events
        step["state"] = out
        self.steps.append(step)

    def do(self, step, action):
        """Run ``action`` with the step in the host's hands (an import or
        an undo puts what it did on it), then record."""
        self.host.step = step
        action()
        self.record(step)

    # -- one random step ------------------------------------------------------------

    def random_step(self):
        rng, w, host = self.rng, self.w, self.host
        roll = rng.random()
        shown = w.shown_keys()
        if roll < 0.20:
            if shown and rng.random() < 0.95:
                key = rng.choice(shown)
            else:
                others = [k for k in w.listed_keys() if k not in shown]
                key = rng.choice(others) if others else 99999
            ctrl = rng.random() < 0.25
            shift = rng.random() < 0.2
            self.do({"op": "click", "key": key, "ctrl": ctrl, "shift": shift},
                    lambda: w._on_cell_clicked(
                        key, Qt.KeyboardModifiers((CTRL if ctrl else 0)
                                                  | (SHIFT if shift else 0))))
        elif roll < 0.50:
            self.random_key()
        elif roll < 0.53:
            if not shown:
                return
            key = rng.choice(shown)
            self.do({"op": "right_click", "key": key},
                    lambda: w._on_cell_cleared(key))
        elif roll < 0.57:
            if not shown:
                return
            key = rng.choice(shown) if rng.random() < 0.3 else (
                w._last_click[0] if w._last_click else rng.choice(shown))
            self.double_click(key)
        elif roll < 0.60:
            delta = rng.choice([1, 1, -1])
            self.do({"op": "page", "delta": delta},
                    lambda: w._step_page(delta))
        elif roll < 0.62:
            value = rng.choice([5, 6, 7, 8, 9, 12, 30, 700])
            self.do({"op": "per_page", "value": value},
                    lambda: w.page_spin.setValue(value))
        elif roll < 0.63:
            value = rng.choice([1, 3, 6, 16, 20])
            self.do({"op": "columns", "value": value},
                    lambda: w.columns_spin.setValue(value))
        elif roll < 0.645:
            value = rng.choice([2, 10, 25, 60])
            self.do({"op": "labelled_px", "value": value},
                    lambda: w.labelled_spin.setValue(value))
        elif roll < 0.655:
            value = rng.choice([32, 64, 224])
            self.do({"op": "chip_px", "value": value},
                    lambda: w.chip_spin.setValue(value))
        elif roll < 0.67:
            value = rng.choice([0.0, 0.0, 0.3, 0.5, 0.9, 0.95])
            self.do({"op": "score_floor", "value": value},
                    lambda: w.score_spin.setValue(value))
        elif roll < 0.69:
            on = rng.random() < 0.6
            self.do({"op": "show_reviewed", "on": on},
                    lambda: w.show_reviewed_check.setChecked(on))
        elif roll < 0.71:
            on = rng.random() < 0.5
            self.do({"op": "show_labelled", "on": on},
                    lambda: w.show_labelled_check.setChecked(on))
        elif roll < 0.74:
            combo = w.class_filter
            if combo.count() == 0:
                return
            index = rng.randrange(combo.count())
            self.do({"op": "predicted", "index": index},
                    lambda: combo.setCurrentIndex(index))
        elif roll < 0.78:
            combo = w.verdict_filter
            choices = [i for i in range(combo.count())
                       if combo.itemData(i) is not None
                       and combo.model().item(i).isEnabled()]
            index = rng.choice(choices)
            self.do({"op": "show", "index": index},
                    lambda: combo.setCurrentIndex(index))
        elif roll < 0.79:
            if not w._suggestions:
                return
            combo = w.order_combo
            index = rng.randrange(combo.count())
            self.do({"op": "order", "index": index},
                    lambda: combo.setCurrentIndex(index))
        elif roll < 0.80:
            if not w._suggestions:
                return
            combo = w.suggested_filter
            index = rng.randrange(combo.count())
            self.do({"op": "suggested", "index": index},
                    lambda: combo.setCurrentIndex(index))
        elif roll < 0.815:
            if not w._classes:
                return
            index = rng.randrange(len(w._classes))
            self.do({"op": "label_pick", "index": index},
                    lambda: (w.label_combo.setCurrentIndex(index),
                             w._on_label_picked(index)))
        elif roll < 0.825:
            self.do({"op": "ignore_click"}, lambda: w.ignore_button.click())
        elif roll < 0.835:
            self.panel_step()
        elif roll < 0.845:
            self.do({"op": "ignore_rest"}, w.ignore_rest_of_page)
        elif roll < 0.86:
            self.suggest()
        elif roll < 0.865:
            self.do({"op": "accept"}, w.accept_suggestions)
        elif roll < 0.875:
            value = rng.choice([0.5, 0.7, 0.9, 0.99])
            self.do({"op": "accept_page", "floor": value},
                    lambda: (w.accept_spin.setValue(value), w.accept_page()))
        elif roll < 0.885:
            self.auto_centre()
        elif roll < 0.89:
            on = rng.random() < 0.6
            self.do({"op": "as_new", "on": on}, lambda: w._on_as_new(on))
        elif roll < 0.90:
            if not shown:
                return
            key = rng.choice(shown)

            def hover():
                w._hover_key = key
                w._on_hover_rest()
            self.do({"op": "hover", "key": key}, hover)
        elif roll < 0.95:
            self.project_edit()
        elif roll < 0.96:
            self.rename_class()
        elif roll < 0.965:
            self.add_class()
        elif roll < 0.97:
            self.remove_class()
        elif roll < 0.975:
            self.do({"op": "show_on_image"}, w.show_on_image)
        elif roll < 0.98:
            self.hidden_refresh()
        elif roll < 0.985:
            records = make_records(rng, host.project, rng.choice([0, 5, 30]))
            self.open(records)
        else:
            if not shown:
                return
            key = rng.choice(shown)
            self.recentre(key, rng.uniform(-40, 40), rng.uniform(-40, 40))

    def random_key(self, name=None, ctrl=None, shift=None, alt=False,
                   confirm=None):
        rng, w = self.rng, self.w
        symbol = False
        if name is None:
            roll = rng.random()
            if roll < 0.15:
                ctrl, shift, name = True, False, rng.choice(CTRL_KEYS)
                if name == "Z" and rng.random() < 0.3:
                    shift = True            # Ctrl+Shift+Z
            elif roll < 0.22:
                ctrl, shift = False, True
                name = rng.choice(["1", "2", "5", "9", "0", "Right"])
                symbol = name != "Right" and rng.random() < 0.6
            elif roll < 0.24:
                ctrl, shift, alt = False, False, True
                name = rng.choice(["1", "Right"])
            else:
                ctrl, shift, name = False, False, rng.choice(PLAIN_KEYS)
        ctrl, shift = bool(ctrl), bool(shift)
        self.host.confirm = (rng.random() < 0.8) if confirm is None else confirm
        step = {"op": "key", "key": name, "ctrl": ctrl, "shift": shift,
                "alt": alt, "symbol": symbol, "confirm": self.host.confirm}
        self.do(step, lambda: press(w, name, ctrl, shift, alt, symbol))

    def double_click(self, key, recentre=None):
        """The second press of a double-click; ``recentre`` (dx, dy) from
        the centre, where it landed on the picture."""
        w = self.w
        step = {"op": "double_click", "key": key}

        def act():
            w._on_cell_double_clicked(key)
            if recentre is not None:
                self._recentre(step, key, *recentre)
        self.do(step, act)

    def recentre(self, key, dx, dy):
        step = {"op": "recentre", "key": key}
        self.do(step, lambda: self._recentre(step, key, dx, dy))

    def _recentre(self, step, key, dx, dy):
        """A double-click on the picture: its frame stood in for, as the
        picture would have been read around the centre."""
        w = self.w
        chip = w._by_key.get(key)
        cell = w._cells.get(key)
        if chip is None or cell is None:
            return
        x0, y0 = int(chip.pixel_x) - 32, int(chip.pixel_y) - 32
        col = chip.pixel_x - x0 + dx
        row = chip.pixel_y - y0 + dy
        cell.frame = (x0, y0)
        step["x"] = x0 + col
        step["y"] = y0 + row
        w._on_cell_recentred(key, col, row)

    def suggest(self, every=False, sure=False):
        rng, w = self.rng, self.w
        names = list(w._classes) + ["ignore"]
        if rng.random() < 0.1:
            names.append("gone class")
        chips = list(w._chips)
        picked = chips if every else rng.sample(chips, len(chips) // 2)
        suggestions = {}
        out = []
        for chip in picked:
            name = rng.choice(names)
            confidence = (rng.choice([0.95, 0.99]) if sure
                          else round(rng.uniform(0.3, 1.0), 3))
            others = [n for n in names if n != name]
            probs = {name: confidence}
            for other in rng.sample(others, min(len(others), 2)):
                probs[other] = round(rng.uniform(0, 1 - confidence), 3)
            suggestions[chip.key] = Suggestion(name, confidence, probs)
            out.append([chip.key, name, confidence, [[c, p] for c, p in probs.items()]])
        if rng.random() < 0.2:
            suggestions[99999] = Suggestion(names[0], 0.5, {names[0]: 0.5})
            out.append([99999, names[0], 0.5, [[names[0], 0.5]]])
        n = len(suggestions)
        note = (f"{n} chip{'' if n == 1 else 's'} given a suggestion, the "
                "grid ordered by it.")

        def act():
            w._take_suggestions(suggestions)
            w._note = note
            w._show_counts()
        self.do({"op": "suggest", "suggestions": out, "note": note}, act)

    def auto_centre(self):
        """Auto-center with pictures for some chips of the page, the
        finder's answer made up for each: nothing clearer, or a point."""
        rng, w = self.rng, self.w
        plan = {}
        # Only this step's made-up pictures: none arrive otherwise.
        w._pixels.clear()
        w._frames.clear()
        for key in w.shown_keys():
            roll = rng.random()
            if roll < 0.3:
                continue                    # no picture yet
            chip = w._by_key[key]
            x0, y0 = int(chip.pixel_x) - 16, int(chip.pixel_y) - 16
            w._pixels[key] = np.full((2, 2, 3), float(key))
            w._frames[key] = (x0, y0)
            if roll < 0.45:
                plan[key] = None
            elif roll < 0.55:
                plan[key] = (chip.pixel_x - x0 + 0.2, chip.pixel_y - y0)
            else:
                plan[key] = (chip.pixel_x - x0 + rng.uniform(-9, 9),
                             chip.pixel_y - y0 + rng.uniform(-9, 9))
        found_by = {}
        finder = W.find_centre

        def find(gray, centre, radius):
            key = int(gray[0, 0])
            answer = plan[key]
            x0, y0 = w._frames[key]
            found_by[key] = (None if answer is None
                             else [x0 + answer[0], y0 + answer[1]])
            return answer
        W.find_centre = find
        step = {"op": "auto_centre"}
        try:
            self.do(step, w._auto_centre)
        finally:
            W.find_centre = finder
        step["found"] = [[k, v] for k, v in found_by.items()]
        step["pictures"] = sorted(plan)

    def panel_step(self):
        rng, w = self.rng, self.w
        panel = w.labels_panel
        roll = rng.random()
        rows = panel.rows()
        if roll < 0.35:
            if not rows:
                return
            row = rng.randrange(len(rows))

            def click():
                panel._on_item(panel.list.item(row))
            self.do({"op": "panel_click", "row": row}, click)
        elif roll < 0.6:
            text = rng.choice(["", "a", " R", "o", "zz", "ÖGAT", "ig", "e"])
            self.do({"op": "panel_filter", "text": text},
                    lambda: panel.filter.setText(text))
        elif roll < 0.72:
            self.do({"op": "panel_enter"}, panel._pick_first)
        elif roll < 0.8:
            def escape():
                panel.filter.keyPressEvent(
                    QKeyEvent(QEvent.KeyPress, Qt.Key_Escape, Qt.NoModifier))
            self.do({"op": "panel_escape"}, escape)
        else:
            self.panel_drop()

    def panel_drop(self, source=None, target=None):
        """A class dragged up or down the list: Qt's InternalMove puts
        the row where it was dropped; then the panel's own fix-up."""
        rng, w = self.rng, self.w
        panel = w.labels_panel
        n = panel.list.count()
        if panel.filter.text().strip() or n < 2:
            return
        if source is None:
            source = rng.randrange(1, n)            # Ignore is not dragged
        if target is None:
            target = rng.randrange(n)

        def drop():
            item = panel.list.takeItem(source)
            panel.list.insertItem(target, item)
            panel.list._after_drop()
        self.do({"op": "panel_drop", "from": source, "to": target}, drop)

    def project_edit(self):
        """Labels edited on the map, or an image removed: the window
        refreshed as refresh_labels does it, the window shown."""
        rng, w, host = self.rng, self.w, self.host
        project = host.project
        images = list(project.images.values())
        labels = [(image, label) for image in images for label in image.labels]
        roll = rng.random()
        how = None
        host.remember()
        if roll < 0.35 and images:
            # A label by hand: near a chip, or anywhere.
            chips = [c for c in w._chips if c.image_path in project.images]
            if chips and rng.random() < 0.8:
                chip = rng.choice(chips)
                image = project.images[chip.image_path]
                x = chip.pixel_x + rng.uniform(-8, 8)
                y = chip.pixel_y + rng.uniform(-8, 8)
            else:
                image = rng.choice(images)
                x = rng.uniform(0, image.original_width)
                y = rng.uniform(0, image.original_height)
            add_label(project, image, rng.choice(project.classes), x, y,
                      STAMP if rng.random() < 0.3 else None)
            how = "add"
        elif roll < 0.6 and labels:
            image, label = rng.choice(labels)
            project.remove_label(label.id)
            how = "remove"
        elif roll < 0.8 and labels:
            image, label = rng.choice(labels)
            far = rng.random() < 0.3
            dx = rng.uniform(-300, 300) if far else rng.uniform(-6, 6)
            dy = rng.uniform(-300, 300) if far else rng.uniform(-6, 6)
            project.move_label(label.id, label.pixel_x + dx,
                               label.pixel_y + dy, 0.0, 0.0)
            how = "move"
        elif roll < 0.93 and labels:
            image, label = rng.choice(labels)
            label.class_name = rng.choice(project.classes)
            how = "reclass"
        elif len(images) > 1 or rng.random() < 0.3:
            if not images:
                host.undo.pop()
                return
            image = rng.choice(images)
            project.remove_image(image.path)
            how = "remove_image"
        else:
            host.undo.pop()
            return
        rebuild = rng.random() < 0.2
        self.do({"op": "project", "how": how, "rebuild": rebuild,
                 "project": project_out(project)},
                lambda: w.refresh_earlier(rebuild=rebuild))

    def rename_class(self):
        """Rename Class on the main window: the window's verdicts first,
        then the project, the classes, a refresh."""
        rng, w, host = self.rng, self.w, self.host
        project = host.project
        old = rng.choice(project.classes)
        if rng.random() < 0.3 and len(project.classes) > 1:
            new = rng.choice([c for c in project.classes if c != old])
        else:
            new = rng.choice([c for c in CLASS_POOL + ["renamed"]
                              if c not in project.classes] or ["renamed2"])
        step = {"op": "rename", "old": old, "new": new}

        def act():
            w.rename_verdicts(old, new)
            host.remember()
            project.rename_class(old, new)
            host.colours = host.colours_after()
            step["colours"] = host.colours
            host.classes_to_window()
            w.refresh_earlier()
            step["project"] = project_out(project)
        self.do(step, act)

    def add_class(self, typed=None):
        rng, w, host = self.rng, self.w, self.host
        host.typed = typed if typed is not None else rng.choice(
            ["  new  kind ", "rock", "", "Wake", rng.choice(CLASS_POOL), "x" * 3])
        step = {"op": "add_class", "typed": host.typed}
        self.do(step, w._add_class)
        step["project"] = project_out(host.project)

    def remove_class(self, name=None, last=False):
        """A class taken out of the project, its labels with it (``last``:
        even the only one)."""
        rng, w, host = self.rng, self.w, self.host
        project = host.project
        if len(project.classes) < (1 if last else 2):
            return
        if name is None:
            name = rng.choice(project.classes)
        step = {"op": "remove_class", "name": name}

        def act():
            host.remember()
            project.remove_class(name)
            host.colours = host.colours_after()
            step["colours"] = host.colours
            host.classes_to_window()
            w.refresh_earlier(rebuild=False)
            step["project"] = project_out(project)
        self.do(step, act)

    def hidden_refresh(self):
        """The labels changed while the window was hidden, then shown."""
        rng, w, host = self.rng, self.w, self.host
        project = host.project
        labels = [label for image in project.images.values()
                  for label in image.labels]
        if not labels:
            return
        host.remember()
        project.remove_label(rng.choice(labels).id)
        step = {"op": "hidden_refresh", "project": project_out(project)}
        self.do(step, w.refresh_labels)
        self.do({"op": "shown"}, lambda: w.showEvent(QShowEvent()))

    def finish(self):
        w = self.w
        w.loader.shutdown(0)
        w.deleteLater()
        _app.processEvents()
        return {"seed": self.seed, "kind": self.kind, "steps": self.steps}


# -- the sessions --------------------------------------------------------------------------

def random_session(seed):
    s = Session(seed)
    for _ in range(s.rng.choice([40, 60, 80])):
        s.random_step()
    return s.finish()


def last_page_session(seed):
    """Pages to the last and past it, the cursor off either end, Ignore
    the rest of the last page, End and Home, a refill at the end."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=4, n_images=2)
    records = make_records(rng, project, 29, noted=0.0, near=0.0)
    s = Session(seed, "last_page", project, records,
                options={"per_page": 6, "columns": 3})
    for _ in range(6):
        s.random_key("PageDown")
    s.random_key("Right")
    s.random_key("End")
    s.random_key("Right")
    s.random_key("Right")
    s.random_key("PageUp")
    s.random_key("Home")
    s.random_key("Left")
    s.random_key("Left")
    s.random_key("Up")
    for _ in range(5):
        s.random_key("PageDown")
    s.random_key("1")
    s.do({"op": "ignore_rest"}, s.w.ignore_rest_of_page)
    s.do({"op": "ignore_rest"}, s.w.ignore_rest_of_page)
    s.random_key("I")
    s.do({"op": "show", "index": 1},
         lambda: s.w.verdict_filter.setCurrentIndex(1))     # To look at
    s.random_key("Right")
    for _ in range(8):
        s.random_key("Down")
    s.random_key("Enter")
    for _ in range(20):
        s.random_key("Enter")
    s.random_key("I")
    for _ in range(25):
        s.random_step()
    return s.finish()


def accept_page_session(seed):
    """Suggestions for every chip; Accept the page while pages follow,
    the Show: list settling at the page turn; Accept (S) on the cursor
    and on picked chips; the order by suggestion and back."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=2)
    records = make_records(rng, project, 40, noted=0.1)
    s = Session(seed, "accept_page", project, records,
                options={"per_page": 8})
    s.suggest(every=True, sure=True)
    s.do({"op": "show", "index": 1},
         lambda: s.w.verdict_filter.setCurrentIndex(1))
    s.do({"op": "accept_page", "floor": 0.9},
         lambda: (s.w.accept_spin.setValue(0.9), s.w.accept_page()))
    s.random_key("PageDown")
    s.do({"op": "accept_page", "floor": 0.99},
         lambda: (s.w.accept_spin.setValue(0.99), s.w.accept_page()))
    s.random_key("Right")
    s.random_key("S")
    s.random_key("S")
    s.random_key("PageDown")
    s.random_key("PageUp")
    s.random_key("Z", ctrl=True)
    s.random_key("Z", ctrl=True)
    s.random_key("Y", ctrl=True)
    shown = s.w.shown_keys()
    for key in shown[:3]:
        s.do({"op": "click", "key": key, "ctrl": True, "shift": False},
             lambda key=key: s.w._on_cell_clicked(
                 key, Qt.KeyboardModifiers(CTRL)))
    s.random_key("S")
    s.do({"op": "order", "index": 0},
         lambda: s.w.order_combo.setCurrentIndex(0))
    s.do({"op": "suggested", "index": 1},
         lambda: s.w.suggested_filter.setCurrentIndex(1))
    for _ in range(3):
        s.do({"op": "accept_page", "floor": 0.5},
             lambda: (s.w.accept_spin.setValue(0.5), s.w.accept_page()))
        s.random_key("PageDown")
    for _ in range(30):
        s.random_step()
    return s.finish()


def refill_session(seed):
    """On a later page, the project changes under it: labels put on the
    page's chips (labelled already, hidden), an import that takes chips
    off the list, the import undone and redone - the page kept at the
    first chip it showed still listed."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=2)
    records = make_records(rng, project, 50, noted=0.15, near=0.0)
    s = Session(seed, "refill", project, records,
                options={"per_page": 7, "show_labelled": False,
                         "show_reviewed": False})
    w, host = s.w, s.host
    s.random_key("PageDown")
    s.random_key("PageDown")
    # Labels on two of the page's chips: labelled already, and hidden.
    host.remember()
    for key in w.shown_keys()[:2]:
        chip = w._by_key[key]
        add_label(host.project, host.project.images[chip.image_path],
                  host.project.classes[0], chip.pixel_x + 1, chip.pixel_y)
    s.do({"op": "project", "how": "add", "rebuild": False,
          "project": project_out(host.project)},
         lambda: w.refresh_earlier(rebuild=False))
    # Verdicts on this page and the one before, then an import.
    s.random_key("Right")
    for _ in range(5):
        s.random_key("1")
    s.random_key("PageUp")
    s.random_key("Right")
    s.random_key("0")
    s.random_key("2")
    s.random_key("PageDown")
    s.random_key("PageDown")
    s.random_key("Enter", ctrl=True, confirm=False)
    s.random_key("Enter", ctrl=True, confirm=True)
    s.random_key("Z", ctrl=True)            # the project's: the import
    s.random_key("Y", ctrl=True)            # ...and again
    s.random_key("Z", ctrl=True, shift=True)
    s.do({"op": "show_reviewed", "on": True},
         lambda: w.show_reviewed_check.setChecked(True))
    s.random_key("PageDown")
    s.random_key("PageDown")
    s.random_key("Right")
    s.random_key("3")
    # A label taken away from under a reviewed chip on the page.
    reviewed = [w._by_key[k] for k in w.shown_keys()
                if w._by_key[k].reviewed_before()
                and w._by_key[k].held is not None]
    if reviewed:
        host.remember()
        host.project.remove_label(reviewed[0].held)
        s.do({"op": "project", "how": "remove", "rebuild": False,
              "project": project_out(host.project)},
             lambda: w.refresh_earlier(rebuild=False))
    for _ in range(40):
        s.random_step()
    return s.finish()


def empty_session(seed):
    """A file whose chips all go: their image removed; the keys on an
    empty grid; then a file whose chips are all reviewed and hidden."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=2, n_images=1)
    records = make_records(rng, project, 9, noted=0.0)
    s = Session(seed, "empty", project, records, options={"per_page": 6})
    w, host = s.w, s.host
    s.random_key("Right")
    s.random_key("1")
    host.remember()
    path = next(iter(host.project.images))
    host.project.remove_image(path)
    s.do({"op": "project", "how": "remove_image", "rebuild": False,
          "project": project_out(host.project)},
         lambda: w.refresh_earlier(rebuild=False))
    for name in ["Right", "Left", "Home", "End", "Enter", "I", "Space",
                 "1", "0", "Delete", "M", "S", "PageDown", "PageUp"]:
        s.random_key(name)
    s.random_key("A", ctrl=True)
    s.random_key("Enter", ctrl=True)
    s.random_key("Z", ctrl=True)
    # A file of chips all reviewed before: none listed, Show reviewed off.
    image = host.project.add_image("C:/review/top/img9.tif", "img9", "",
                                   1000, 800)
    records = []
    for i in range(8):
        records.append({"image": "img9.tif", "x": 100.0 + 50 * i,
                        "y": 200.0, "class": host.project.classes[0],
                        "score": 0.5,
                        "review": {"became": "ignore", "by": "Ann",
                                   "at": "2026-11-01T09:00:00Z"}})
    s.open(records)
    for name in ["Right", "Enter", "PageDown", "I"]:
        s.random_key(name)
    s.do({"op": "show_reviewed", "on": True},
         lambda: w.show_reviewed_check.setChecked(True))
    for name in ["Right", "1", "Right", "Delete", "Escape"]:
        s.random_key(name)
    s.do({"op": "show", "index": 5},
         lambda: w.verdict_filter.setCurrentIndex(5))     # Reviewed before
    s.do({"op": "show_reviewed", "on": False},
         lambda: w.show_reviewed_check.setChecked(False))
    for _ in range(15):
        s.random_step()
    return s.finish()


def undo_session(seed):
    """Verdicts and a centre move on page one, the page turned, then
    undone and redone from the next page; a double-click's first click
    taken back; Ctrl-click then a double-click."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=2)
    records = make_records(rng, project, 20, noted=0.2)
    s = Session(seed, "undo", project, records, options={"per_page": 6})
    w = s.w
    shown = w.shown_keys()
    s.do({"op": "click", "key": shown[0], "ctrl": False, "shift": False},
         lambda: w._on_cell_clicked(shown[0], Qt.KeyboardModifiers(0)))
    s.double_click(shown[0], recentre=(5.0, -3.0))
    s.do({"op": "click", "key": shown[1], "ctrl": False, "shift": False},
         lambda: w._on_cell_clicked(shown[1], Qt.KeyboardModifiers(0)))
    s.do({"op": "click", "key": shown[4], "ctrl": False, "shift": True},
         lambda: w._on_cell_clicked(shown[4], Qt.KeyboardModifiers(SHIFT)))
    s.do({"op": "click", "key": shown[2], "ctrl": True, "shift": False},
         lambda: w._on_cell_clicked(shown[2], Qt.KeyboardModifiers(CTRL)))
    s.double_click(shown[2])
    s.recentre(shown[3], 12.0, 9.0)
    s.random_key("PageDown")
    for _ in range(6):
        s.random_key("Z", ctrl=True)
    for _ in range(3):
        s.random_key("Y", ctrl=True)
    s.random_key("PageUp")
    s.random_key("Z", ctrl=True, shift=True)
    s.random_key("Right")
    s.random_key("Delete")
    s.random_key("Z", ctrl=True)
    for _ in range(30):
        s.random_step()
    return s.finish()


def panel_session(seed):
    """Twenty classes: Shift+1 to Shift+9, the Labels panel's filter,
    Enter and Escape in it, classes dragged into place, a saved order,
    a class renamed with its place kept."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=20, n_images=2)
    records = make_records(rng, project, 30, noted=0.1)
    s = Session(seed, "panel", project, records,
                options={"per_page": 10,
                         "order": [project.classes[5], "no such",
                                   project.classes[12]]})
    s.random_key("Right")
    for digit in ["1", "2", "9", "0"]:
        s.random_key(digit, shift=True)
    s.random_key("5", ctrl=False, shift=True)
    for text in ["a", "ig", "zz", ""]:
        s.do({"op": "panel_filter", "text": text},
             lambda text=text: s.w.labels_panel.filter.setText(text))
        s.do({"op": "panel_enter"}, s.w.labels_panel._pick_first)
    s.do({"op": "panel_filter", "text": "R"},
         lambda: s.w.labels_panel.filter.setText("R"))
    s.panel_drop(3, 1)           # not while the list is shortened
    s.do({"op": "panel_escape"}, lambda: s.w.labels_panel.filter.keyPressEvent(
        QKeyEvent(QEvent.KeyPress, Qt.Key_Escape, Qt.NoModifier)))
    s.panel_drop(3, 1)
    s.panel_drop(1, 12)
    s.panel_drop(20, 0)          # dropped above Ignore
    s.panel_drop(5, 5)
    s.rename_class()
    for _ in range(40):
        if rng.random() < 0.3:
            s.panel_step()
        else:
            s.random_step()
    return s.finish()


def click(s, key, ctrl=False, shift=False):
    mods = (CTRL if ctrl else 0) | (SHIFT if shift else 0)
    s.do({"op": "click", "key": key, "ctrl": ctrl, "shift": shift},
         lambda: s.w._on_cell_clicked(key, Qt.KeyboardModifiers(mods)))


def shrink_session(seed):
    """The last page's chips all imported, Show reviewed off: they leave
    the list with none of the page left, and the page settles on the new
    last page. Then labels crowded round two chips: the tooltip names the
    first three."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=2)
    records = make_records(rng, project, 22, noted=0.0, near=0.0)
    s = Session(seed, "shrink", project, records,
                options={"per_page": 6, "show_reviewed": False})
    w, host = s.w, s.host
    for _ in range(4):
        s.random_key("PageDown")
    s.random_key("A", ctrl=True)
    s.random_key("2")
    s.random_key("Enter", ctrl=True, confirm=True)
    host.remember()
    for key in w.shown_keys()[:2]:
        chip = w._by_key[key]
        image = host.project.images[chip.image_path]
        for i in range(4):
            add_label(host.project, image, host.project.classes[i % 3],
                      chip.pixel_x + 1 + i, chip.pixel_y - i)
    s.do({"op": "project", "how": "add", "rebuild": False,
          "project": project_out(host.project)},
         lambda: w.refresh_earlier(rebuild=False))
    for _ in range(20):
        s.random_step()
    return s.finish()


def undo_limit_session(seed):
    """More verdicts than the local undo keeps: the oldest go. All taken
    back, then the project's undo asked for."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=1)
    records = make_records(rng, project, 6, noted=0.0, near=0.0)
    s = Session(seed, "undo_limit", project, records, options={"per_page": 6})
    shown = s.w.shown_keys()
    for i in range(W.UNDO_LIMIT + 5):
        if i % len(shown) == 0:
            s.random_key("1" if (i // len(shown)) % 2 == 0 else "2")
        click(s, shown[i % len(shown)])
    for _ in range(W.UNDO_LIMIT + 2):
        s.random_key("Z", ctrl=True)
    s.random_key("Y", ctrl=True)
    return s.finish()


def lost_class_session(seed):
    """A verdict's class taken out of the project, then the step before it
    undone: the verdict it gives back is no class at all. The Labels
    panel's filter leaving only Ignore, and Enter."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=1)
    records = make_records(rng, project, 8, noted=0.0, near=0.0)
    s = Session(seed, "lost_class", project, records, options={"per_page": 6})
    w = s.w
    shown = w.shown_keys()
    first = w._classes[0]
    s.random_key("1")
    click(s, shown[0])
    click(s, shown[1])
    s.random_key("2")
    click(s, shown[0])
    s.remove_class(first)
    s.random_key("Z", ctrl=True)
    s.random_key("Z", ctrl=True)
    s.random_key("Y", ctrl=True)
    s.random_key("Y", ctrl=True)
    for text in ["gnor", "IGN "]:
        s.do({"op": "panel_filter", "text": text},
             lambda text=text: w.labels_panel.filter.setText(text))
        s.do({"op": "panel_enter"}, w.labels_panel._pick_first)
    for _ in range(20):
        s.random_step()
    return s.finish()


def no_classes_session(seed):
    """The project's classes all taken out under an open file: Ignore
    stays down, digits give nothing, a click says there is no class; then
    one added, and Ignore let go."""
    rng = random.Random(seed)
    project = L.LabelProject()
    project.classes = ["vessel", "rock"]
    project.add_image("C:/review/top/img0.tif", "img0", "", 1000, 800)
    records = [{"image": "img0.tif", "x": 100.0 + 60 * i, "y": 300.0,
                "class": "vessel", "score": round(0.5 + 0.05 * i, 2)}
               for i in range(8)]
    s = Session(seed, "no_classes", project, records, options={"per_page": 6})
    w = s.w
    s.remove_class("rock")
    s.remove_class("vessel", last=True)
    for _ in range(3):
        s.do({"op": "ignore_click"}, lambda: w.ignore_button.click())
    for name in ["1", "Right", "Enter", "0", "Enter"]:
        s.random_key(name)
    click(s, w.shown_keys()[3])
    s.add_class("rock")
    for _ in range(2):
        s.do({"op": "ignore_click"}, lambda: w.ignore_button.click())
    click(s, w.shown_keys()[4])
    for _ in range(15):
        s.random_step()
    return s.finish()


def main():
    sessions = [random_session(seed) for seed in range(36)]
    sessions += [last_page_session(seed) for seed in range(100, 103)]
    sessions += [accept_page_session(seed) for seed in range(110, 113)]
    sessions += [refill_session(seed) for seed in range(120, 124)]
    sessions += [empty_session(seed) for seed in range(130, 132)]
    sessions += [undo_session(seed) for seed in range(140, 143)]
    sessions += [panel_session(seed) for seed in range(150, 153)]
    sessions += [shrink_session(seed) for seed in range(160, 163)]
    sessions += [undo_limit_session(165)]
    sessions += [lost_class_session(seed) for seed in range(170, 172)]
    sessions += [no_classes_session(seed) for seed in range(180, 182)]
    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / "sessions.json"
    path.write_text(json.dumps({"sessions": sessions}, ensure_ascii=False,
                               separators=(",", ":")), encoding="utf-8")
    steps = sum(len(s["steps"]) for s in sessions)
    print(f"wrote {path} ({len(sessions)} sessions, {steps} steps, "
          f"{path.stat().st_size // 1024} KB)")


if __name__ == "__main__":
    main()
