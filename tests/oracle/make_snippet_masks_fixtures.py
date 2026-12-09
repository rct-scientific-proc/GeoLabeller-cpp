"""Expected behaviour of the Snippet Editor's Masks section, from the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_snippet_masks_fixtures.py

It writes tests/fixtures/snippet_masks/sessions.json. The file is
committed, so a C++ test run needs no Python.

Each session drives the Python app's own MaskEditor and MaskSection
(app/snippet_editor/mask_section.py) and its MaskPaintCanvas
(app/snippet_editor/single_view.py) - offscreen, on small GeoTIFFs written
to a temporary folder - one action at a time: a snippet shown (picked, the
snippet size or the context window changed, a mask list changed from
outside as an undo would), the pointer pressed, moved, let go and
double-clicked on the canvas with each button, keys, the section's
buttons (Add Mask, Delete, Fill Enclosed, Grow, Shrink, Remove Specks),
the mask list and the name picker, Allow Overlap, the brush, the
tolerance, the tool, the section on and off, brightness and contrast.
The random sessions are joined by scripted ones for the rare paths: an
image that cannot be read, a mask that will not decode, a context window,
overlap on and off, the polygon and the wand in every way, every tidy
tool.

What the C++ test needs to repeat a step is written with it: each show's
window, frame, readability, image size and the keys of what was read (the
raw values and display pixels, in tables of their own), and each pointer
event's position on the canvas and the scale. After every step it records
the events (the masks stored, the names, a message box) and the state:
each layer's runs, the list, the mask in hand, the texts, Add Mask's and
Delete's tooltips, the preview, the polygon, the brush, the tolerance,
overlap, and the canvas's flags - a field the same as at the step before
is left out.
"""
import json
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app, beside it - or beside the checkout a helper worktree
# (.worktrees/<name>) belongs to.
ROOT = next(p / "python" for p in CPP.parents if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import numpy as np                                              # noqa: E402
import rasterio                                                 # noqa: E402
from rasterio.transform import from_origin                      # noqa: E402
from PyQt5.QtCore import QEvent, QPointF, Qt                     # noqa: E402
from PyQt5.QtGui import QMouseEvent                              # noqa: E402
from PyQt5.QtWidgets import QApplication                         # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv[:1])

from app import masks as M                                      # noqa: E402
from app import settings_scope                                  # noqa: E402
from app.settings_scope import settings as app_settings         # noqa: E402
from app.snippet_editor import mask_section as MS               # noqa: E402
from app.snippet_editor.mask_section import (MASK_WORKLIST,     # noqa: E402
                                             MaskEditor, MaskSection)
from app.snippet_editor.single_view import MaskPaintCanvas      # noqa: E402
from app.snippet_editor.strip import SnippetStrip               # noqa: E402

assert settings_scope.is_redirected(), "the user's own settings are in reach"

OUT = CPP / "tests" / "fixtures" / "snippet_masks"
TMP = Path(tempfile.mkdtemp(prefix="geolabeller_masks_oracle_"))
TOKEN = "IMAGES"            # the temporary folder, as the fixture spells it

# No thumbnails: the strip is only the editor's host here.
SnippetStrip.request_visible_thumbnails = lambda self: None

OVERLAP_KEY = "mask_editor/allow_overlap"
TOLERANCE_KEY = "snippet_editor/wand_tolerance"
CONTEXT_KEYS = ("snippet_editor/context_on", "snippet_editor/context_factor",
                "snippet_editor/label_point")

# -- the images ------------------------------------------------------------------


def _write(name, data, dtype, nodata=None):
    path = TMP / name
    bands, height, width = data.shape
    with rasterio.open(path, "w", driver="GTiff", width=width, height=height,
                       count=bands, dtype=dtype, crs="EPSG:32618",
                       nodata=nodata,
                       transform=from_origin(500000, 4649776, 1.0, 1.0)) as dst:
        dst.write(data.astype(dtype))
    return str(path)


def make_images():
    rng = np.random.default_rng(20261208)
    images = {}
    # Water with a little noise, a bright hull, a dim wheelhouse inside it,
    # a dark shadow below it that touches it, a red patch, a gradient.
    data = 60 + rng.integers(0, 6, (3, 60, 72))
    data[:, 20:36, 18:46] = 200
    data[:, 25:30, 26:36] = 150
    data[:, 36:46, 22:52] = 20
    data[0, 5:15, 55:68] = 240
    data[1, 5:15, 55:68] = 30
    data[2, 5:15, 55:68] = 40
    data[:, 48:58, 4:40] = np.linspace(30, 220, 36).astype(int)[None, None, :]
    images["rgb.tif"] = (_write("rgb.tif", data, "uint8"), (72, 60))
    # One band of 16 bits, no data 0 along the bottom left.
    data = 1000 + rng.integers(0, 40, (1, 52, 64))
    data[0, 10:25, 30:50] = 3000
    data[0, 30:38, 5:15] = 2000
    data[0, 40:52, 0:20] = 0
    images["grey16.tif"] = (_write("grey16.tif", data, "uint16", nodata=0),
                            (64, 52))
    # Two bands of floats: a gradient, a blob, NaN in a corner, no data
    # -9999 in another.
    band1 = np.tile(np.linspace(0.0, 1.0, 56, dtype=np.float32), (56, 1))
    band2 = np.full((56, 56), 0.25, dtype=np.float32)
    band2[20:34, 18:40] = 0.75
    data = np.stack([band1, band2])
    data[:, 0:6, 0:6] = np.nan
    data[:, 50:56, 50:56] = -9999
    images["float.tif"] = (_write("float.tif", data, "float32",
                                  nodata=-9999), (56, 56))
    # Nothing but no data: the raw values read, no picture drawn.
    data = np.zeros((1, 40, 40))
    images["blank.tif"] = (_write("blank.tif", data, "uint8", nodata=0),
                           (40, 40))
    # Not there at all.
    images["gone.tif"] = (str(TMP / "gone.tif"), (64, 48))
    return images


IMAGES = make_images()
SPOTS = {
    "rgb.tif": [(36.0, 30.0), (30.5, 28.25), (4.0, 5.0), (70.0, 58.0),
                (50.0, 12.0), (20.0, 44.0)],
    "grey16.tif": [(32.0, 26.0), (40.5, 17.5), (10.0, 45.0)],
    "float.tif": [(28.0, 28.0), (45.0, 45.0), (3.0, 3.0)],
    "blank.tif": [(20.0, 20.0)],
    "gone.tif": [(30.0, 30.0), (60.0, 10.0)],
}
NAMES = ["hull", "shadow", "deck", "wake", " bow wave ", "hull ", "Hull", "",
         "  ", "mast"]

# -- what Python read ------------------------------------------------------------

RAW = {}            # key -> raw values
DISPLAY = {}        # key -> display pixels
LAST = {}

_raw_reader = MS.read_label_window_raw
_display_reader = MS.read_label_snippet


def raw_reader(path, px, py, size):
    result = _raw_reader(path, px, py, size)
    LAST["raw"] = result
    return result


def display_reader(path, px, py, size, *args, **kwargs):
    result = _display_reader(path, px, py, size, *args, **kwargs)
    LAST["display"] = result
    return result


MS.read_label_window_raw = raw_reader
MS.read_label_snippet = display_reader


def window_key(entry, frame):
    return "%s|%d,%d,%d,%d" % ((Path(entry["image_path"]).name,) + tuple(frame))


def record_raw(entry, result):
    if result is None:
        return None
    data, frame, nodata = result
    key = window_key(entry, frame)
    if key not in RAW:
        data = np.ascontiguousarray(data)
        RAW[key] = {"dtype": str(data.dtype), "bands": int(data.shape[0]),
                    "width": int(data.shape[2]), "height": int(data.shape[1]),
                    "hex": data.astype(data.dtype.newbyteorder("<")).tobytes().hex(),
                    "nodata": None if nodata is None else float(nodata)}
    return key


def record_display(entry, frame, pixels):
    if pixels is None:
        return None
    key = window_key(entry, frame)
    if key not in DISPLAY:
        pixels = np.ascontiguousarray(pixels, dtype=np.uint8)
        DISPLAY[key] = {"width": int(pixels.shape[1]),
                        "height": int(pixels.shape[0]),
                        "hex": pixels.tobytes().hex()}
    return key


DRIVER = [None]
_show_entry = MaskEditor._show_entry


def show_entry(self, entry):
    LAST.clear()
    _show_entry(self, entry)
    driver = DRIVER[0]
    if driver is None or driver.editor is not self:
        return
    if entry is None:
        driver.actions.append({"do": "show", "id": None})
        return
    dims = self._dims_for(entry)
    driver.actions.append({
        "do": "show", "id": entry["label_id"],
        "window": [int(v) for v in self._frame],
        "frame": (None if self._context_frame is None
                  else [int(v) for v in self._context_frame]),
        "readable": not self._unreadable,
        "dims": None if not dims else [int(dims[0]), int(dims[1])],
        "raw": record_raw(entry, LAST.get("raw")),
        "display": record_display(entry, self._frame, LAST.get("display")),
    })


MaskEditor._show_entry = show_entry


def message(_parent, title, text):
    DRIVER[0].events.append(["message", title, text])


MS.QMessageBox.information = staticmethod(message)

# -- the state -------------------------------------------------------------------


def rle(mask):
    return ",".join(str(r) for r in M.encode_rle(mask))


def jsonable(value):
    return json.loads(json.dumps(value, default=int))


def scrub(text):
    return text.replace(str(TMP), TOKEN)


def preview_of(canvas):
    image = canvas._preview
    if image is None:
        return None
    w, h = image.width(), image.height()
    bits = image.constBits()
    bits.setsize(image.byteCount())
    rows = np.frombuffer(bits, np.uint8).reshape(h, image.bytesPerLine())
    rgba = rows[:, :4 * w].reshape(h, w, 4)
    region = rgba[..., 3] > 0
    colour = rgba[region][0].tolist() if region.any() else None
    return [rle(region), colour]


def capture(editor, canvas):
    current = editor._current
    undecodable = getattr(editor, "_undecodable", set())
    layers = [[name, None if name in undecodable else rle(editor._layers[name])]
              for name in editor._order]
    buttons = {b.isEnabled() for b in (
        editor.add_button, editor.delete_button, editor.fill_button,
        editor.grow_button, editor.shrink_button, editor.specks_button)}
    assert len(buttons) == 1
    assert editor.brush_spin.value() == canvas._brush_px
    assert editor.tolerance_spin.value() == canvas._tolerance
    assert editor.allow_overlap() == canvas._allow_overlap
    return {
        "current": None if current is None else current["label_id"],
        "window": [int(v) for v in editor._frame],
        "frame": (None if editor._context_frame is None
                  else [int(v) for v in editor._context_frame]),
        "layers": layers,
        "row": editor.mask_list.currentRow(),
        "active": editor._active_name(),
        "canvas_active": canvas._active,
        "stats": scrub(editor.stats_label.text()),
        "tidy": editor.tidy_note.text(),
        "note": editor.name_note.text(),
        "names": editor.mask_names(),
        "name_text": editor.mask_name_combo.currentText(),
        "brush": editor.brush_spin.value(),
        "speck_limit": editor.speck_limit(),
        "tolerance": editor.tolerance_spin.value(),
        "overlap": editor.allow_overlap(),
        "editable": buttons.pop(),
        "tips": [editor.add_button.toolTip(), editor.delete_button.toolTip()],
        "read_only": canvas._read_only,
        "section": canvas._layers_shown,
        "peek": canvas._peek,
        "tool": canvas._tool,
        "painting": canvas._painting,
        "wand_down": canvas.wand_down(),
        "panning": canvas._pan_last is not None,
        "hover": None if canvas._hover_cell is None else list(canvas._hover_cell),
        "polygon": [list(p) for p in canvas._polygon],
        "cursor": (None if canvas._polygon_cursor is None
                   else list(canvas._polygon_cursor)),
        "polygon_erase": canvas._polygon_erase,
        "preview": preview_of(canvas),
    }


# -- a session -------------------------------------------------------------------

BUTTONS = {"L": Qt.LeftButton, "R": Qt.RightButton, "M": Qt.MiddleButton}
KEYS = {"Enter": Qt.Key_Return, "KeypadEnter": Qt.Key_Enter,
        "Backspace": Qt.Key_Backspace, "Escape": Qt.Key_Escape,
        "[": Qt.Key_BracketLeft, "]": Qt.Key_BracketRight, "H": Qt.Key_H,
        "A": Qt.Key_A, "Space": Qt.Key_Space, "Delete": Qt.Key_Delete}
TOOLS = ["paint", "polygon", "wand", "none", "move", "orient"]
TIDY = {"add": "_on_add_mask", "delete": "_on_delete_mask",
        "fill": "_on_fill_enclosed", "grow": "_on_grow",
        "shrink": "_on_shrink", "specks": "_on_remove_specks"}


class Driver:
    def __init__(self, name, entries, settings=None):
        store = app_settings()
        for key in (OVERLAP_KEY, TOLERANCE_KEY) + CONTEXT_KEYS:
            store.remove(key)
        for key, value in (settings or {}).items():
            store.setValue(key, value)
        store.sync()
        self.name = name
        self.settings = dict(settings or {})
        self.strip = SnippetStrip(MASK_WORKLIST)
        self.editor = MaskEditor(self.strip)
        self.strip.setParent(self.editor)
        self.section = MaskSection(self.editor)
        self.canvas = self.editor.canvas
        self.entries = {e["label_id"]: e for e in entries}
        self.initial = jsonable([
            {"id": e["label_id"], "path": scrub(e["image_path"]),
             "masks": e.get("masks") or []} for e in entries])
        self.events = []
        self.actions = []
        self.steps = []
        self.last = {}
        self.held = set()               # the buttons down
        self.editor.masks_changed.connect(
            lambda label_id, masks: self.events.append(
                ["masks", label_id, jsonable(masks)]))
        self.editor.mask_names_changed.connect(
            lambda names: self.events.append(["names", list(names)]))
        DRIVER[0] = self

    # -- recording ---------------------------------------------------------------

    def step(self, action=None):
        if action is not None:
            self.actions.insert(0, action)
        state = capture(self.editor, self.canvas)
        delta = {key: value for key, value in state.items()
                 if key not in self.last or self.last[key] != value}
        self.steps.append({"do": self.actions, "events": self.events,
                           "state": jsonable(delta)})
        self.actions, self.events = [], []
        self.last = state

    def finish(self):
        self.editor.save_settings()
        store = app_settings()
        saved = {"overlap": str(store.value(OVERLAP_KEY)).lower() == "true",
                 "tolerance": int(store.value(TOLERANCE_KEY))}
        self.editor.deleteLater()
        _app.processEvents()
        DRIVER[0] = None
        return {"name": self.name, "settings": jsonable(self.settings),
                "entries": self.initial, "steps": self.steps, "saved": saved}

    # -- the snippet ---------------------------------------------------------------

    def show(self, label_id):
        self.editor._show_entry(None if label_id is None
                                else self.entries[label_id])
        self.step()

    def size(self, value):
        self.editor.size_spin.setValue(value)
        self.step()

    def context(self, on, factor=None):
        if factor is not None:
            self.editor.context_combo.setCurrentIndex(
                self.editor.context_combo.findData(factor))
        self.editor.context_button.setChecked(on)
        self.step()

    def outside(self, label_id, masks):
        """The label's masks changed elsewhere (an undo), and the snippet
        is shown again from them, as a re-seat does."""
        self.entries[label_id]["masks"] = masks
        self.actions.append({"do": "masks", "id": label_id,
                             "masks": jsonable(masks)})
        self.editor._show_entry(self.entries[label_id])
        self.step()

    def adjust(self, brightness, contrast):
        self.editor.brightness_slider.setValue(brightness)
        self.editor.contrast_slider.setValue(contrast)
        self.step({"do": "adjust", "b": brightness, "c": contrast})

    def reset_adjust(self):
        self.editor.reset_display_adjust()
        self.step({"do": "reset_adjust"})

    def zoom(self, scale=None):
        # Nothing for the masks: each pointer event carries the scale.
        if scale is None:
            self.canvas.reset_zoom()
        else:
            self.canvas.set_zoom(scale)

    # -- the pointer, in the canvas's own pixels ----------------------------------

    def _event(self, kind, x, y, button, shift):
        held = Qt.NoButton
        for name in self.held:
            held |= BUTTONS[name]
        return QMouseEvent(kind, QPointF(x, y),
                           BUTTONS[button] if button else Qt.NoButton, held,
                           Qt.ShiftModifier if shift else Qt.NoModifier)

    def _pointer(self, what, x, y, button, shift):
        return {"do": what, "x": int(x), "y": int(y),
                "scale": self.canvas._scale, "button": button,
                "shift": bool(shift)}

    def press(self, x, y, button="L", shift=False):
        record = self._pointer("press", x, y, button, shift)
        self.held.add(button)
        self.canvas.mousePressEvent(
            self._event(QEvent.MouseButtonPress, x, y, button, shift))
        self.step(record)

    def double(self, x, y, button="L", shift=False):
        record = self._pointer("double", x, y, button, shift)
        self.held.add(button)
        self.canvas.mouseDoubleClickEvent(
            self._event(QEvent.MouseButtonDblClick, x, y, button, shift))
        self.step(record)

    def move(self, x, y, shift=False):
        record = self._pointer("move", x, y, None, shift)
        self.canvas.mouseMoveEvent(
            self._event(QEvent.MouseMove, x, y, None, shift))
        self.step(record)

    def release(self, x, y, button="L", shift=False):
        record = self._pointer("release", x, y, button, shift)
        self.held.discard(button)
        self.canvas.mouseReleaseEvent(
            self._event(QEvent.MouseButtonRelease, x, y, button, shift))
        self.step(record)

    def click(self, x, y, button="L"):
        self.press(x, y, button)
        self.release(x, y, button)

    def leave(self):
        self.canvas.leaveEvent(None)
        self.step({"do": "leave"})

    def at(self, sx, sy):
        """The canvas point in the middle of snippet pixel (sx, sy)."""
        s = self.canvas._scale
        return int(sx * s + s / 2), int(sy * s + s / 2)

    # -- keys -----------------------------------------------------------------------

    def key(self, name):
        used = self.section.key_pressed(KEYS[name])
        self.events.append(["key", bool(used)])
        self.step({"do": "key", "key": name})

    def key_up(self, name):
        self.section.key_released(KEYS[name])
        self.step({"do": "key_up", "key": name})

    def unpeek(self):
        self.canvas.set_peek(False)
        self.step({"do": "unpeek"})

    # -- the section ------------------------------------------------------------------

    def button(self, which):
        """A click on one of the section's buttons - if it can be clicked."""
        widget = {"add": self.editor.add_button,
                  "delete": self.editor.delete_button,
                  "fill": self.editor.fill_button,
                  "grow": self.editor.grow_button,
                  "shrink": self.editor.shrink_button,
                  "specks": self.editor.specks_button}[which]
        if not widget.isEnabled():
            return False
        # Add Mask with the name of a mask that will not decode puts it in
        # hand (until 3.0.0 Python added it again, and the next Delete
        # raised KeyError).
        getattr(self.editor, TIDY[which])()
        self.step({"do": which})
        return True

    def pick(self, row):
        self.editor.mask_list.setCurrentRow(row)
        self.step({"do": "pick", "row": row})

    def names(self, names):
        self.editor.set_mask_names(names)
        self.step({"do": "names", "names": list(names)})

    def type(self, text):
        self.editor.mask_name_combo.lineEdit().setText(text)
        self.step({"do": "type", "text": text})

    def choose(self, name):
        self.editor.set_active_mask_name(name)
        self.step({"do": "choose", "name": name})

    def overlap(self, on):
        self.editor.overlap_button.setChecked(on)
        self.step({"do": "overlap", "on": bool(on)})

    def brush(self, px):
        self.editor.brush_spin.setValue(px)
        self.step({"do": "brush", "px": px})

    def tolerance(self, value):
        self.editor.tolerance_spin.setValue(value)
        self.step({"do": "tolerance", "value": value})

    def tool(self, name):
        self.canvas.set_tool(name)
        self.step({"do": "tool", "tool": name})

    def shown(self, on):
        self.section.set_shown(on)
        self.step({"do": "section", "on": bool(on)})


# -- labels ------------------------------------------------------------------------


def stored_masks(rng, image, names):
    """Masks as a label could carry them: whole-image, windowed (3.9),
    painted at another size, or runs that will not decode."""
    width, height = IMAGES[image][1]
    out = []
    for name in names:
        roll = rng.random()
        if roll < 0.12:
            out.append({"name": name, "x0": 0, "y0": 0, "width": width,
                        "height": height,
                        "rle": rng.choice(["5,3", "1,x,2", "-3,40"])})
            continue
        canvas = np.zeros((height, width), dtype=bool)
        for _ in range(rng.randint(1, 3)):
            x0, y0 = rng.randint(0, width - 4), rng.randint(0, height - 4)
            canvas[y0:y0 + rng.randint(2, 16), x0:x0 + rng.randint(2, 16)] = True
        if roll < 0.35:
            x0, y0 = rng.randint(0, width // 2), rng.randint(0, height // 2)
            w, h = rng.randint(4, width - x0), rng.randint(4, height - y0)
            out.append(M.mask_entry(name, x0, y0, canvas[y0:y0 + h, x0:x0 + w]))
        else:
            out.append(M.full_image_entry(name, 0, 0, canvas, width, height))
    return out


def random_entries(rng):
    entries = []
    images = rng.sample(["rgb.tif", "rgb.tif", "grey16.tif", "float.tif",
                         "blank.tif", "gone.tif"], rng.randint(1, 3))
    for label_id in range(1, rng.randint(2, 5) + 1):
        image = rng.choice(images)
        px, py = rng.choice(SPOTS[image])
        names = rng.sample(["hull", "shadow", "deck", "wake"],
                           rng.choice([0, 0, 1, 2, 3]))
        entry = {"label_id": label_id, "image_path": IMAGES[image][0],
                 "image_name": image, "pixel_x": px, "pixel_y": py,
                 "class_name": "vessel", "linked": False, "group_id": "",
                 "masks": stored_masks(rng, image, names)}
        if rng.random() < 0.7:
            entry["image_size"] = list(IMAGES[image][1])
        entries.append(entry)
    return entries


# -- the random sessions ---------------------------------------------------------------


def canvas_point(d, rng, near=None):
    s = d.canvas._scale
    cw, ch = round(d.canvas._w * s), round(d.canvas._h * s)
    if near is not None and rng.random() < 0.85:
        reach = max(4, int(6 * s))
        return (near[0] + rng.randint(-reach, reach),
                near[1] + rng.randint(-reach, reach))
    return rng.randint(-3, cw + 2), rng.randint(-3, ch + 2)


def gesture(d, rng):
    """A press, some moves and a let-go - or, now and then, something
    stranger: a double-click, another button pressed on top, the snippet
    changed while the button is down."""
    button = rng.choices(["L", "R", "M"], [6, 3, 1])[0]
    shift = rng.random() < 0.08
    x, y = canvas_point(d, rng)
    if d.canvas.tool() == "polygon" and d.canvas.has_polygon() \
            and rng.random() < 0.3:
        first = d.canvas.polygon_points()[0]
        s = d.canvas._scale
        x = int(first[0] * s) + rng.randint(-10, 10)
        y = int(first[1] * s) + rng.randint(-10, 10)
    if rng.random() < 0.1:
        d.double(x, y, button, shift)
    else:
        d.press(x, y, button, shift)
    for _ in range(rng.choice([0, 0, 1, 2, 3, 5, 8])):
        x, y = canvas_point(d, rng, (x, y))
        d.move(x, y, shift)
        if rng.random() < 0.04:
            other = rng.choice(["L", "R"])
            if other not in d.held:
                d.press(x, y, other)
        if rng.random() < 0.03:
            d.show(rng.choice(list(d.entries)))
        if rng.random() < 0.03:
            # Another tool mid-gesture: a stroke ends there (3.0.0), and a
            # line tool's press after it draws a line, not paint.
            d.tool(rng.choice(["paint", "polygon", "wand", "none", "orient",
                               "measure"]))
        if rng.random() < 0.04:
            d.key(rng.choice(["[", "]", "H"]))
    # In a fixed order: a set of strings is walked in an order that
    # changes from run to run (string hashing), and so did the fixture.
    for held in sorted(d.held):
        d.release(x, y, held, shift)


def random_session(index, rng):
    entries = random_entries(rng)
    settings = {}
    if rng.random() < 0.5:
        settings[OVERLAP_KEY] = rng.random() < 0.5
    if rng.random() < 0.5:
        settings[TOLERANCE_KEY] = rng.choice([0, 5, 16, 40, 90, 255])
    d = Driver(f"random {index}", entries, settings)
    if rng.random() < 0.7:
        d.names(rng.sample(["hull", "shadow", "deck", "wake", "mast"],
                           rng.randint(0, 4)))
    if rng.random() < 0.4:
        d.size(rng.choice([16, 24, 32, 40, 48, 64]))
    d.show(entries[0]["label_id"])
    history = {}
    for _ in range(rng.randint(60, 130)):
        roll = rng.random()
        current = d.editor._current
        if current is not None:
            history.setdefault(current["label_id"], []).append(
                jsonable(current.get("masks") or []))
        if roll < 0.40:
            gesture(d, rng)
        elif roll < 0.46:
            d.button("add")
        elif roll < 0.50:
            if rng.random() < 0.5:
                d.choose(rng.choice(NAMES))
            else:
                d.type(rng.choice(NAMES))
        elif roll < 0.53:
            if d.editor._order:
                d.pick(rng.randrange(len(d.editor._order)))
        elif roll < 0.545:
            d.button("delete")
        elif roll < 0.60:
            d.button(rng.choice(["fill", "grow", "shrink", "specks"]))
        elif roll < 0.62:
            d.overlap(not d.editor.allow_overlap())
        elif roll < 0.66:
            if rng.random() < 0.5:
                d.brush(rng.choice([1, 2, 3, 5, 8, 12, 20, 64, 70, 0]))
            else:
                d.key(rng.choice(["[", "]"]))
        elif roll < 0.67:
            d.tolerance(rng.choice([0, 3, 16, 30, 60, 255, 300]))
        elif roll < 0.73:
            d.tool(rng.choice(TOOLS))
        elif roll < 0.74:
            d.shown(not d.canvas._layers_shown)
        elif roll < 0.76:
            if d.canvas.peeking() and rng.random() < 0.7:
                d.key_up(rng.choice(["H", "H", "A"]))
            elif rng.random() < 0.15:
                d.unpeek()
            else:
                d.key("H")
        elif roll < 0.80:
            d.key(rng.choice(["Enter", "KeypadEnter", "Backspace", "Escape",
                              "A", "Space", "Delete"]))
        elif roll < 0.86:
            d.show(rng.choice(list(d.entries)))
        elif roll < 0.875:
            d.size(rng.choice([16, 24, 32, 40, 48, 64]))
        elif roll < 0.89:
            d.context(not d.editor.context_button.isChecked(),
                      rng.choice([2, 3, 4, None]))
        elif roll < 0.905:
            d.adjust(rng.choice([-80, -20, 0, 0, 30, 90]),
                     rng.choice([-90, -40, 0, 0, 50, 100]))
        elif roll < 0.91:
            d.reset_adjust()
        elif roll < 0.94:
            d.zoom(rng.choice([None, d.canvas._scale * 1.25,
                               d.canvas._scale / 1.25, 0.5, 9.0]))
        elif roll < 0.95:
            d.leave()
        elif roll < 0.96:
            past = history.get(current["label_id"]) if current else None
            if past:
                d.outside(current["label_id"], rng.choice(past))
        elif roll < 0.965:
            d.show(None)
        else:
            d.names(rng.sample(["hull", "shadow", "deck", "wake", "mast",
                                " bow wave "], rng.randint(0, 3)))
    return d.finish()


# -- the scripted sessions ----------------------------------------------------------------


def entry(label_id, image, spot=0, masks=None, recorded=True):
    out = {"label_id": label_id, "image_path": IMAGES[image][0],
           "image_name": image, "pixel_x": SPOTS[image][spot][0],
           "pixel_y": SPOTS[image][spot][1], "class_name": "vessel",
           "linked": False, "group_id": "", "masks": masks or []}
    if recorded:
        out["image_size"] = list(IMAGES[image][1])
    return out


def block(image, x0, y0, w, h, name="hull"):
    width, height = IMAGES[image][1]
    canvas = np.zeros((height, width), dtype=bool)
    canvas[y0:y0 + h, x0:x0 + w] = True
    return M.full_image_entry(name, 0, 0, canvas, width, height)


def unreadable_session():
    stored = block("gone.tif", 20, 20, 10, 6)
    d = Driver("unreadable", [entry(1, "gone.tif", 0, [stored]),
                              entry(2, "gone.tif", 1, [stored], recorded=False),
                              entry(3, "rgb.tif")])
    d.names(["hull"])
    d.show(1)
    for tool in ("paint", "polygon", "wand"):
        d.tool(tool)
        x, y = d.at(10, 10)
        d.press(x, y)
        d.move(x + 20, y + 10)
        d.release(x + 20, y + 10)
    for which in ("add", "delete", "fill", "grow", "shrink", "specks"):
        d.button(which)
    d.show(2)
    d.tool("paint")
    d.click(*d.at(4, 4))
    d.context(True, 3)
    d.show(1)
    d.show(3)
    d.button("add")
    d.click(*d.at(20, 20))
    d.show(1)
    d.choose("hull")
    d.pick(0)
    d.key("H")
    d.key_up("H")
    d.show(None)
    d.button("add")
    return d.finish()


def undecodable_session():
    good = block("rgb.tif", 30, 25, 12, 8, "shadow")
    bad = {"name": "hull", "x0": 0, "y0": 0, "width": 72, "height": 60,
           "rle": "1,x,2"}
    short = {"name": "wake", "x0": 0, "y0": 0, "width": 72, "height": 60,
             "rle": "100,20"}
    d = Driver("undecodable", [entry(1, "rgb.tif", 0, [bad, good, short]),
                               entry(2, "rgb.tif", 1)])
    d.names(["hull", "shadow", "wake"])
    d.choose("hull")
    d.show(1)               # hull will not decode: shadow is in hand
    d.tool("paint")
    d.click(*d.at(5, 5))
    d.pick(0)               # the unreadable one: nothing takes
    d.click(*d.at(8, 8))
    for which in ("fill", "grow", "shrink", "specks"):
        d.button(which)
    d.pick(1)
    d.choose("hull")
    d.button("add")         # will not decode: put in hand, not added again
    d.click(*d.at(8, 8))    # and still not painted
    d.choose("wake")
    d.button("add")
    d.pick(1)
    d.tool("wand")
    d.click(*d.at(10, 10))
    d.tool("polygon")
    for sx, sy in ((2, 2), (12, 2), (12, 12)):
        d.click(*d.at(sx, sy))
    d.key("Enter")
    d.pick(2)
    d.button("delete")      # an unreadable mask can be deleted
    d.pick(0)
    d.button("delete")
    d.show(2)
    d.show(1)
    return d.finish()


def context_session():
    d = Driver("context", [entry(1, "rgb.tif", 0), entry(2, "rgb.tif", 2)])
    d.names(["hull", "shadow"])
    d.size(24)
    d.context(True, 2)
    d.show(1)
    d.button("add")
    d.tool("paint")
    d.brush(8)
    fx, fy, fw, fh = d.editor._context_frame
    # Left in the surround: nothing. Right in the surround: erases, but
    # only the frame.
    d.click(*d.at(fx - 3, fy - 3))
    d.press(*d.at(fx + 1, fy + 1))
    d.move(*d.at(fx - 6, fy + fh // 2))
    d.move(*d.at(fx + fw + 4, fy + fh + 3))
    d.release(*d.at(fx + fw + 4, fy + fh + 3))
    d.click(*d.at(fx + fw - 1, fy + 2))
    d.click(*d.at(fx - 1, fy + 3), "R")
    d.tool("wand")
    d.click(*d.at(fx - 2, fy - 2), "R")       # the surround: nothing
    d.click(*d.at(fx + fw // 2, fy + fh // 2))
    d.tool("polygon")
    for sx, sy in ((fx - 5, fy - 5), (fx + 4, fy + 2), (fx + fw + 6, fy + 3),
                   (fx + fw + 4, fy + fh + 5), (fx + 2, fy + fh + 4)):
        d.click(*d.at(sx, sy))
    d.click(*d.at(fx - 8, fy - 8), "R")
    d.click(*d.at(fx + 1, fy + 1))
    d.double(*d.at(fx + 1, fy + 1))
    d.release(*d.at(fx + 1, fy + 1))
    for which in ("grow", "grow", "shrink", "specks", "fill"):
        d.button(which)
    d.show(2)
    d.button("add")
    d.tool("paint")
    d.brush(12)
    d.click(*d.at(fx + 2, fy + 2))
    d.button("grow")
    d.context(True, 4)
    d.context(False)
    d.show(1)
    return d.finish()


def overlap_session():
    hull = block("rgb.tif", 18, 20, 28, 16, "hull")
    d = Driver("overlap", [entry(1, "rgb.tif", 0, [hull])],
               {OVERLAP_KEY: False})
    d.names(["hull", "shadow"])
    d.choose("shadow")
    d.show(1)
    d.button("add")
    d.tool("paint")
    d.brush(20)
    x0, y0 = d.editor._frame[:2]
    d.click(*d.at(30 - x0, 36 - y0))                # stops at the hull
    d.click(*d.at(30 - x0, 30 - y0), "R")           # erasing is never stopped
    d.tool("wand")
    d.click(*d.at(30 - x0, 40 - y0))                # the shadow, up to the hull
    d.click(*d.at(30 - x0, 25 - y0))                # on the hull: nothing
    d.button("grow")
    d.button("fill")
    d.tool("polygon")
    for sx, sy in ((10, 10), (40, 30), (10, 40)):
        d.click(*d.at(sx - x0, sy - y0))
    d.key("Enter")
    d.overlap(True)
    d.tool("paint")
    d.click(*d.at(30 - x0, 30 - y0))
    d.tool("wand")
    d.click(*d.at(30 - x0, 22 - y0))
    d.button("grow")
    d.tool("polygon")
    for sx, sy in ((20, 20), (40, 22), (30, 34)):
        d.click(*d.at(sx - x0, sy - y0))
    d.key("KeypadEnter")
    d.pick(0)
    d.button("fill")
    d.overlap(False)
    d.button("fill")
    return d.finish()


def polygon_session():
    d = Driver("polygon", [entry(1, "rgb.tif", 0), entry(2, "rgb.tif", 4)])
    d.names(["hull"])
    d.show(1)
    d.tool("polygon")
    d.click(*d.at(5, 5))                    # no mask in hand: nothing
    d.button("add")
    d.zoom(6.0)
    pts = [(5, 5), (25, 6), (24, 22), (6, 20)]
    for sx, sy in pts:
        d.click(*d.at(sx, sy))
    d.move(*d.at(10, 30))
    d.click(*d.at(5, 5))                    # on the first corner: closed
    d.double(*d.at(30, 30))                 # a double-click to begin: nothing
    d.release(*d.at(30, 30))
    for sx, sy in pts[:2]:
        d.click(*d.at(sx, sy))
    d.key("Enter")                          # two corners: nothing
    for sx, sy in pts:
        d.click(*d.at(sx, sy))
    d.click(*d.at(30, 3), "R")              # the last corner back
    d.key("Backspace")
    d.key("Backspace")
    d.key("Backspace")
    d.key("Backspace")                      # none left: the key is free
    d.click(*d.at(12, 12), "R")             # a cut, begun with a right-click
    for sx, sy in ((20, 12), (20, 18), (12, 18)):
        d.click(*d.at(sx, sy))
    d.double(*d.at(12, 19))
    d.release(*d.at(12, 19))
    d.click(*d.at(2, 2))
    d.click(*d.at(8, 2))
    d.key("Escape")
    d.key("Escape")
    d.click(*d.at(2, 2))
    d.click(*d.at(8, 2))
    d.click(*d.at(8, 8))
    d.click(*d.at(2, 2), "M")               # a pan, not a corner
    d.release(*d.at(2, 2), "M")
    d.press(*d.at(3, 3), "L", shift=True)
    d.release(*d.at(3, 3), "L", shift=True)
    d.tool("paint")                         # another tool drops the shape
    d.tool("polygon")
    d.click(*d.at(2, 2))
    d.click(*d.at(8, 2))
    d.click(*d.at(8, 8))
    d.show(2)                               # another snippet drops it
    d.button("add")
    d.zoom(1.5)
    for sx, sy in ((2, 2), (40, 3), (3, 40)):
        d.click(*d.at(sx, sy))
    s = d.canvas._scale
    fx, fy = int(2 * s + s / 2), int(2 * s + s / 2)
    d.click(fx + 7, fy + 5)                 # within the ring: closed
    for sx, sy in ((2, 2), (40, 3), (3, 40)):
        d.click(*d.at(sx, sy))
    d.click(fx + 8, fy + 6)                 # just off it: another corner
    d.double(*d.at(20, 20), shift=True)
    d.release(*d.at(20, 20))
    d.double(*d.at(21, 21))
    d.release(*d.at(21, 21))
    # Exactly the ring's 9 screen pixels from the first corner (scale 4:
    # every distance exact) closes; just beyond adds a corner.
    d.key("Escape")
    d.zoom(4.0)
    gx, gy = d.at(2, 2)
    for sx, sy in ((2, 2), (12, 3), (4, 12)):
        d.click(*d.at(sx, sy))
    d.click(gx + 9, gy + 1)                 # hypot(9, 1) > 9: a corner
    assert len(d.canvas._polygon) == 4
    d.click(gx + 9, gy)                     # exactly 9: closed
    assert not d.canvas.has_polygon()
    for sx, sy in ((2, 2), (12, 3), (4, 12)):
        d.click(*d.at(sx, sy))
    d.click(gx, gy + 9)                     # exactly 9 below: closed
    assert not d.canvas.has_polygon()
    d.tool("paint")
    d.double(*d.at(10, 10))                 # the brush takes it as a press
    d.release(*d.at(10, 10))
    d.shown(False)
    d.tool("polygon")
    d.click(*d.at(3, 3))
    d.shown(True)
    return d.finish()


def wand_session():
    d = Driver("wand", [entry(1, "rgb.tif", 0), entry(2, "blank.tif"),
                        entry(3, "rgb.tif", 1)], {TOLERANCE_KEY: 20})
    d.names(["hull", "deck"])
    d.show(1)
    d.button("add")
    d.tool("wand")
    x0, y0 = d.editor._frame[:2]
    hx, hy = d.at(20 - x0, 22 - y0)
    d.press(hx, hy)
    for dx in (1, 2, 3, 30, 60, 150, -30, -200, 900):
        d.move(hx + dx, hy + 4)
    d.move(hx + 3 * 50 - 2, 2)
    d.release(hx + 3 * 50 - 2, 2)
    d.tolerance(10)
    d.click(hx, hy, "R")
    d.click(*d.at(1, 1), "R")               # not in the mask: nothing
    d.click(hx, hy)
    d.click(hx, hy)                         # already in it: nothing
    d.adjust(0, -90)                        # alike when the contrast is down
    d.press(hx, hy)
    d.move(hx + 9, hy)
    d.tool("paint")                         # another tool mid-press
    d.release(hx + 9, hy)
    d.tool("wand")
    d.press(hx, hy)
    d.show(3)                               # another snippet mid-press
    d.release(hx, hy)
    d.button("add")
    d.reset_adjust()
    d.press(*d.at(30, 30), "R")
    d.move(*d.at(40, 30))
    d.release(*d.at(40, 30), "R")
    d.click(*d.at(3, 3))
    d.choose("deck")
    d.button("add")
    d.click(*d.at(3, 3))                    # stops at the other mask
    d.overlap(True)
    d.click(*d.at(3, 3))
    d.click(*d.at(4, 4), "R")
    d.show(2)                               # no picture: nothing to go by
    d.button("add")
    d.click(*d.at(5, 5))
    d.show(1)
    d.adjust(40, 30)
    d.click(hx + 4, hy + 4)
    d.adjust(40, 60)
    d.click(hx + 4, hy + 4)
    return d.finish()


def tidy_session():
    width, height = IMAGES["grey16.tif"][1]
    canvas = np.zeros((height, width), dtype=bool)
    yy, xx = np.ogrid[:height, :width]
    ring = ((xx - 32) ** 2 + (yy - 26) ** 2)
    canvas |= (ring <= 10 * 10) & (ring >= 8 * 8)
    canvas[5, 5] = canvas[6, 6] = True
    canvas[40:43, 50:53] = True
    canvas[2, 30:34] = True
    ring_entry = M.full_image_entry("hull", 0, 0, canvas, width, height)
    gap = canvas.copy()
    gap[14:19, 30:34] = False
    gap_entry = M.full_image_entry("hull", 0, 0, gap, width, height)
    other = M.full_image_entry("deck", 0, 0, (ring <= 3 * 3), width, height)
    d = Driver("tidy", [entry(1, "grey16.tif", 0, [ring_entry, other]),
                        entry(2, "grey16.tif", 0, [gap_entry]),
                        entry(3, "float.tif", 0),
                        entry(4, "grey16.tif", 2)])
    d.show(1)
    d.brush(3)
    d.button("specks")
    d.button("specks")
    d.brush(1)
    d.button("specks")
    d.brush(5)
    d.button("specks")
    d.button("fill")
    d.overlap(True)
    d.button("fill")
    d.button("grow")
    d.button("shrink")
    d.button("shrink")
    d.button("shrink")
    d.button("shrink")
    d.button("shrink")
    d.button("grow")
    d.pick(1)
    d.button("grow")
    d.show(2)
    d.button("fill")                        # a gap: refused, said so
    d.button("grow")
    d.button("fill")
    d.show(3)
    d.names(["hull"])
    d.button("add")
    d.button("grow")                        # nothing to grow: no commit
    d.button("specks")
    d.tool("paint")
    d.brush(6)
    d.click(*d.at(10, 10))
    d.click(*d.at(30, 30))
    d.brush(30)
    d.button("specks")
    d.show(4)
    d.button("add")
    d.click(*d.at(4, 4))
    return d.finish()


def names_session():
    d = Driver("names", [entry(1, "rgb.tif", 0), entry(2, "rgb.tif", 1),
                         entry(3, "float.tif", 1)])
    d.show(1)
    d.button("add")                         # no name: said so
    d.type("  ")
    d.button("add")
    d.type("  ")                            # the same text: the note stays
    d.type("")
    d.type("bow wave ")
    d.button("add")
    d.names(["hull", "deck"])
    d.type("")
    d.names(["hull", "deck"])
    d.button("add")
    d.choose("deck")
    d.button("add")
    d.choose("hull")
    d.choose("Hull")
    d.button("add")
    d.choose("bow wave")
    d.type("deck")
    d.button("add")                         # already here: in hand
    d.show(2)                               # the name carries over
    d.button("add")
    d.choose("hull")
    d.show(1)
    d.pick(3)
    d.button("delete")
    d.button("delete")
    d.button("delete")
    d.button("delete")
    d.button("delete")
    d.names([])
    d.show(3)
    d.button("add")
    d.button("add")
    d.choose("")
    d.button("add")
    return d.finish()


def stroke_session():
    wide = block("rgb.tif", 0, 0, 72, 60, "hull")
    d = Driver("strokes", [entry(1, "rgb.tif", 0), entry(2, "rgb.tif", 2),
                           entry(3, "rgb.tif", 3, [wide])])
    d.names(["hull"])
    d.show(1)
    d.button("add")
    d.tool("paint")
    d.brush(5)
    d.press(*d.at(10, 10))
    d.move(*d.at(30, 14))
    d.show(2)                               # Space mid-drag: kept on 1
    d.move(*d.at(40, 20))
    d.release(*d.at(40, 20))
    d.show(1)
    d.press(*d.at(5, 30))
    d.move(*d.at(25, 35))
    d.size(48)                              # the window changes mid-drag
    d.release(*d.at(25, 35))
    d.press(*d.at(2, 2))
    d.press(*d.at(3, 3), "R")               # a second button: still one stroke
    d.move(*d.at(9, 9))
    d.release(*d.at(9, 9), "R")
    d.move(*d.at(12, 12))
    d.release(*d.at(12, 12))
    # Another tool taken up mid-stroke ends the stroke there, kept; a line
    # drawn after it paints nothing (3.0.0).
    d.press(*d.at(20, 4), "R")
    d.move(*d.at(26, 8))
    d.tool("orient")
    d.move(*d.at(30, 10))
    d.press(*d.at(30, 12))
    d.move(*d.at(36, 16))
    d.release(*d.at(36, 16))
    d.move(*d.at(40, 20))
    d.release(*d.at(40, 20), "R")
    d.tool("paint")
    d.press(*d.at(4, 20))
    d.move(*d.at(10, 22))
    d.tool("paint")                         # the same tool: the stroke goes on
    d.move(*d.at(14, 24))
    d.tool("measure")
    d.move(*d.at(18, 26))
    d.release(*d.at(18, 26))
    d.tool("paint")
    d.size(16)                              # painted outside: kept
    d.click(*d.at(8, 8), "R")
    d.size(64)
    d.show(3)                               # erase in a small window only
    d.size(24)
    d.brush(64)
    d.click(*d.at(12, 12), "R")
    d.size(64)
    d.zoom(0.25)
    d.press(*d.at(1, 1))
    d.move(2, 2)
    d.move(-40, -40)
    d.release(-40, -40)
    d.press(5, 5, "M")
    d.move(30, 30)
    d.release(30, 30, "M")
    d.key("H")
    d.key("H")
    d.key_up("A")
    d.key_up("H")
    d.key("H")
    d.unpeek()
    for _ in range(14):
        d.key("]")
    for _ in range(20):
        d.key("[")
    d.leave()
    return d.finish()


def windowed_session():
    """No image size anywhere: masks stored in the windowed form."""
    window = np.zeros((20, 30), dtype=bool)
    window[5:12, 3:20] = True
    stored = M.mask_entry("hull", 10, 12, window)
    d = Driver("windowed", [entry(1, "rgb.tif", 0, [stored], recorded=False),
                            entry(2, "rgb.tif", 1, recorded=False)])
    d.editor._image_dims[IMAGES["rgb.tif"][0]] = None
    d.show(1)
    d.tool("paint")
    d.click(*d.at(4, 4))
    d.size(16)
    d.click(*d.at(8, 8), "R")
    d.show(2)
    d.names(["deck"])
    d.button("add")
    d.click(*d.at(6, 6))
    return d.finish()


def main():
    rng = random.Random(20261208)
    sessions = [unreadable_session(), undecodable_session(), context_session(),
                overlap_session(), polygon_session(), wand_session(),
                tidy_session(), names_session(), stroke_session(),
                windowed_session()]
    for index in range(int(os.environ.get("MASK_SESSIONS", "40"))):
        sessions.append(random_session(index, rng))
    footprints = {str(brush): [list(e) for e in
                               MaskPaintCanvas._footprint_edges(brush)]
                  for brush in range(1, 65)}
    OUT.mkdir(parents=True, exist_ok=True)
    out = {"footprints": footprints, "raw": RAW, "display": DISPLAY,
           "sessions": sessions}
    text = json.dumps(out, separators=(",", ":"))
    (OUT / "sessions.json").write_text(text, encoding="utf-8")
    steps = sum(len(s["steps"]) for s in sessions)
    print(f"{len(sessions)} sessions, {steps} steps, {len(RAW)} raw reads, "
          f"{len(DISPLAY)} pictures, {len(text) / 1e6:.2f} MB")


if __name__ == "__main__":
    main()
