"""Expected behaviour of the Snippet Editor's Single view, from the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_single_view_fixtures.py

It writes tests/fixtures/single_view/cases.json. The file is committed, so
a C++ test run needs no Python.

Three parts:

* sessions: the Python app's own MaskPaintCanvas
  (app/snippet_editor/single_view.py) in a QScrollArea, as the MaskEditor
  holds it, offscreen, through random steps - snippets of many sizes with
  the label's point here and there, the wheel in and out at a point, a
  zoom with no point, Fit, the scroll bars moved by hand, a Shift-drag
  pan, the view centred on a point, a context frame. After every step:
  the scale, whether it is kept, the scroll bars and their range, where
  the canvas sits in the viewport, what is owed, and what a few canvas
  points are in the snippet (and whether they are on its frame). The
  scroll bars are always on, so the viewport keeps its size.
* adjust: apply_display_adjust on random pictures at random brightness
  and contrast.
* frames: the MaskEditor's _snippet_frame_in_crop, and display_scale.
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
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

import numpy as np                                              # noqa: E402
from PyQt5.QtCore import QPoint, Qt                             # noqa: E402
from PyQt5.QtWidgets import QApplication, QScrollArea          # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv[:1])

from app.snippet_editor import single_view as sv                 # noqa: E402
from app.snippet_editor.mask_section import MaskEditor            # noqa: E402
from app.snippets import snippet_frame                            # noqa: E402

OUT = CPP / "tests" / "fixtures" / "single_view"
VIEWPORT = (400, 300)


def make_area():
    canvas = sv.MaskPaintCanvas()
    area = QScrollArea()
    area.setWidget(canvas)
    area.setWidgetResizable(False)
    area.setAlignment(Qt.AlignCenter)
    area.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOn)
    area.setVerticalScrollBarPolicy(Qt.ScrollBarAlwaysOn)
    area.show()
    # The viewport this size, whatever the scroll bars and frame take.
    view = area.viewport()
    area.resize(VIEWPORT[0] + area.width() - view.width(),
                VIEWPORT[1] + area.height() - view.height())
    _app.processEvents()
    assert (view.width(), view.height()) == VIEWPORT, (view.width(),
                                                       view.height())
    return canvas, area


def state(canvas, area, probes):
    h, v = area.horizontalScrollBar(), area.verticalScrollBar()
    points = []
    for x, y in probes:
        mx, my = canvas._to_mask_point(QPoint(x, y))
        points.append([x / canvas._scale, y / canvas._scale, mx, my,
                       canvas._in_frame(QPoint(x, y))])
    return {
        "scale": canvas._scale,
        "kept": canvas.zoom_kept(),
        "scroll": [h.value(), v.value()],
        "max": [h.maximum(), v.maximum()],
        "canvas": [canvas.width(), canvas.height()],
        "at": [canvas.pos().x(), canvas.pos().y()],
        "owed": list(canvas._view_owed),
        "points": points,
        "arrow": canvas.arrow_half_px(),
    }


def session(seed):
    rng = random.Random(seed)
    canvas, area = make_area()
    steps = []

    def record(step):
        probes = [(rng.randrange(0, max(1, canvas.width())),
                   rng.randrange(0, max(1, canvas.height())))
                  for _ in range(3)]
        step["probes"] = probes
        step["state"] = state(canvas, area, probes)
        steps.append(step)

    def new_snippet():
        side = rng.choice([16, 32, 64, 100, 224, 224, 224, 300, 512, 700,
                           1024, 2048])
        w = side if rng.random() < 0.8 else rng.randrange(16, side + 1)
        h = side if rng.random() < 0.8 else rng.randrange(16, side + 1)
        if rng.random() < 0.1:
            focus = None
        elif rng.random() < 0.6:
            focus = [w / 2.0, h / 2.0]
        else:
            focus = [round(rng.uniform(0, w), 3), round(rng.uniform(0, h), 3)]
        canvas.set_snippet(None, w, h, None if focus is None else tuple(focus))
        record({"op": "snippet", "w": w, "h": h, "focus": focus})

    new_snippet()
    for _ in range(60):
        roll = rng.random()
        if roll < 0.15:
            new_snippet()
        elif roll < 0.40:
            x = rng.randrange(0, max(1, canvas.width()))
            y = rng.randrange(0, max(1, canvas.height()))
            zoom_in = rng.random() < 0.6
            factor = 1.25 if zoom_in else 1 / 1.25
            canvas.set_zoom(canvas._scale * factor, anchor=QPoint(x, y))
            record({"op": "wheel", "in": zoom_in, "x": x, "y": y})
        elif roll < 0.45:
            scale = rng.choice([0.1, 0.5, 1.0, 3.0, 7.7, 40.0])
            canvas.set_zoom(scale)
            record({"op": "zoom", "scale": scale})
        elif roll < 0.52:
            canvas.reset_zoom()
            record({"op": "fit"})
        elif roll < 0.62:
            h, v = area.horizontalScrollBar(), area.verticalScrollBar()
            x = rng.randrange(-20, h.maximum() + 21)
            y = rng.randrange(-20, v.maximum() + 21)
            h.setValue(x)
            v.setValue(y)
            canvas.view_moved()
            record({"op": "scroll", "x": x, "y": y})
        elif roll < 0.72:
            dx, dy = rng.randrange(-150, 151), rng.randrange(-150, 151)
            h, v = area.horizontalScrollBar(), area.verticalScrollBar()
            h.setValue(h.value() - dx)
            v.setValue(v.value() - dy)
            canvas.view_moved()
            record({"op": "pan", "dx": dx, "dy": dy})
        elif roll < 0.82:
            x = round(rng.uniform(0, canvas._w), 2)
            y = round(rng.uniform(0, canvas._h), 2)
            canvas.centre_on(x, y)
            record({"op": "centre", "x": x, "y": y})
        else:
            if rng.random() < 0.25:
                frame = None
            else:
                fw = rng.randrange(1, canvas._w + 1)
                fh = rng.randrange(1, canvas._h + 1)
                frame = [rng.randrange(0, canvas._w - fw + 1),
                         rng.randrange(0, canvas._h - fh + 1), fw, fh]
            canvas.set_frame(None if frame is None else tuple(frame))
            record({"op": "frame", "frame": frame})
    area.deleteLater()
    _app.processEvents()
    return {"seed": seed, "steps": steps}


def adjust_cases():
    rng = np.random.default_rng(7)
    cases = []
    values = [0, 1, -1, 50, -50, 100, -100, 37, -63, 99, -99, 13, -7]
    for i in range(80):
        w, h = int(rng.integers(1, 9)), int(rng.integers(1, 9))
        rgb = rng.integers(0, 256, size=(h, w, 3), dtype=np.uint8)
        if i % 5 == 0:
            rgb[0, 0] = (0, 128, 255)
        b = values[i % len(values)] if i < 26 else int(rng.integers(-100, 101))
        c = values[(i * 7) % len(values)] if i < 26 else int(
            rng.integers(-100, 101))
        out = sv.apply_display_adjust(rgb, b, c)
        cases.append({"w": w, "h": h, "rgb": rgb.reshape(-1).tolist(),
                      "brightness": b, "contrast": c,
                      "out": np.asarray(out).reshape(-1).tolist()})
    return cases


class _Entry:
    pass


def frame_cases():
    rng = random.Random(11)
    out = []
    editor = MaskEditor.__new__(MaskEditor)
    for _ in range(300):
        img_w = rng.choice([10, 100, 224, 500, 3000, rng.randrange(1, 5000)])
        img_h = rng.choice([10, 100, 224, 500, 3000, rng.randrange(1, 5000)])
        px = round(rng.uniform(-20, img_w + 20), 2)
        py = round(rng.uniform(-20, img_h + 20), 2)
        size = rng.choice([16, 64, 224, 300, 1024])
        factor = rng.choice([1, 2, 3, 4])
        shown = min(size * factor, 2048) if factor > 1 else size
        # The window read: the file's (snippet_frame at the size shown)
        # - or, now and then, one another size of file gave.
        if rng.random() < 0.8:
            window = snippet_frame(px, py, shown, img_w, img_h)
        else:
            ww, wh = rng.randrange(1, shown + 1), rng.randrange(1, shown + 1)
            window = (rng.randrange(0, img_w), rng.randrange(0, img_h), ww, wh)
        editor._frame = tuple(window)
        editor._dims_for = lambda entry, d=(img_w, img_h): d
        got = editor._snippet_frame_in_crop(
            {"pixel_x": px, "pixel_y": py}, size)
        out.append({"px": px, "py": py, "size": size, "image": [img_w, img_h],
                    "window": list(window), "frame": list(got)})
    scales = {str(s): sv.display_scale(s) for s in
              [0, 1, 16, 32, 100, 111, 112, 113, 149, 150, 224, 225, 448,
               449, 512, 2048]}
    return out, scales


def main():
    sessions = [session(seed) for seed in range(40)]
    frames, scales = frame_cases()
    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / "cases.json"
    path.write_text(json.dumps({"viewport": VIEWPORT, "sessions": sessions,
                                "adjust": adjust_cases(), "frames": frames,
                                "scales": scales},
                               separators=(",", ":")), encoding="utf-8")
    steps = sum(len(s["steps"]) for s in sessions)
    print(f"wrote {path} ({len(sessions)} sessions, {steps} steps, "
          f"{path.stat().st_size // 1024} KB)")


if __name__ == "__main__":
    main()
