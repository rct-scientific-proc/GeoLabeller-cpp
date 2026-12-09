"""Expected behaviour of the Model Review window's side parts, from the
Python app: the Details panel, the reference strip, Show on image and the
description popup.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_review_parts_fixtures.py

It writes tests/fixtures/review_parts/sessions.json. The file is committed,
so a C++ test run needs no Python.

The sessions are the grid's (make_review_grid_fixtures.py, imported here):
the Python app's own ModelReviewWindow driven offscreen on a project and a
review file made up for it, through the grid's random steps - clicks,
keys, pages, verdicts, imports, project edits, undo - and, mixed in, the
side parts' own: pictures arriving for Details (or failing, or arriving
late for a chip no longer in hand), the Context box, Measure (R) with
presses and moves on the picture at several widget sizes, the "as a new
label" tick, the Details switch, the reference strip's class box, its
columns and its pictures, Show on image (M) with the image read in the
background (the reads finishing in any order, failing, served from the
reader's cache), the display settings changing under it, the window
closed, the description popup, and the window shown again. Some images
have ground under them (UTM, geographic, Web Mercator, an affine with no
CRS, a scene across 180 degrees), so Details gives latitude and longitude
and Measure metres.

Scripted sessions besides reach what the random steps reach too seldom
(edge_session, order_session): a chip with more labels near it than
Details lists, a press exactly on the picture's corner, a picture failing
to read again under a Measure line, the chip in hand re-centred onto its
own centre, its move taken back while another page is up, a strip example
moved within and across its rounding, Show on image hopping back before a
read is done, suggestions taken for a page, the classes or the file
changing while Details is hidden, the window shown before any file is
open, and a strip class with more examples than a sort keeps in order by
luck.

After every step it records what the parts show: Details' every line, its
description, the tick, the button, the Context box, Measure's state and
words, the picture's frame, box, centre and the marks of the labels near;
the reference strip's class box, its examples, their tooltips, the count
line, the columns, which tiles have their picture, the dirty flag and the
generation; the image window's title, line, image, factor, box, mark,
wanted read and kept images; and every read the window asked for. A value
the same as at the step before is left out.

Beside the sessions, cases for the pure rules: the picture point under a
widget position, which near marks fall on the picture, the reference
tiles' side, the description popup's cut and place (some exactly at the
edge of fitting), a chip's frame, the image window's box and mark, and
Details' words for chips made up with every field set some way.

tests/oracle/mutate_review_parts.py checks that these cases catch changes
to the models: one change at a time, rebuilt and tested.

The window's settings live in a temporary folder (the grid script sets
GEOLABELLER_SETTINGS_DIR before the app is imported), cleared before each
session.
"""
import json
import random
import sys
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent))

import make_review_grid_fixtures as G                       # noqa: E402

import numpy as np                                          # noqa: E402
from PyQt5.QtCore import QEvent, QPoint, QPointF, QRect, QRectF, QSize, Qt  # noqa: E402
from PyQt5.QtGui import QMouseEvent, QPixmap, QShowEvent    # noqa: E402
from PyQt5.QtWidgets import QApplication, QGraphicsView     # noqa: E402

from app import snippets as _snippets                       # noqa: E402
from app.model_review import description_popup as DP        # noqa: E402
from app.model_review import detail as D                    # noqa: E402
from app.model_review import image_window as IW             # noqa: E402
from app.model_review import reference as R                 # noqa: E402
from app.model_review import window as W                    # noqa: E402
from app.settings_scope import settings as app_settings     # noqa: E402

OUT = G.CPP / "tests" / "fixtures" / "review_parts"

# -- the made-up world, wider than the grid's ----------------------------------------

G.SIZES = [(1000, 800), (640, 480), (2000, 1500), (5000, 3000), (1601, 900),
           (300, 4000)]
G.WORDS = ["a dark patch", "two hulls", "", "", "glint on the water", "Ögat",
           "line one\nline two", "a <b>bold</b> & claim > all",
           "  spaced  \r\n\r\nafter a gap",
           "para\u2028graph\x85next\x0bvt\x0cff\x1cfs\x1dgs\x1ers\u2029end",
           "trailing newline\n", "\n", "lone\rreturn",
           " ".join(["a long description of what the model saw here"] * 12)]

# Ground under an image: (affine, EPSG or None).
GEO = [
    ([0.5, 0.0, 500000.0, 0.0, -0.5, 6650000.0], 32633),
    ([30.0, 0.0, 400000.0, 0.0, -30.0, 6700000.0], 32633),
    ([1e-5, 0.0, 10.5, 0.0, -1e-5, 59.9], 4326),
    ([0.3, 0.1, 1200000.0, 0.05, -0.3, 8300000.0], 3857),
    ([1.0, 0.0, 0.0, 0.0, -1.0, 0.0], None),
    ([1e-4, 0.0, 179.95, 0.0, -1e-4, 10.0], 4326),
]
SIZE_OF: dict = {}          # image path -> (width, height): the file's own

_make_project = G.make_project


def make_project(rng, n_classes=None, n_images=None):
    project = _make_project(rng, n_classes, n_images)
    for image in project.images.values():
        SIZE_OF[image.path] = (image.original_width, image.original_height)
        if rng.random() < 0.6:
            coeffs, epsg = rng.choice(GEO)
            image.affine_coeffs = list(coeffs)
            image.crs_epsg = epsg
    return project


G.make_project = make_project

_project_out = G.project_out


def project_out(project):
    """The grid's record of the project, each image with its ground."""
    out = _project_out(project)
    for entry, image in zip(out["images"], project.images.values()):
        entry.append(image.affine_coeffs)
        entry.append(image.crs_epsg)
    return out


G.project_out = project_out

PARTS_KEYS = {"context": "model_review/context",
              "ref_columns": "model_review/reference_columns",
              "details": "model_review/details"}
_reset_settings = G.reset_settings


def reset_settings(rng, options=None):
    """The grid's settings, and the side parts': the Context box, the
    reference columns, Details on or off - some not numbers at all."""
    parts = None
    if options is not None and "parts" in options:
        options = dict(options)
        parts = options.pop("parts")
    chosen = _reset_settings(rng, options)
    if parts is None:
        parts = {}
        if rng.random() < 0.3:
            parts["context"] = rng.choice([1, 2, 4, 5, 8, 9, "x", " 6 "])
        if rng.random() < 0.3:
            parts["ref_columns"] = rng.choice([0, 1, 3, 4, 6, 7, "x"])
        if rng.random() < 0.1:
            parts["details"] = "false"
    s = app_settings()
    for name, value in parts.items():
        s.setValue(PARTS_KEYS[name], value)
    s.sync()
    chosen.update(parts)
    return chosen


G.reset_settings = reset_settings

# -- the reads, recorded -----------------------------------------------------------

DETAIL_READS: list = []
REF_READS: list = []


def _request(self, key, image_path, px, py, size, *args, **kwargs):
    if isinstance(key, tuple):
        if key[0] == "detail":
            DETAIL_READS.append([key[1], image_path, float(px), float(py),
                                 int(size)])
        elif key[0] == "ref":
            REF_READS.append([key[1], key[2], image_path, float(px),
                              float(py), int(size)])


_snippets.SnippetLoader.request = _request

# The image window: real, its reads held until a step lets one finish.
PENDING: list = []          # the overview reads started, oldest first


class _Pool:
    def start(self, runnable):
        PENDING.append(runnable)


class _PoolClass:
    pool = _Pool()

    @staticmethod
    def globalInstance():
        return _PoolClass.pool


IW.QThreadPool = _PoolClass
DISPLAY: dict = {}          # image path -> a version of its display settings


class _Display:
    @staticmethod
    def for_image(path):
        return DISPLAY.get(path, 0)


IW.display_settings = _Display
READ_FAILS: set = set()


def overview_size(width, height, max_side=IW.MAX_SIDE):
    """read_image_overview's picture size and factor."""
    factor = max(1.0, max(width, height) / float(max_side))
    return [max(1, int(round(width / factor))),
            max(1, int(round(height / factor))), factor]


def fake_overview(path, max_side=IW.MAX_SIDE):
    if path in READ_FAILS or path not in SIZE_OF:
        raise OSError("unreadable")
    out_w, out_h, factor = overview_size(*SIZE_OF[path], max_side)
    return np.zeros((out_h, out_w, 3), np.uint8), factor


IW.read_image_overview = fake_overview
W.ImageWindow = IW.ImageWindow
IMAGE_EVENTS: list = []
_fit = IW.OverviewView.fit


def _recorded_fit(self):
    IMAGE_EVENTS.append("fit")
    _fit(self)


def _recorded_ensure(self, *args):
    IMAGE_EVENTS.append("bring")
    QGraphicsView.ensureVisible(self, *args)


IW.OverviewView.fit = _recorded_fit
IW.OverviewView.ensureVisible = _recorded_ensure

# The description popup: a screen of a known size, and text measured by a
# rule the C++ test can follow (Qt's fonts it cannot): a line every 40
# characters of a paragraph, 15 px a line; the heading 17 px high.
LINE_CHARS, LINE_PX, HEADING_PX = 40, 15, 17


def fake_height(words: str) -> int:
    lines = 0
    for paragraph in words.split("\n"):
        lines += max(1, -(-len(paragraph) // LINE_CHARS))
    return lines * LINE_PX


class _Metrics:
    def boundingRect(self, rect, flags, words):
        return QRect(0, 0, DP.WRAP_PX, fake_height(words))


class _Screen:
    def __init__(self, rect):
        self.rect = rect

    def availableGeometry(self):
        return self.rect


class _App:
    screen = _Screen(QRect(0, 0, 1920, 1040))

    @staticmethod
    def screenAt(_point):
        return _App.screen

    @staticmethod
    def primaryScreen():
        return _App.screen

    @staticmethod
    def instance():
        return QApplication.instance()


DP.QApplication = _App


def fake_popup_metrics(popup):
    popup.text.fontMetrics = lambda: _Metrics()
    popup.heading.sizeHint = lambda: QSize(120, HEADING_PX)


# -- what is recorded --------------------------------------------------------------------

def pair(p):
    return None if p is None else [float(p[0]), float(p[1])]


def detail_state(w):
    d, v = w.detail, w.detail.view
    pix = v._pixmap
    return {
        "key": None if d._chip is None else d._chip.key,
        "info": d.info.text(),
        "description": [d.description.text(),
                        not d.description_box.isHidden()],
        "as_new": [not d.as_new_check.isHidden(),
                   d.as_new_check.isChecked()],
        "image_button": d.image_button.isEnabled(),
        "context": d.context_spin.value(),
        "measure": [d.measure_button.isChecked(), v._measuring,
                    [pair(p) for p in v._measure], v._measure_text,
                    pair(v._hover)],
        "measure_info": d.measure_info.text(),
        "message": v.message(),
        "picture": None if pix is None else [pix.width(), pix.height()],
        "box": None if v._box is None else [float(x) for x in v._box],
        "centre": pair(v._centre),
        "moved": v._moved,
        "frame": pair(d._picture_frame),
        "marks": [[float(c), float(r), t] for c, r, t in v._marks],
        "near": [n.label_id for n in d._near],
        "image": None if d._image is None else d._image.path,
        "shown": w.details_check.isChecked(),
    }


def reference_state(w):
    r = w.reference
    c = r.class_combo
    return {
        "choices": [[c.itemText(i), c.itemData(i)] for i in range(c.count())],
        "index": c.currentIndex(),
        "examples": [[e.image_path, float(e.pixel_x), float(e.pixel_y),
                      e.class_name, e.origin] for e in r._examples],
        "tips": [t.toolTip() for t in r._tiles],
        "count": r.count_label.text(),
        "columns": [r.columns, r.columns_spin.value()],
        "pictures": [i for i, t in enumerate(r._tiles) if t.has_picture()],
        "dirty": w._reference_dirty,
        "gen": w._ref_gen,
    }


def image_state(w):
    iw = w._image_window
    if iw is None:
        return None
    reader = iw._reader
    box = iw.box_rect()
    mark = iw.mark_pos()
    pm = iw._picture.pixmap()
    colour = iw._arms[0].pen().color()
    return {
        "visible": iw.isVisible(),
        "title": iw.windowTitle(),
        "info": iw.info.text(),
        "path": iw._path,
        "factor": float(iw._factor),
        "display": iw._display,
        "chip": None if iw._chip is None else iw._chip.key,
        "size": iw._size,
        "standing": iw._standing,
        "box": [box.x(), box.y(), box.width(), box.height(),
                iw._box.isVisible()],
        "mark": [float(mark[0]), float(mark[1]), iw._mark.isVisible(),
                 colour == IW.MOVED_MARK_COLOR],
        "picture": [pm.width(), pm.height()],
        "wanted": reader._wanted,
        "kept": [[p, d] for (p, d) in reader._kept.keys()],
    }


# -- a session -----------------------------------------------------------------------------

LEFT, RIGHT, MIDDLE = Qt.LeftButton, Qt.RightButton, Qt.MiddleButton
BUTTONS = {"left": LEFT, "right": RIGHT, "middle": MIDDLE}


class PartsSession(G.Session):
    """The grid's session with the side parts' steps mixed in and their
    state recorded."""

    def __init__(self, seed, kind="random", project=None, records=None,
                 options=None, mix=0.4, shown_first=False):
        self.shown_first = shown_first
        self.parts_last = {}
        self.detail_all = []        # every Details read asked for
        self.ref_all = []           # every reference read asked for
        self.mix = mix
        DETAIL_READS.clear()
        REF_READS.clear()
        IMAGE_EVENTS.clear()
        PENDING.clear()
        DISPLAY.clear()
        super().__init__(seed, kind, project, records, options)
        fake_popup_metrics(self.w._description)
        self.view_size(self.rng.choice([(300, 240), (200, 400), (521, 263)]))

    def open(self, records):
        if self.shown_first:
            # Shown with no file open: the strip holds the project's
            # labels and none of their pictures, and nothing is asked for.
            self.shown_first = False
            w = self.w
            self.do({"op": "shown"}, lambda: w.showEvent(QShowEvent()))
        super().open(records)

    def view_size(self, size):
        """The picture's widget resized; the size it took (it is held to
        its least size) is the step's."""
        view = self.w.detail.view
        step = {"op": "view_size"}

        def act():
            view.resize(*size)
            step["w"], step["h"] = view.width(), view.height()
        self.do(step, act)

    def record(self, step):
        w = self.w
        if step["op"] == "classes" and "project" not in step:
            # The strip gathers the project's labels from the first step.
            step["project"] = project_out(self.host.project)
        now = {"grid_detail": w.detail_key(), "detail": detail_state(w),
               "reference": reference_state(w), "image": image_state(w),
               "pending": [r._path for r in PENDING]}
        out = {}
        for part, value in now.items():
            last = self.parts_last.get(part, "unset")
            if isinstance(value, dict) and isinstance(last, dict):
                delta = {k: v for k, v in value.items() if last.get(k) != v}
                if delta:
                    out[part] = delta
            elif last != value:
                out[part] = value
        self.parts_last = now
        if DETAIL_READS:
            out["detail_reads"] = list(DETAIL_READS)
            self.detail_all += DETAIL_READS
        if REF_READS:
            out["ref_reads"] = list(REF_READS)
            self.ref_all += REF_READS
        if IMAGE_EVENTS:
            out["image_events"] = list(IMAGE_EVENTS)
        DETAIL_READS.clear()
        REF_READS.clear()
        IMAGE_EVENTS.clear()
        G.EVENTS.clear()
        step["state"] = out
        self.steps.append(step)

    def random_step(self):
        if self.rng.random() < self.mix:
            self.parts_step()
        else:
            super().random_step()

    # -- the side parts' steps ---------------------------------------------------------------

    def parts_step(self, roll=None):
        rng, w = self.rng, self.w
        roll = rng.random() if roll is None else roll
        if roll < 0.20:
            self.detail_pixels()
        elif roll < 0.25:
            self.context(rng.choice([1, 2, 3, 4, 5, 8, 9]))
        elif roll < 0.31:
            self.do({"op": "measure_toggle"}, w.detail.measure_button.toggle)
        elif roll < 0.45:
            self.press()
        elif roll < 0.50:
            self.move()
        elif roll < 0.52:
            self.view_size((rng.randint(60, 700), rng.randint(40, 600)))
        elif roll < 0.56:
            self.as_new_tick()
        elif roll < 0.58:
            on = not w.details_check.isChecked()
            self.do({"op": "details", "on": on},
                    lambda: w.details_check.setChecked(on))
        elif roll < 0.63:
            self.ref_class()
        elif roll < 0.66:
            value = rng.choice([0, 1, 2, 3, 5, 6, 7])
            self.do({"op": "ref_columns", "value": value},
                    lambda: w.reference.columns_spin.setValue(value))
        elif roll < 0.73:
            self.ref_pixels()
        elif roll < 0.78:
            self.hover()
            self.do({"op": "show_on_image"}, w.show_on_image)
        elif roll < 0.86:
            self.overview()
        elif roll < 0.88:
            self.display()
        elif roll < 0.90:
            self.image_close()
        elif roll < 0.94:
            self.description()
        elif roll < 0.96:
            self.do({"op": "shown"}, lambda: w.showEvent(QShowEvent()))
        else:
            self.hover()

    def hover(self, key=None):
        w = self.w
        shown = w.shown_keys()
        if key is None:
            if not shown:
                return
            key = self.rng.choice(shown)

        def act():
            w._hover_key = key
            w._on_hover_rest()
        self.do({"op": "hover", "key": key}, act)

    def context(self, value):
        spin = self.w.detail.context_spin
        self.do({"op": "context", "value": value}, lambda: spin.setValue(value))

    def detail_pixels(self, late=None, fail=None):
        rng, w = self.rng, self.w
        if not self.detail_all:
            return
        late = rng.random() < 0.25 if late is None else late
        read = rng.choice(self.detail_all) if late else self.detail_all[-1]
        key, path, _x, _y, size = read
        fail = rng.random() < 0.1 if fail is None else fail
        if fail or path not in SIZE_OF:
            shape = None
            arr = None
        else:
            width, height = SIZE_OF[path]
            shape = [min(size, width), min(size, height)]
            arr = np.zeros((shape[1], shape[0], 3), np.uint8)
        self.do({"op": "detail_pixels", "key": key, "size": shape},
                lambda: w._on_pixels(("detail", key), arr))

    def _position(self):
        """A widget position: mostly on the picture, at a pixel of it or
        just past its edge; else anywhere in the widget or beyond."""
        rng, v = self.rng, self.w.detail.view
        geometry = v._geometry()
        if geometry is not None and rng.random() < 0.85:
            off_x, off_y, scale = geometry
            col = rng.uniform(-2, v._pixmap.width() + 2)
            row = rng.uniform(-2, v._pixmap.height() + 2)
            if rng.random() < 0.15:
                col, row = float(int(col)), float(int(row))
            return (round(off_x + col * scale, 2),
                    round(off_y + row * scale, 2))
        return (round(rng.uniform(-5, v.width() + 5), 2),
                round(rng.uniform(-5, v.height() + 5), 2))

    def press(self, button=None):
        rng, v = self.rng, self.w.detail.view
        if button is None:
            roll = rng.random()
            button = "left" if roll < 0.8 else ("right" if roll < 0.95
                                                 else "middle")
        x, y = self._position()
        b = BUTTONS[button]
        event = QMouseEvent(QEvent.MouseButtonPress, QPointF(x, y), b, b,
                            Qt.NoModifier)
        # The widget's size as it is now: the layout sizes it too (Details
        # hidden and shown again), not only view_size.
        self.do({"op": "press", "x": x, "y": y, "button": button,
                 "w": v.width(), "h": v.height()},
                lambda: v.mousePressEvent(event))

    def move(self):
        v = self.w.detail.view
        x, y = self._position()
        event = QMouseEvent(QEvent.MouseMove, QPointF(x, y), Qt.NoButton,
                            Qt.NoButton, Qt.NoModifier)
        self.do({"op": "move", "x": x, "y": y,
                 "w": v.width(), "h": v.height()},
                lambda: v.mouseMoveEvent(event))

    def as_new_tick(self):
        check = self.w.detail.as_new_check
        if check.isHidden():
            return
        on = not check.isChecked()
        self.do({"op": "as_new_tick", "on": on}, lambda: check.setChecked(on))

    def ref_class(self, index=None):
        combo = self.w.reference.class_combo
        if combo.count() == 0:
            return
        if index is None:
            index = self.rng.randrange(combo.count())
        self.do({"op": "ref_class", "index": index},
                lambda: combo.setCurrentIndex(index))

    def ref_pixels(self):
        rng, w = self.rng, self.w
        if not self.ref_all:
            return
        current = [r for r in self.ref_all if r[0] == w._ref_gen]
        pool = current if current and rng.random() < 0.85 else self.ref_all
        gen, index = rng.choice(pool)[:2]
        ok = rng.random() > 0.1
        arr = np.zeros((4, 4, 3), np.uint8) if ok else None
        self.do({"op": "ref_pixels", "gen": gen, "index": index, "ok": ok},
                lambda: w._on_pixels(("ref", gen, index), arr))

    def overview(self, index=None, fail=None):
        rng = self.rng
        if not PENDING:
            return
        if index is None:
            index = rng.randrange(len(PENDING)) if rng.random() < 0.4 else 0
        runnable = PENDING[index]
        path = runnable._path
        fail = rng.random() < 0.1 if fail is None else fail
        result = (None if fail or path not in SIZE_OF
                  else overview_size(*SIZE_OF[path]))

        def act():
            PENDING.remove(runnable)
            if fail:
                READ_FAILS.add(path)
            try:
                runnable.run()
            finally:
                READ_FAILS.discard(path)
        self.do({"op": "overview", "index": index, "path": path,
                 "result": result}, act)

    def display(self, path=None):
        if path is None:
            paths = sorted(SIZE_OF)
            if not paths:
                return
            path = self.rng.choice(paths)
        DISPLAY[path] = DISPLAY.get(path, 0) + 1
        self.do({"op": "display", "path": path, "version": DISPLAY[path]},
                lambda: None)

    def image_close(self):
        iw = self.w._image_window
        if iw is None:
            return
        self.do({"op": "image_close"}, iw.close)

    def description(self, key=None):
        rng, w = self.rng, self.w
        shown = w.shown_keys()
        if key is None:
            if not shown:
                return
            told = [k for k in shown if w._by_key[k].description]
            key = (rng.choice(told) if told and rng.random() < 0.85
                   else rng.choice(shown))
        height = rng.choice([150, 300, 700, 1040])
        _App.screen = _Screen(QRect(0, 0, 1280, height))
        popup = w._description
        step = {"op": "description", "key": key, "screen_h": height}

        def act():
            w._hover_key = key
            w._on_description_rest()
        self.host.step = step
        act()
        step["popup"] = ([popup.key, popup.heading.text(),
                          not popup.heading.isHidden(), popup.text.text()]
                         if popup.isVisible() else None)
        popup.hide()
        self.record(step)

    def finish(self):
        iw = self.w._image_window
        if iw is not None:
            iw.close()
            iw.deleteLater()
        out = super().finish()
        PENDING.clear()
        return out


# -- the sessions --------------------------------------------------------------------------

def random_session(seed):
    s = PartsSession(seed)
    for _ in range(s.rng.choice([50, 80, 110])):
        s.random_step()
    return s.finish()


def measure_session(seed):
    """Measure on a chip with ground under it, and on one without: two
    points, the moving end, a third press starting again, a right-click,
    a chip change while measuring, the Context box and a late picture."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=3)
    images = list(project.images.values())
    for image, (coeffs, epsg) in zip(images, [GEO[0], GEO[2], GEO[4]]):
        image.affine_coeffs = list(coeffs)
        image.crs_epsg = epsg
    images[1].affine_coeffs = None if seed % 2 else images[1].affine_coeffs
    records = G.make_records(rng, project, 20, noted=0.2, near=0.5)
    s = PartsSession(seed, "measure", project, records,
                     options={"per_page": 12, "parts": {"context": 4}},
                     mix=0.8)
    w = s.w
    for key in w.shown_keys()[:4]:
        s.hover(key)
        s.detail_pixels(late=False, fail=False)
        s.random_key("R")
        for _ in range(3):
            s.press("left")
            s.move()
        s.press("left")
        s.press("right")
        s.press("left")
        s.press("middle")
        s.press("left")
        s.context(rng.choice([2, 3, 8]))
        s.press("left")
        s.detail_pixels(late=False, fail=False)
        s.press("left")
        s.press("left")
        s.random_key("R")
        s.press("left")
    for _ in range(80):
        roll = rng.random()
        if roll < 0.5:
            s.parts_step(rng.choice([0.1, 0.3, 0.4, 0.42, 0.47, 0.51,
                                     0.97]))
        else:
            s.random_step()
    return s.finish()


def reference_session(seed):
    """A class with more labels than the strip shows, verdicts given and
    taken back, the class box, the columns, pictures arriving for the
    strip (some for an older set), Details off and on, the chip size."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=4, n_images=2)
    image = list(project.images.values())[0]
    many = project.classes[0]
    for i in range(75):
        G.add_label(project, image, many, 10 + (i * 37) % 900,
                    10 + (i * 53) % 700)
    for name in project.classes[1:3]:
        for i in range(4):
            G.add_label(project, image, name, 50 + 30 * i, 600 - 20 * i)
    records = G.make_records(rng, project, 30, noted=0.3, near=0.2)
    s = PartsSession(seed, "reference", project, records,
                     options={"per_page": 10,
                              "parts": {"ref_columns": rng.choice([1, 3])}},
                     mix=0.6)
    w = s.w
    for _ in range(4):
        s.ref_class()
        s.ref_pixels()
    for key in w.shown_keys()[:6]:
        G.click(s, key)
        s.ref_pixels()
        s.ref_class()
    s.random_key("1")
    s.random_key("0")
    s.random_key("Delete")
    s.do({"op": "chip_px", "value": 64}, lambda: w.chip_spin.setValue(64))
    s.ref_pixels()
    s.do({"op": "details", "on": False},
         lambda: w.details_check.setChecked(False))
    for key in w.shown_keys()[6:9]:
        G.click(s, key)
    s.do({"op": "details", "on": True},
         lambda: w.details_check.setChecked(True))
    s.ref_pixels()
    s.do({"op": "shown"}, lambda: w.showEvent(QShowEvent()))
    for _ in range(60):
        roll = rng.random()
        if roll < 0.45:
            s.parts_step(rng.choice([0.6, 0.61, 0.64, 0.68, 0.7, 0.72,
                                     0.97]))
        else:
            s.random_step()
    return s.finish()


def image_session(seed):
    """Show on image across six images (more than the reader keeps): the
    reads finishing in and out of order, one failing, the cache serving
    a return, the display settings changing, the window closed and shown
    again, a verdict and a chip size change while it is up."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=6)
    records = G.make_records(rng, project, 36, noted=0.1, near=0.1)
    s = PartsSession(seed, "image", project, records,
                     options={"per_page": 36}, mix=0.6)
    w = s.w
    by_image = {}
    for key in w.shown_keys():
        by_image.setdefault(w._by_key[key].image_path, []).append(key)
    firsts = [keys[0] for keys in by_image.values()]
    for i, key in enumerate(firsts):
        s.hover(key)
        s.do({"op": "show_on_image"}, w.show_on_image)
        if i % 2 == 0:
            s.overview(index=len(PENDING) - 1, fail=(i == 2))
    while PENDING:
        s.overview(index=rng.randrange(len(PENDING)), fail=False)
    for key in reversed(firsts):
        s.hover(key)
        s.random_key("M")
        s.overview(fail=False)
    s.display(w._by_key[firsts[-1]].image_path)
    s.hover(firsts[-1])
    s.random_key("M")
    s.overview(fail=False)
    G.click(s, firsts[-1])
    s.random_key("2")
    s.do({"op": "chip_px", "value": 128}, lambda: w.chip_spin.setValue(128))
    s.recentre(firsts[-1], 5.5, -3.25)
    s.image_close()
    s.random_key("M")
    s.random_key("Z", ctrl=True)
    for _ in range(50):
        roll = rng.random()
        if roll < 0.5:
            s.parts_step(rng.choice([0.75, 0.8, 0.84, 0.87, 0.89, 0.97]))
        else:
            s.random_step()
    return s.finish()


def description_session(seed):
    """Chips with descriptions of every kind, the popup on each at
    several screen heights."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=2)
    records = G.make_records(rng, project, 24, noted=0.2, near=0.2)
    for i, record in enumerate(records):
        record["description"] = G.WORDS[i % len(G.WORDS)]
    s = PartsSession(seed, "description", project, records,
                     options={"per_page": 24}, mix=0.5)
    for key in s.w.shown_keys():
        s.description(key)
        s.hover(key)
    for _ in range(30):
        s.random_step()
    return s.finish()


def press_at(s, col, row, button="left"):
    """A press exactly on a picture pixel's corner (col, row)."""
    v = s.w.detail.view
    off_x, off_y, scale = v._geometry()
    x, y = off_x + col * scale, off_y + row * scale
    b = BUTTONS[button]
    event = QMouseEvent(QEvent.MouseButtonPress, QPointF(x, y), b, b,
                        Qt.NoModifier)
    s.do({"op": "press", "x": x, "y": y, "button": button,
          "w": v.width(), "h": v.height()},
         lambda: v.mousePressEvent(event))


def page_to(s, key):
    """Pages turned until the chip is on the one shown."""
    w = s.w
    for _ in range(20):
        if key in w.shown_keys():
            return
        delta = 1 if w.listed_keys().index(key) > w.listed_keys().index(
            w.shown_keys()[0]) else -1
        s.do({"op": "page", "delta": delta}, lambda: w._step_page(delta))
    raise AssertionError("the chip never came on a page")


def verdict_digit(w, name):
    """The digit key that makes ``name`` the active class."""
    index = w._classes.index(name)
    assert index < 9
    return str(index + 1)


def rounding_step(x):
    """A step that moves ``x`` across a rounding boundary but not a whole
    pixel's (``int(round())`` changes, ``int()`` does not), or across a
    whole pixel but not a rounding boundary - whichever a small step
    reaches."""
    for k in range(1, 20):
        dx = k * 0.05
        new = x + dx
        if (int(round(new)) != int(round(x))) != (int(new) != int(x)):
            return dx
    raise AssertionError("no step")


def edge_session(seed):
    """What the random sessions reach too seldom: a chip with more labels
    near it than Details lists; a press exactly on the picture's corner;
    the picture read again and failing under a Measure line; the chip in
    hand re-centred onto its own centre (read again all the same); its
    move taken back while another page is up; a strip example moved within
    and across its rounding, then read again where it is; Show on image
    hopping back before a read is done; the window shown before any file
    is open."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=2)
    image = list(project.images.values())[0]
    for k in range(7):
        G.add_label(project, image, project.classes[k % 3],
                    300 + 0.7 * k, 300 - 0.4 * k)
    records = G.make_records(rng, project, 17, noted=0.0, near=0.0)
    records.insert(rng.randrange(len(records)),
                   {"image": Path(image.path).name, "x": 300.5, "y": 300.5,
                    "class": project.classes[0], "score": 0.99})
    s = PartsSession(seed, "edge", project, records,
                     options={"per_page": 6, "labelled_px": 20,
                              "show_labelled": True,
                              "parts": {"context": 3}},
                     mix=0.5, shown_first=True)
    w = s.w

    # Seven labels round one chip: Details names four, "and 3 more".
    clump = next(c.key for c in w._chips if len(c.near) >= 5)
    page_to(s, clump)
    s.hover(clump)
    s.detail_pixels(late=False, fail=False)
    assert "more" in w.detail.info.text()
    s.random_key("0")
    G.click(s, clump)
    s.as_new_tick()

    # Measure from the picture's very corner; then the picture is read
    # again (the Context box) and that read fails: the line goes too.
    a = next(k for k in w.shown_keys() if k != clump)
    s.hover(a)
    s.detail_pixels(late=False, fail=False)
    s.random_key("R")
    press_at(s, 0, 0)
    assert len(w.detail.view._measure) == 1
    press_at(s, 7, 5)
    assert len(w.detail.view._measure) == 2
    s.context(5)
    s.detail_pixels(late=False, fail=True)
    assert not w.detail.view._measure
    s.random_key("R")

    # The chip in hand put back onto its own centre: read again.
    before = (w._by_key[a].pixel_x, w._by_key[a].pixel_y)
    s.recentre(a, 0.0, 0.0)
    assert (w._by_key[a].pixel_x, w._by_key[a].pixel_y) == before
    assert "detail_reads" in s.steps[-1]["state"]
    s.detail_pixels(late=False, fail=False)

    # Its move taken back while the next page is up: read again there.
    s.recentre(a, 3.5, -2.25)
    s.detail_pixels(late=False, fail=False)
    s.do({"op": "page", "delta": 1}, lambda: w._step_page(1))
    assert w.detail_key() == a and a not in w.shown_keys()
    s.random_key("Z", ctrl=True)
    assert "detail_reads" in s.steps[-1]["state"]
    s.do({"op": "page", "delta": -1}, lambda: w._step_page(-1))

    # A strip example moved a fraction of a pixel: a new set of tiles
    # only when its rounded place changed.
    shown = [k for k in w.shown_keys() if k not in (clump, a)]
    c, d = shown[0], shown[1]
    s.hover(c)
    chosen = w.reference.chosen()
    if chosen is None or chosen == "ignore":
        chosen = w._classes[0]
    s.random_key(verdict_digit(w, chosen))
    G.click(s, c)
    s.ref_class(w.reference.class_combo.findData(chosen))
    other = next(name for name in w._classes if name != chosen)
    for i in range(4):
        dx = rounding_step(w._by_key[c].pixel_x)
        s.recentre(c, dx, 0.0)
        # Another verdict elsewhere, not of the class shown: the strip
        # gathers, and only the moved example can make its set new.
        s.random_key("0" if i % 2 == 0 else verdict_digit(w, other))
        G.click(s, d)
        assert not w._reference_dirty

    # Moved within its rounding, then the chip size changed: the set is
    # the same and keeps its tiles, but they are read where the examples
    # are now.
    x = w._by_key[c].pixel_x
    dx = next(sign * k * 0.05 for k in range(1, 10) for sign in (1, -1)
              if int(round(x + sign * k * 0.05)) == int(round(x)))
    s.recentre(c, dx, 0.0)
    size = next(v for v in (32, 64, 128) if v != w.chip_spin.value())
    s.do({"op": "chip_px", "value": size}, lambda: w.chip_spin.setValue(size))
    assert any(r[3] == w._by_key[c].pixel_x
               for r in s.steps[-1]["state"]["ref_reads"])

    # Show on image, hopping: image A up; a chip on B asked for; back to a
    # chip on A before B's read is done. B's picture, arriving, is not
    # put under A's chip.
    paths = sorted({w._by_key[k].image_path for k in w.listed_keys()})
    assert len(paths) == 2
    ka, kb = (next(k for k in w.listed_keys()
                   if w._by_key[k].image_path == p) for p in paths)
    for key in (ka, kb, ka):
        page_to(s, key)
        s.hover(key)
        s.do({"op": "show_on_image"}, w.show_on_image)
        if key == ka and w._image_window._path is None:
            while PENDING:
                s.overview(index=0, fail=False)
    assert PENDING and w._image_window._path == paths[0]
    s.overview(index=len(PENDING) - 1, fail=False)
    assert w._image_window._path == paths[0]

    # Suggestions taken for the whole page at once: the strip gathers the
    # verdicts they give.
    s.suggest(every=True, sure=True)
    s.do({"op": "accept_page", "floor": 0.5},
         lambda: (w.accept_spin.setValue(0.5), w.accept_page()))

    # Details hidden while a class is added, and again while another file
    # opens: the strip gathers nothing then, but owes a gathering.
    for change in ("class", "file"):
        s.do({"op": "details", "on": False},
             lambda: w.details_check.setChecked(False))
        assert not w._reference_dirty
        if change == "class":
            s.add_class("a new kind")
        else:
            s.open(G.make_records(rng, s.host.project, 8, noted=0.2,
                                  near=0.2))
        assert w._reference_dirty
        s.do({"op": "details", "on": True},
             lambda: w.details_check.setChecked(True))
    for _ in range(40):
        s.random_step()
    return s.finish()


def order_session(seed):
    """A class with more examples than a sort can keep in order by luck:
    verdicts given in no order, then the project's labels and earlier
    rounds' notes, many alike in rank and age - the strip keeps them in
    the order they were gathered (a stable sort)."""
    rng = random.Random(seed)
    project = make_project(rng, n_classes=3, n_images=2)
    many = project.classes[0]
    images = list(project.images.values())
    for i in range(45):
        image = images[i % 2]
        G.add_label(project, image, many, 20 + (i * 41) % 600,
                    20 + (i * 67) % 400)
    records = []
    for i in range(60):
        image = images[rng.randrange(2)]
        record = {"image": Path(image.path).name,
                  "x": round(rng.uniform(0, image.original_width - 1), 1),
                  "y": round(rng.uniform(0, image.original_height - 1), 1),
                  "class": rng.choice(project.classes),
                  "score": round(rng.random(), 3)}
        if i % 3 == 0:
            record["review"] = {"became": "ignore", "by": "Ann",
                                "at": "2026-11-01T09:00:00Z"}
        records.append(record)
    s = PartsSession(seed, "order", project, records,
                     options={"per_page": 700, "show_reviewed": True,
                              "parts": {}},
                     mix=0.0)
    w = s.w
    plain = [k for k in w.shown_keys() if not w._by_key[k].reviewed_before()]
    rng.shuffle(plain)
    s.random_key(verdict_digit(w, many))
    for key in plain[:24]:
        G.click(s, key)
    s.random_key("0")
    for key in plain[24:42]:
        G.click(s, key)
    for name in (many, "ignore"):
        index = w.reference.class_combo.findData(name)
        assert index >= 0
        s.ref_class(index)
        assert len(w.reference.examples()) > 32
    for _ in range(20):
        s.random_step()
    return s.finish()


# -- the pure rules --------------------------------------------------------------------------

def pure_cases(rng):
    cases = {}
    view = D.ContextView()
    view.setMinimumSize(1, 1)       # any size: the rule, not the layout's floor
    picture_points, marks = [], []
    for _ in range(3000):
        pw, ph = rng.randint(1, 400), rng.randint(1, 400)
        view._pixmap = QPixmap(pw, ph)
        view.resize(rng.randint(1, 700), rng.randint(1, 700))
        ww, wh = view.width(), view.height()
        off_x, off_y, scale = view._geometry()
        if rng.random() < 0.7:
            x = off_x + rng.uniform(-3, pw + 3) * scale
            y = off_y + rng.uniform(-3, ph + 3) * scale
        else:
            x, y = rng.uniform(-10, ww + 10), rng.uniform(-10, wh + 10)
        if rng.random() < 0.2:
            x, y = float(round(x)), float(round(y))
        point = view.picture_point(QPointF(x, y))
        picture_points.append([pw, ph, ww, wh, x, y,
                               [off_x, off_y, scale], pair(point)])
        col = rng.choice([rng.uniform(-30, pw + 30), -0.5, pw - 0.5,
                          float(pw), rng.uniform(0, pw)])
        row = rng.choice([rng.uniform(-30, ph + 30), -0.5, ph - 0.5,
                          float(ph), rng.uniform(0, ph)])
        target = QRectF(off_x, off_y, pw * scale, ph * scale)
        shown = target.contains(QPointF(off_x + (col + 0.5) * scale,
                                        off_y + (row + 0.5) * scale))
        marks.append([pw, ph, ww, wh, col, row, shown])
    # Exactly on the picture's edges: its first column and row are on it,
    # the column and row past its last are not.
    for _ in range(300):
        pw, ph = rng.randint(1, 400), rng.randint(1, 400)
        view._pixmap = QPixmap(pw, ph)
        view.resize(rng.randint(1, 700), rng.randint(1, 700))
        ww, wh = view.width(), view.height()
        off_x, off_y, scale = view._geometry()
        col = rng.choice([0, 0, pw, rng.randint(0, pw)])
        row = rng.choice([0, 0, ph, rng.randint(0, ph)])
        x, y = off_x + col * scale, off_y + row * scale
        point = view.picture_point(QPointF(x, y))
        picture_points.append([pw, ph, ww, wh, x, y,
                               [off_x, off_y, scale], pair(point)])
    # A widget of no width or no height: no room for the picture, so no
    # geometry (3.0.0: the scale was 0, and a press on it divided by it),
    # no point on it to press, and no mark drawn.
    view.setMinimumSize(0, 0)
    for _ in range(60):
        pw, ph = rng.randint(1, 400), rng.randint(1, 400)
        view._pixmap = QPixmap(pw, ph)
        size = [rng.randint(0, 700), rng.randint(0, 700)]
        size[rng.randint(0, 1)] = 0
        view.resize(*size)
        ww, wh = view.width(), view.height()
        assert view._geometry() is None
        col, row = rng.uniform(0, pw), rng.uniform(0, ph)
        marks.append([pw, ph, ww, wh, col, row, False])
        x, y = rng.uniform(-10, ww + 10), rng.uniform(-10, wh + 10)
        point = view.picture_point(QPointF(x, y))
        picture_points.append([pw, ph, ww, wh, x, y, None, pair(point)])
    view._pixmap = None
    view.resize(0, 0)
    cases["picture_point"] = picture_points
    cases["marks"] = marks
    # No picture: no point, no geometry.
    cases["no_picture"] = view.picture_point(QPointF(5, 5)) is None

    panel = R.ReferencePanel()
    tiles = []
    for _ in range(400):
        vw = rng.choice([0, 0, rng.randint(1, 30), rng.randint(30, 900)])
        pw = rng.choice([0, rng.randint(1, 900)])
        columns = rng.randint(1, R.MAX_COLUMNS)
        panel.columns = columns
        panel.scroll.viewport = (lambda vw=vw: SimpleNamespace(
            width=lambda: vw))
        panel.width = (lambda pw=pw: pw)
        tiles.append([vw, pw, columns, panel.tile_px()])
    cases["tile_px"] = tiles

    popup = DP.DescriptionPopup()
    fake_popup_metrics(popup)
    words = (["word"] * 3 + ["a much longer word"] + ["Ögat"]
             + ["\N{EM SPACE}"])
    fits = []
    for _ in range(500):
        n = rng.choice([0, 1, 5, 30, 120, 400])
        text = " ".join(rng.choice(words) for _ in range(n))
        if rng.random() < 0.4:
            text = text.replace(" ", "\n", rng.randint(0, 6))
        if rng.random() < 0.15:
            text += "   " + "\n"
        screen_h = rng.choice([60, 100, 150, 300, 700, 1040])
        heading = rng.choice(["", "img0  (1.0, 2.0)\nmodel: rock 0.90"])
        _App.screen = _Screen(QRect(0, 0, 1280, screen_h))
        popup.heading.setText(heading)
        popup.heading.setVisible(bool(heading))
        fits.append([text, screen_h, bool(heading),
                     popup._fitted(text, QPoint(0, 0))])
    # A screen as high as makes the room exactly the text's height, or a
    # pixel either side of it (whole when it fits to the pixel), or
    # exactly some lines fewer (cut where the cut fits to the pixel).
    for _ in range(400):
        n = rng.choice([1, 5, 30, 120])
        text = " ".join(rng.choice(words) for _ in range(n))
        if rng.random() < 0.4:
            text = text.replace(" ", "\n", rng.randint(0, 6))
        heading = rng.choice(["", "img0  (1.0, 2.0)\nmodel: rock 0.90"])
        taken = 6 + 6 + 4 + (HEADING_PX if heading else 0)
        height = fake_height(text)
        lines = height // LINE_PX
        room = rng.choice([height, height, height - 1, height + 1, None])
        if room is None:
            if lines < 2:
                continue
            room = LINE_PX * rng.randint(1, lines - 1)
        want = room + taken
        screen_h = next((h for h in range(int(want / 0.6) - 3,
                                          int(want / 0.6) + 4)
                         if int(h * DP.SCREEN_SHARE) == want), None)
        if screen_h is None:
            continue
        _App.screen = _Screen(QRect(0, 0, 1280, screen_h))
        popup.heading.setText(heading)
        popup.heading.setVisible(bool(heading))
        fits.append([text, screen_h, bool(heading),
                     popup._fitted(text, QPoint(0, 0))])
    cases["fit"] = fits
    places = []
    for _ in range(600):
        ax, ay = rng.choice([0, -1920, 100]), rng.choice([0, 40, -1080])
        aw, ah = rng.choice([(1920, 1040), (800, 600), (300, 200)])
        where = QPoint(ax + rng.randint(-50, aw + 50),
                       ay + rng.randint(-50, ah + 50))
        size = QSize(rng.randint(10, 900), rng.randint(10, 900))
        _App.screen = _Screen(QRect(ax, ay, aw, ah))
        at = DP.DescriptionPopup._place(where, size)
        places.append([where.x(), where.y(), size.width(), size.height(),
                       ax, ay, aw, ah, at.x(), at.y()])
    # The popup's far edge on the screen's last pixel, or one past it.
    for _ in range(300):
        ax, ay = rng.choice([0, -1920, 100]), rng.choice([0, 40, -1080])
        aw, ah = rng.choice([(1920, 1040), (800, 600), (300, 200)])
        size = QSize(rng.randint(10, 280), rng.randint(10, 180))
        x = ax + aw - size.width() - DP.OFFSET_PX + rng.choice([-1, 0, 1])
        y = ay + ah - size.height() - DP.OFFSET_PX + rng.choice([-1, 0, 1])
        if rng.random() < 0.5:
            y = ay + rng.randint(0, ah // 3)
        elif rng.random() < 0.5:
            x = ax + rng.randint(0, aw // 3)
        where = QPoint(x, y)
        _App.screen = _Screen(QRect(ax, ay, aw, ah))
        at = DP.DescriptionPopup._place(where, size)
        places.append([where.x(), where.y(), size.width(), size.height(),
                       ax, ay, aw, ah, at.x(), at.y()])
    cases["place"] = places
    popup.deleteLater()

    frames = []
    fake = SimpleNamespace(chip_spin=SimpleNamespace(value=lambda: 224))
    for _ in range(600):
        width = rng.choice([0, 0, rng.randint(1, 3000)])
        height = rng.choice([0, rng.randint(1, 3000)]) if width else 0
        x = rng.choice([rng.uniform(-20, 3020), 2.5, 3.5, -0.5,
                        float(rng.randint(0, 100))])
        y = rng.choice([rng.uniform(-20, 3020), 2.5, 7.5,
                        float(rng.randint(0, 100))])
        size = rng.choice([1, 2, 3, 63, 64, 224, 672, 1793])
        chip = SimpleNamespace(pixel_x=x, pixel_y=y, image_width=width,
                               image_height=height)
        frames.append([x, y, width, height, size,
                       list(W.ModelReviewWindow._frame_of(fake, chip, size))])
    cases["frame_of"] = frames

    window = IW.ImageWindow()
    places = []
    for _ in range(300):
        width = rng.choice([0, rng.randint(1, 6000)])
        height = rng.choice([0, rng.randint(1, 6000)])
        source = (width or rng.randint(1, 6000), height or rng.randint(1, 6000))
        out_w, out_h, factor = overview_size(*source)
        window.install_overview("C:/x.tif",
                                np.zeros((out_h, out_w, 3), np.uint8), factor)
        chip = SimpleNamespace(
            image_path="C:/x.tif", pixel_x=rng.uniform(0, source[0]),
            pixel_y=rng.uniform(0, source[1]), image_width=width,
            image_height=height, predicted="rock", score=0.5,
            moved=lambda: False)
        window._chip = chip
        window._size = rng.choice([32, 224, 1000, 7000])
        window._standing = ""
        window._place(bring=False)
        box = window.box_rect()
        places.append([width, height, out_w, out_h, factor, chip.pixel_x,
                       chip.pixel_y, window._size,
                       [box.x(), box.y(), box.width(), box.height()],
                       list(window.mark_pos())])
    cases["image_place"] = places
    window.deleteLater()
    cases["info"] = info_cases(rng)
    return cases


def info_cases(rng):
    """Details' words for chips made here, every field the words read
    set some way - among them an earlier note naming its source file
    (since 3.0.0 a note moved in from an old project's memory keeps it),
    and words with <, > and & in them wherever a file or a person gives
    words (3.0.0: the image's name, the classes and the user's name went
    into the rich text unescaped)."""
    from app.model_review.labelled import Near
    from app.model_review.ledger import IGNORE, Verdict
    from app.model_review.source import Chip
    panel = D.DetailPanel()
    out = []
    for i in range(400):
        x, y = round(rng.uniform(0, 900), 2), round(rng.uniform(0, 700), 2)
        moved = rng.random() < 0.3
        chip = Chip(
            key=i, image_path=f"C:/review/img{i % 3}.tif",
            image_name=rng.choice(["img0.tif", "b<1>&.tif", "Ögat.tif"]),
            group=rng.choice(["", "north"]), pixel_x=x, pixel_y=y,
            predicted=rng.choice(["rock", "wake", "Ögat", "a<b>&c"]),
            score=rng.choice([0.5, 0.987, round(rng.random(), 3)]),
            rescaled=rng.random() < 0.2,
            verdict=rng.choice([None, None, "rock", "wake", IGNORE]),
            as_new=rng.random() < 0.3,
            source_x=x + (rng.uniform(-9, 9) if moved else 0.0),
            source_y=y + (rng.uniform(-9, 9) if moved else 0.0),
            description=rng.choice(["", "", "two\nlines", "a <b> & c",
                                    "x\r\ny\u2028z"]))
        chip.anchor_x, chip.anchor_y = chip.source_x, chip.source_y
        if rng.random() < 0.5:
            chip.earlier = Verdict(
                image=chip.image_name, pixel_x=chip.source_x,
                pixel_y=chip.source_y, predicted=chip.predicted,
                score=float(chip.score),
                became=rng.choice(["rock", "wake", IGNORE, "<i>x</i>"]),
                source=rng.choice(["", "round1.json", "r (2).json",
                                   "r<&>.json"]),
                label_id=rng.choice([None, 7]),
                by=rng.choice(["", "Ann", "<Ann & Bob>"]),
                at=rng.choice(["", "2026-11-01T09:00:00Z", "2026", "Ö" * 12]),
                group=chip.group)
            chip.label_gone = rng.random() < 0.2
        n_near = rng.choice([0, 0, 1, 3, 4, 5, 9])
        chip.near = [Near(label_id=100 + k,
                          class_name=rng.choice(["rock", "wake", "r<o>&ck"]),
                          pixel_x=x + rng.uniform(-8, 8),
                          pixel_y=y + rng.uniform(-8, 8),
                          distance=rng.uniform(0, 12)) for k in range(n_near)]
        panel.show_chip(chip, None, None, image=None, near=chip.near)
        out.append({
            "chip": {"key": i, "image_path": chip.image_path,
                     "image_name": chip.image_name, "group": chip.group,
                     "x": x, "y": y, "predicted": chip.predicted,
                     "score": float(chip.score), "rescaled": chip.rescaled,
                     "verdict": chip.verdict, "as_new": chip.as_new,
                     "source": [chip.source_x, chip.source_y],
                     "description": chip.description,
                     "earlier": G.verdict_out(chip.earlier),
                     "label_gone": chip.label_gone,
                     "near": [G.near_out(n) for n in chip.near]},
            "info": panel.info.text(),
            "description": [panel.description.text(),
                            not panel.description_box.isHidden()],
            "as_new": [not panel.as_new_check.isHidden(),
                       panel.as_new_check.isChecked()],
        })
    panel.deleteLater()
    return out


def python_constants():
    """The Python modules' own numbers and words, as the models name
    them."""
    def colour(c):
        return [c.red(), c.green(), c.blue(), c.alpha()]
    return {
        "detail": {"default_context": D.DEFAULT_CONTEXT,
                   "description_lines": D.DESCRIPTION_LINES,
                   "nothing": D.NOTHING, "could_not_read": D.COULD_NOT_READ,
                   "mark_ring_px": D.MARK_RING_PX,
                   "mark_gap_px": D.MARK_GAP_PX, "mark_px": D.MARK_PX,
                   "near_ring_px": D.NEAR_RING_PX,
                   "box": colour(D.BOX_COLOR), "mark": colour(D.MARK_COLOR),
                   "near": colour(D.NEAR_COLOR),
                   "moved": colour(D.MOVED_MARK_COLOR)},
        "reference": {"max_shown": R.MAX_SHOWN,
                      "default_columns": R.DEFAULT_COLUMNS,
                      "max_columns": R.MAX_COLUMNS, "spacing": R.SPACING,
                      "none_yet": R.NONE_YET},
        "image": {"max_side": IW.MAX_SIDE, "kept": IW.KEPT_IMAGES,
                  "zoom_step": IW.ZOOM_STEP, "min_zoom": IW.MIN_ZOOM,
                  "max_zoom": IW.MAX_ZOOM, "mark_gap_px": IW.MARK_GAP_PX,
                  "mark_px": IW.MARK_PX, "box": colour(IW.BOX_COLOR),
                  "mark": colour(IW.MARK_COLOR),
                  "moved": colour(IW.MOVED_MARK_COLOR),
                  "halo": colour(IW.HALO_COLOR),
                  "overview_side": _snippets.read_image_overview.__defaults__[0]},
        "popup": {"rest_ms": DP.REST_MS, "wrap_px": DP.WRAP_PX,
                  "offset_px": DP.OFFSET_PX, "screen_share": DP.SCREEN_SHARE,
                  "ellipsis": DP.ELLIPSIS},
    }


def main():
    sessions = [random_session(seed) for seed in range(300, 330)]
    sessions += [measure_session(seed) for seed in range(400, 404)]
    sessions += [reference_session(seed) for seed in range(410, 413)]
    sessions += [image_session(seed) for seed in range(420, 423)]
    sessions += [description_session(seed) for seed in range(430, 432)]
    sessions += [edge_session(seed) for seed in range(440, 444)]
    sessions += [order_session(seed) for seed in range(450, 453)]
    cases = pure_cases(random.Random(7))
    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / "sessions.json"
    path.write_text(json.dumps({"sessions": sessions, "cases": cases,
                                "constants": {
                                    "line_chars": LINE_CHARS,
                                    "line_px": LINE_PX,
                                    "heading_px": HEADING_PX},
                                "python": python_constants()},
                               ensure_ascii=False, separators=(",", ":")),
                    encoding="utf-8")
    steps = sum(len(s["steps"]) for s in sessions)
    print(f"wrote {path} ({len(sessions)} sessions, {steps} steps, "
          f"{path.stat().st_size // 1024} KB)")


if __name__ == "__main__":
    main()
