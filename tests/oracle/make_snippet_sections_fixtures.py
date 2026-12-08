"""Expected behaviour of the Snippet Editor's sections, from the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_snippet_sections_fixtures.py

It writes tests/fixtures/snippet_sections/sessions.json. The file is
committed, so a C++ test run needs no Python.

Each session drives the Python app's own SnippetEditor window
(app/snippet_editor/window.py) offscreen, on small GeoTIFFs it writes
first - in UTM, rotated UTM, degrees and Web Mercator, one with no
coordinate system, one in a site grid with no way to the ground, and a
path with no file - through random steps on the sections other than
Masks: a snippet picked or stepped to, the Notes typed, left and put back,
a heading drawn on the Single view or a Grid cell and cleared, "Apply
heading to linked labels", a length and width drawn (and one being
drawn), cleared, L and W, "Apply size to linked labels", ratings by button
and key with "Advance after rating", review marks by button and key with
"Advance after marking", Delete and the question it asks, One per object,
and the sections switched on and off.

After every step it records the snippet in hand and the Single view's
window corner, what the window told the main window, every section's
panel (texts, which buttons work), the arrow and the measured lines on
the Single view, and the fields of every label that changed.

Each image's georeferencing is written as the sections read it from the
file (a CRS with no way to the ground is none), so the C++ test needs no
image files.
"""
import json
import math
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app, beside this repository (or beside the checkout a
# worktree under .worktrees/ belongs to).
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import numpy as np                                               # noqa: E402
import rasterio                                                  # noqa: E402
from rasterio.crs import CRS                                     # noqa: E402
from rasterio.transform import Affine, from_origin              # noqa: E402
from pyproj import Transformer                                   # noqa: E402

from PyQt5.QtCore import Qt                                      # noqa: E402
from PyQt5.QtWidgets import QApplication                         # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv[:1])

from app.snippet_editor import window as _window                 # noqa: E402
from app.snippet_editor.orientation_section import (            # noqa: E402
    DERIVED_COLOR)
from app.orientation_math import crs_has_ground                  # noqa: E402

OUT = CPP / "tests" / "fixtures" / "snippet_sections"
FOLDER = Path(tempfile.mkdtemp(prefix="geolabeller_sections_"))
CLASSES = ["boat", "ship", "plane"]
FIELDS = ("orientation_px_rad", "orientation_deg", "orientation_derived",
          "length_m", "width_m", "confidence", "review", "description",
          "group_id")


def write_image(name, width, height, crs=None, transform=None):
    path = FOLDER / f"{name}.tif"
    rng = np.random.default_rng(len(name))
    data = rng.integers(0, 255, (3, height, width), dtype=np.uint8)
    profile = dict(driver="GTiff", width=width, height=height, count=3,
                   dtype="uint8")
    if crs is not None:
        profile["crs"] = crs
    if transform is not None:
        profile["transform"] = transform
    with rasterio.open(path, "w", **profile) as dst:
        dst.write(data)
    return str(path).replace("\\", "/")


def images():
    """(path, name) of each image, the last one a path with no file."""
    rotated = (Affine.translation(500000, 4500000) * Affine.rotation(25)
               * Affine.scale(0.5, -0.5))
    made = [
        (write_image("utm", 400, 300, CRS.from_epsg(32618),
                     from_origin(500000, 4500000, 0.5, 0.5)), "utm"),
        (write_image("utm_rot", 360, 320, CRS.from_epsg(32618), rotated),
         "utm_rot"),
        (write_image("deg", 300, 300, CRS.from_epsg(4326),
                     from_origin(-74.02, 40.71, 1e-5, 1e-5)), "deg"),
        (write_image("merc", 320, 260, CRS.from_epsg(3857),
                     from_origin(-8238000, 4970000, 0.6, 0.6)), "merc"),
        (write_image("plain", 300, 240), "plain"),
    ]
    try:
        local = CRS.from_wkt('LOCAL_CS["site grid",LOCAL_DATUM["site",0],'
                             'UNIT["metre",1],AXIS["X",EAST],'
                             'AXIS["Y",NORTH]]')
        made.append((write_image("site", 300, 300, local,
                                 from_origin(1000, 2000, 0.5, 0.5)), "site"))
    except Exception as exc:  # noqa: BLE001
        print(f"no site-grid image: {exc}")
    made.append((str(FOLDER / "gone.tif").replace("\\", "/"), "gone"))
    return made


def geo_record(path):
    """The georeferencing as OrientationEditor._geo_info reads it."""
    try:
        with rasterio.open(path) as src:
            crs = src.crs if crs_has_ground(src.crs) else None
            out = {"path": path, "readable": True, "width": src.width,
                   "height": src.height, "affine": None, "epsg": None,
                   "wkt": ""}
            if crs is not None:
                t = src.transform
                out["affine"] = [t.a, t.b, t.c, t.d, t.e, t.f]
                epsg = crs.to_epsg()
                if epsg is not None:
                    out["epsg"] = epsg
                else:
                    out["wkt"] = crs.to_wkt()
            return out
    except Exception:  # noqa: BLE001
        return {"path": path, "readable": False, "width": 0, "height": 0,
                "affine": None, "epsg": None, "wkt": ""}


def ground(path, x, y):
    """The label's lon and lat, as the main window gives an entry."""
    try:
        with rasterio.open(path) as src:
            if not crs_has_ground(src.crs):
                return None, None
            px, py = src.transform * (x, y)
            to = Transformer.from_crs(src.crs, "EPSG:4326", always_xy=True)
            lon, lat = to.transform(px, py)
            return lon, lat
    except Exception:  # noqa: BLE001
        return None, None


def make_entries(rng, made, geo):
    entries = []
    objects = []
    for label_id in rng.sample(range(1, 200), rng.randint(6, 14)):
        path, name = rng.choice(made)
        info = geo[path]
        width = info["width"] or 300
        height = info["height"] or 300
        x = float(rng.randint(0, width - 1)) + rng.choice([0.0, 0.5])
        y = float(rng.randint(0, height - 1)) + rng.choice([0.0, 0.25])
        if objects and rng.random() < 0.6:
            object_id = rng.choice(objects)
        else:
            object_id = "%08x" % rng.getrandbits(32)
            objects.append(object_id)
        lon, lat = ground(path, x, y)
        rad = rng.choice([None, None, 0.75, -2.0])
        entries.append({
            "label_id": label_id, "image_path": path, "image_name": name,
            "group": "", "pixel_x": x, "pixel_y": y,
            "class_name": rng.choice(CLASSES), "linked": False,
            "object_id": object_id, "group_id": rng.choice(["", "", "G-1"]),
            "description": rng.choice(["", "", "  wake  "]),
            "lon": lon, "lat": lat,
            "orientation_px_rad": rad,
            "orientation_deg": None if rad is None else rng.choice([None, 33.5]),
            "orientation_derived": rad is not None and rng.random() < 0.4,
            "confidence": rng.choice([0, 0, 2, 5]),
            "review": rng.choice(["", "", "accepted", "recheck"]),
            "length_m": rng.choice([None, None, 12.5]),
            "width_m": rng.choice([None, None, 3.25]),
            "masks": [{"name": "hull"}] * rng.choice([0, 0, 1, 2]),
            "image_size": None,
        })
    counts = {}
    for entry in entries:
        counts[entry["object_id"]] = counts.get(entry["object_id"], 0) + 1
    for entry in entries:
        entry["linked"] = counts[entry["object_id"]] > 1
    return entries


def compact(entry):
    """An entry as the fixture holds it: empty fields left out."""
    out = {}
    for key, value in entry.items():
        if key == "masks":
            if value:
                out[key] = len(value)
            continue
        if value in ("", None, False, 0) and key not in ("pixel_x",
                                                           "pixel_y"):
            continue
        out[key] = value
    return out


def fields(entry):
    return [entry.get(key) for key in FIELDS]


def state(editor, events, last_fields):
    sections = editor.section_objects
    canvas = editor.masks.canvas
    notes = sections["notes"].panel
    orient = sections["orientation"].panel
    size = sections["size"].panel
    conf = sections["confidence"].panel
    review = sections["review"].panel
    arrow = canvas.arrow()
    changed = {}
    for e in editor.strip.entries:
        now = fields(e)
        if last_fields.get(e["label_id"]) != now:
            last_fields[e["label_id"]] = now
            changed[str(e["label_id"])] = now
    frame = editor.masks._frame
    out = {
        "current": editor.strip._current_id,
        "corner": [int(frame[0]), int(frame[1])] if frame else [0, 0],
        "events": list(events),
        "notes": [notes.description_edit.toPlainText(),
                  notes.group_edit.text(),
                  notes.description_edit.isEnabled()],
        "orientation": [orient.readout_text(),
                        orient.clear_button.isEnabled()],
        "size": [size.buttons["length"].text(), size.buttons["width"].text(),
                 size.target(), size.live_label.text(),
                 size.note_label.text(), size.clear_button.isEnabled(),
                 size.buttons["length"].isEnabled()],
        "lines": [list(line) for line in canvas.measure_lines()],
        "confidence": [conf.value(), conf.buttons[1].isEnabled(),
                       conf.clear_button.isEnabled()],
        "review": [review.state.text(), review.clear_button.isEnabled(),
                   review.remove_button.isEnabled()],
        "arrow": (None if arrow is None or arrow[0] is None else
                  [arrow[0], arrow[1] == DERIVED_COLOR,
                   arrow[2][0], arrow[2][1]]),
        "fields": changed,
    }
    # The list as the sections' edits leave it: its rows, their captions,
    # the Show counts and the line under it - only when they changed.
    strip = editor.strip
    listed = {
        "rows": [strip.list_widget.item(r).data(strip.ID_ROLE)
                 for r in range(strip.list_widget.count())],
        "captions": [strip.list_widget.item(r).text()
                     for r in range(strip.list_widget.count())],
        "filter_texts": [strip.filter_combo.itemText(i)
                         for i in range(strip.filter_combo.count())],
        "message": strip.message(),
    }
    if last_fields.get("list") != listed:
        last_fields["list"] = listed
        out["list"] = listed
    events.clear()
    return out


def session(seed, made, geo, empty_run=False):
    """``empty_run``: nothing rated, and Show on "Rated" - an empty list,
    nothing in hand, for every section to be asked of all the same."""
    rng = random.Random(seed)
    editor = _window.SnippetEditor()
    events = []
    editor.orientation_changed.connect(
        lambda i, r, d, derived: events.append(["orientation", [i], [r, d, derived]]))
    editor.size_changed.connect(
        lambda i, l, w: events.append(["size", [i], [l, w]]))
    editor.confidence_changed.connect(
        lambda i, v: events.append(["confidence", [i], v]))
    editor.confidences_changed.connect(
        lambda ids, v: events.append(["confidences", list(ids), v]))
    editor.review_changed.connect(
        lambda i, s: events.append(["review", [i], s]))
    editor.reviews_changed.connect(
        lambda ids, s: events.append(["reviews", list(ids), s]))
    editor.remove_requested.connect(
        lambda i: events.append(["remove", [i], None]))
    editor.description_changed.connect(
        lambda i, t: events.append(["description", [i], t]))
    editor.group_id_changed.connect(
        lambda i, t: events.append(["group_id", [i], t]))
    review_section = editor.section_objects["review"]
    answers = []
    questions = []

    def confirm(text):
        questions.append(text)
        return answers.pop(0)

    review_section._confirm_remove = confirm
    steps = []
    last_fields = {}

    def record(step):
        step["state"] = state(editor, events, last_fields)
        steps.append(step)

    entries = make_entries(rng, made, geo)
    if empty_run:
        for entry in entries:
            entry["confidence"] = 0
    editor.set_labels(entries)
    # "Apply size to linked labels" starts as the user's setting left it -
    # by an earlier session of this run, here.
    record({"op": "labels", "entries": [compact(e) for e in entries],
            "size_linked":
                editor.section_objects["size"].panel.linked_check.isChecked()})
    if empty_run:
        worklist = editor.section_objects["confidence"].worklist
        mode = 2 + 2 * editor.strip._worklists.index(worklist)
        editor.strip.set_filter_mode(mode)
        assert editor.strip._current_id is None, "the list is not empty"
        record({"op": "filter", "mode": mode})

    canvas = editor.masks.canvas
    sections = editor.section_objects
    for _ in range(70):
        roll = rng.random()
        current = editor.strip._current_id
        ids = [e["label_id"] for e in editor.strip.entries]
        if roll < 0.10:
            label_id = rng.choice(ids)
            result = editor.strip.select(label_id)
            record({"op": "select", "label_id": label_id, "result": bool(result)})
        elif roll < 0.13:
            delta = rng.choice([1, -1])
            editor.strip.cycle(delta)
            record({"op": "step", "delta": delta})
        elif roll < 0.18:
            text = rng.choice(["", "a note", "  spaced  ", "x\ny", "wake"])
            edit = sections["notes"].panel.description_edit
            edit.setPlainText(text)
            edit.document().setModified(True)
            record({"op": "type_description", "text": text})
        elif roll < 0.21:
            text = rng.choice(["", "G-2", " G-1 "])
            edit = sections["notes"].panel.group_edit
            edit.setText(text)
            edit.setModified(True)
            record({"op": "type_group", "text": text})
        elif roll < 0.25:
            which = rng.choice(["description", "group"])
            if rng.random() < 0.3:
                sections["notes"]._fill()
                record({"op": "notes_escape", "which": which})
            if which == "description":
                sections["notes"]._store_description()
            else:
                sections["notes"]._store_group_id()
            record({"op": "notes_leave", "which": which})
        elif roll < 0.33:
            line = [rng.uniform(0, 224) for _ in range(4)]
            if rng.random() < 0.1:
                line[2], line[3] = line[0], line[1]
            canvas.vector_drawn.emit(*line)
            record({"op": "orient_single", "line": line})
        elif roll < 0.38:
            label_id = rng.choice(ids)
            line = [rng.uniform(0, 224) for _ in range(4)]
            editor.grid._on_vector_drawn(label_id, *line)
            record({"op": "orient_grid", "label_id": label_id, "line": line})
        elif roll < 0.41:
            if rng.random() < 0.5 or current is None:
                label_id = rng.choice(ids)
                editor.grid._on_clear(label_id)
                record({"op": "orient_clear", "label_id": label_id})
            else:
                canvas.orientation_clear_requested.emit()
                record({"op": "orient_clear_single"})
        elif roll < 0.43:
            on = rng.random() < 0.6
            editor.grid.propagate_check.setChecked(on)
            record({"op": "propagate", "on": on})
        elif roll < 0.52:
            line = [rng.uniform(0, 224) for _ in range(4)]
            if rng.random() < 0.3:
                canvas.measure_moved.emit(*line)
                record({"op": "measure_moved", "line": line})
            else:
                canvas.measure_drawn.emit(*line)
                record({"op": "measure_drawn", "line": line})
        elif roll < 0.55:
            canvas.measure_clear_requested.emit()
            record({"op": "measure_clear"})
        elif roll < 0.58:
            key = rng.choice(["L", "W"])
            result = sections["size"].key_pressed(getattr(Qt, f"Key_{key}"))
            record({"op": "size_key", "key": key, "result": bool(result)})
        elif roll < 0.60:
            on = rng.random() < 0.6
            sections["size"].panel.linked_check.setChecked(on)
            record({"op": "size_linked", "on": on})
        elif roll < 0.68:
            if rng.random() < 0.5:
                value = rng.randint(0, 5)
                sections["confidence"].rate(value)
                record({"op": "rate", "value": value})
            else:
                key = rng.choice("0123456")
                result = sections["confidence"].key_pressed(
                    getattr(Qt, f"Key_{key}"))
                record({"op": "confidence_key", "key": key,
                        "result": bool(result)})
        elif roll < 0.70:
            on = rng.random() < 0.5
            sections["confidence"].panel.advance_check.setChecked(on)
            record({"op": "confidence_advance", "on": on})
        elif roll < 0.78:
            if rng.random() < 0.4:
                status = rng.choice(["", "accepted", "rejected", "recheck",
                                     "bogus"])
                sections["review"].mark(status)
                record({"op": "mark", "status": status})
            else:
                key = rng.choice(["A", "X", "F", "Q", "Delete"])
                answer = rng.random() < 0.5
                answers[:] = [answer]
                questions.clear()
                result = review_section.key_pressed(
                    getattr(Qt, f"Key_{key}"))
                record({"op": "review_key", "key": key, "answer": answer,
                        "result": bool(result),
                        "question": questions[0] if questions else None})
        elif roll < 0.80:
            on = rng.random() < 0.6
            review_section.panel.advance_check.setChecked(on)
            record({"op": "review_advance", "on": on})
        elif roll < 0.84:
            on = rng.random() < 0.5
            editor.strip.set_one_per_object(on)
            record({"op": "one_per_object", "on": on})
        elif roll < 0.90:
            key = rng.choice(["orientation", "size", "confidence", "review",
                              "notes"])
            on = rng.random() < 0.6
            editor.sections[key].set_on(on)
            record({"op": "section", "key": key, "on": on})
        elif roll < 0.94:
            # The Show filter: a list that can come out empty.
            mode = rng.randrange(editor.strip.filter_combo.count())
            editor.strip.set_filter_mode(mode)
            record({"op": "filter", "mode": mode})
        else:
            # A key as the window hands it on: to the sections switched
            # on, in their order, until one takes it (_take_key's end).
            key = rng.choice(["L", "W", "0", "3", "5", "A", "X", "F",
                              "Delete", "Q"])
            answer = rng.random() < 0.5
            answers[:] = [answer]
            questions.clear()
            taken = False
            for name in editor.sections_on():
                if sections[name].key_pressed(getattr(Qt, f"Key_{key}")):
                    taken = True
                    break
            record({"op": "window_key", "key": key, "answer": answer,
                    "result": taken,
                    "question": questions[0] if questions else None})
    editor.deleteLater()
    _app.processEvents()
    return {"seed": seed, "steps": steps}


def main():
    made = images()
    geo = {path: geo_record(path) for path, _name in made}
    sessions = [session(seed, made, geo) for seed in range(40)]
    sessions += [session(seed, made, geo, empty_run=True)
                 for seed in range(40, 45)]
    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / "sessions.json"
    text = json.dumps({"images": list(geo.values()), "sessions": sessions},
                      ensure_ascii=False, separators=(",", ":"))
    # The images were written to a folder of the moment: the fixture names
    # them where no run will find them, which the C++ test does not need.
    text = text.replace(str(FOLDER).replace("\\", "/"), "C:/imagery")
    path.write_text(text, encoding="utf-8")
    steps = sum(len(s["steps"]) for s in sessions)
    print(f"wrote {path} ({len(sessions)} sessions, {steps} steps, "
          f"{path.stat().st_size // 1024} KB)")


if __name__ == "__main__":
    main()
