"""Expected results for core/masks, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_masks_fixtures.py

It writes tests/fixtures/masks/cases.json: for every public function of
app/masks.py that core/mask_shift does not already cover, inputs - random
masks of several densities and sizes, made-up edge cases - and what the
Python app answered, or null where it raised (with the error, for a reader
of the file).

How things are written down, so the C++ test reads them without trusting
the code under test:

- a window (a bool array) as {"w", "h", "bits"}: its pixels row-major,
  packed eight to a byte with the first pixel in the top bit (numpy's
  packbits), in hexadecimal;
- bytes (display pixels, pixel differences) in hexadecimal;
- a float that must arrive exactly - polygon corners, statistics - as the
  sixteen hexadecimal digits of its 64 bits;
- a raw window for the statistics as a recipe: a seed for splitmix64 and
  how to turn its numbers into values (and, for some, a rectangle raised
  above the rest: an object standing out of its background). The test
  makes the same window from it, so large windows cost a few bytes here.
  window_totals' strips are written out whole, every number exact.
"""
import json
import math
import os
import random
import struct
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app, beside it - or beside the checkout a helper worktree
# (.worktrees/<name>) belongs to.
ROOT = next(folder / "python" for folder in CPP.parents
            if (folder / "python" / "app" / "masks.py").is_file())
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402

from app import masks as M                                  # noqa: E402

OUT = CPP / "tests" / "fixtures" / "masks"
OUT.mkdir(parents=True, exist_ok=True)

rng = random.Random(20261208)
np_rng = np.random.default_rng(20261208)

cases = {key: [] for key in (
    "encode", "decode", "mask_entry", "full_image_entry", "prepare",
    "entry_array", "entry_in_window", "merged", "flood", "pixel_difference",
    "similar_region", "grow", "shrink", "pieces", "remove_specks",
    "fill_enclosed", "polygon", "statistics")}
images = {}         # display pixels the Wand cases share, by name
arrays = {}         # the same, as the arrays Python was given


def answer(function, *args, **kwargs):
    try:
        return function(*args, **kwargs), None
    except Exception as error:      # noqa: BLE001 - whatever it raises
        return None, f"{type(error).__name__}: {error}"


def bits(mask):
    mask = np.asarray(mask, dtype=bool)
    return {"w": int(mask.shape[1]), "h": int(mask.shape[0]),
            "bits": np.packbits(mask.ravel()).tobytes().hex()}


def hexf(value):
    return struct.pack(">d", float(value)).hex()


# -- masks to work on ----------------------------------------------------------

def noise(h, w, density):
    return np_rng.random((h, w)) < density


def blobs(h, w, count=None):
    """Discs and rectangles dropped at random: masks with real pieces,
    holes and outlines."""
    mask = np.zeros((h, w), dtype=bool)
    if h == 0 or w == 0:
        return mask
    yy, xx = np.mgrid[0:h, 0:w]
    for _ in range(count if count is not None else rng.randint(1, 6)):
        if rng.random() < 0.5:
            cy, cx = rng.uniform(-2, h + 2), rng.uniform(-2, w + 2)
            r = rng.uniform(0.5, max(1.0, min(h, w) / 2.5))
            mask |= (yy - cy) ** 2 + (xx - cx) ** 2 <= r * r
        else:
            y0, x0 = rng.randint(-2, h), rng.randint(-2, w)
            mask[max(0, y0):max(0, y0 + rng.randint(1, h // 2 + 2)),
                 max(0, x0):max(0, x0 + rng.randint(1, w // 2 + 2))] = True
    return mask


def outline(h, w, gap=False, thick=1, diagonal_only=False):
    """A closed outline (rectangle or diamond), with a gap if asked."""
    mask = np.zeros((h, w), dtype=bool)
    if rng.random() < 0.5 and not diagonal_only:
        y0, x0 = rng.randint(0, max(0, h // 3)), rng.randint(0, max(0, w // 3))
        y1 = rng.randint(min(h - 1, y0 + 3), h - 1) if h > y0 + 3 else h - 1
        x1 = rng.randint(min(w - 1, x0 + 3), w - 1) if w > x0 + 3 else w - 1
        for t in range(thick):
            mask[y0 + t, x0:x1 + 1] = True
            mask[y1 - t, x0:x1 + 1] = True
            mask[y0:y1 + 1, x0 + t] = True
            mask[y0:y1 + 1, x1 - t] = True
    else:
        # A diamond drawn pixel by pixel: its pixels touch corner to corner.
        cy, cx = h // 2, w // 2
        r = max(1, min(h, w) // 2 - 1)
        for k in range(r + 1):
            for (y, x) in ((cy - r + k, cx + k), (cy + k, cx + r - k),
                           (cy + r - k, cx - k), (cy - k, cx - r + k)):
                if 0 <= y < h and 0 <= x < w:
                    mask[y, x] = True
    if gap:
        ys, xs = np.nonzero(mask)
        if len(ys):
            i = rng.randrange(len(ys))
            mask[max(0, ys[i] - thick):ys[i] + thick + 1,
                 max(0, xs[i] - thick):xs[i] + thick + 1] = False
    return mask


def strokes(h, w):
    """Thin slanting lines: one piece each, though their pixels touch only
    at the corners."""
    mask = np.zeros((h, w), dtype=bool)
    for _ in range(rng.randint(1, 4)):
        y, x = rng.randrange(max(1, h)), rng.randrange(max(1, w))
        dy, dx = rng.choice((-1, 1)), rng.choice((-1, 1))
        for _ in range(rng.randint(2, max(3, min(h, w)))):
            if 0 <= y < h and 0 <= x < w:
                mask[y, x] = True
            y, x = y + dy, x + dx
    return mask


def random_mask(h, w):
    kind = rng.random()
    if kind < 0.35:
        return noise(h, w, rng.choice((0.0, 0.05, 0.2, 0.5, 0.8, 0.97, 1.0)))
    if kind < 0.7:
        return blobs(h, w)
    if kind < 0.85:
        return strokes(h, w)
    return outline(h, w, gap=rng.random() < 0.4) if h >= 3 and w >= 3 \
        else noise(h, w, 0.5)


def random_size(small=1, large=40):
    return rng.randint(small, large), rng.randint(small, large)


SHAPES = [(0, 0), (0, 5), (5, 0), (1, 1), (1, 9), (9, 1), (2, 2), (3, 7)]


def edge_masks():
    """Empty, full, one pixel, one row, one column."""
    out = []
    for h, w in SHAPES:
        out.append((f"{h}x{w} empty", np.zeros((h, w), dtype=bool)))
        out.append((f"{h}x{w} full", np.ones((h, w), dtype=bool)))
    one = np.zeros((5, 6), dtype=bool)
    one[2, 3] = True
    out.append(("one pixel in the middle", one))
    corner = np.zeros((5, 6), dtype=bool)
    corner[0, 0] = corner[4, 5] = True
    out.append(("two corners", corner))
    checker = (np.indices((7, 8)).sum(axis=0) % 2).astype(bool)
    out.append(("a checkerboard", checker))
    out.append(("its inverse", ~checker))
    return out


# -- encode / decode / entries ------------------------------------------------

def add_encode(name, mask):
    cases["encode"].append({"name": name, "mask": bits(mask),
                            "runs": M.encode_rle(mask)})


def add_decode(name, runs, width, height):
    result, error = answer(M.decode_rle, runs, width, height)
    cases["decode"].append({"name": name, "runs": runs, "width": width,
                            "height": height,
                            "expected": None if result is None
                            else bits(result), "error": error})


for name, mask in edge_masks():
    add_encode(name, mask)
    runs = M.encode_rle(mask)
    add_decode(name, runs, mask.shape[1], mask.shape[0])
for n in range(120):
    h, w = random_size(1, 30)
    mask = random_mask(h, w)
    add_encode(f"random {n}", mask)
    add_decode(f"random {n}", M.encode_rle(mask), w, h)

# Runs that lie, and sizes that are not sizes.
add_decode("a negative run that still sums right", [3, -2, 5], 2, 3)
add_decode("a negative run", [-1, 7], 2, 3)
add_decode("a run of -1 after others that still sums right", [4, -1, 3],
           2, 3)
add_decode("a run of -1 last", [2, 5, -1], 2, 3)
add_decode("runs short of the window", [2, 2], 2, 3)
add_decode("runs past the window", [2, 2, 3], 2, 3)
add_decode("no runs for a window of pixels", [], 2, 3)
add_decode("no runs for a window of none", [], 0, 3)
add_decode("no runs for a window of no rows", [], 4, 0)
add_decode("zero runs for nothing", [0, 0], 0, 5)
add_decode("trailing zero runs", [2, 4, 0, 0], 2, 3)
add_decode("zero-length runs inside", [1, 0, 0, 2, 3], 2, 3)
add_decode("a first run of nothing", [0, 6], 2, 3)
add_decode("a negative width", [6], -2, -3)
add_decode("a negative width of no pixels", [], -1, 0)
add_decode("a negative height of no pixels", [], 0, -1)
add_decode("a negative width, runs short", [], -2, 3)
add_decode("one pixel set", [0, 1], 1, 1)
add_decode("one pixel clear", [1], 1, 1)
add_decode("a long run", [0, 4096], 64, 64)


def add_mask_entry(name, label, x0, y0, mask):
    cases["mask_entry"].append({"name": name, "label": label, "x0": x0,
                                "y0": y0, "mask": bits(mask),
                                "expected": M.mask_entry(label, x0, y0,
                                                         mask)})


def add_full(name, label, x0, y0, mask, iw, ih):
    cases["full_image_entry"].append({
        "name": name, "label": label, "x0": x0, "y0": y0, "mask": bits(mask),
        "image_width": iw, "image_height": ih,
        "expected": M.full_image_entry(label, x0, y0, mask, iw, ih)})


for name, mask in edge_masks():
    add_mask_entry(name, "m", 3, -2, mask)
    add_full(name, "hull", 2, 1, mask, 12, 9)
add_mask_entry("a name of another script", "Ölschlamm ☂", 0, 0,
               np.ones((2, 2), bool))
add_full("a name of another script", "Ölschlamm ☂", 0, 0,
         np.ones((2, 2), bool), 3, 3)
for n in range(60):
    h, w = random_size(1, 20)
    mask = random_mask(h, w)
    x0, y0 = rng.randint(-25, 40), rng.randint(-25, 40)
    add_mask_entry(f"random {n}", "m", x0, y0, mask)
    iw, ih = rng.randint(0, 50), rng.randint(0, 45)
    add_full(f"random {n}", "m", x0, y0, mask, iw, ih)
add_full("a window as large as the image", "m", 0, 0,
         blobs(30, 40), 40, 30)
add_full("a survey image", "hull", 12040, 9000, blobs(30, 30), 30000, 24000)
add_full("a window wholly off the image", "m", 50, 50,
         np.ones((3, 3), bool), 40, 30)
add_full("an image of no size", "m", 0, 0, np.ones((3, 3), bool), 0, 0)
add_full("an image of negative size", "m", 0, 0, np.ones((3, 3), bool),
         -3, 2)


# -- prepare / entry_array / entry_in_window ---------------------------------

def add_prepare(name, entry):
    result, error = answer(M.prepare_entry, entry)
    expected = None
    if result is not None:
        box = result["_bbox"]
        expected = {"x0": int(result["x0"]), "y0": int(result["y0"]),
                    "width": int(result["width"]),
                    "height": int(result["height"]),
                    "runs": result["_runs"],
                    "box": None if box is None else list(box)}
    cases["prepare"].append({"name": name, "entry": entry,
                             "expected": expected, "error": error})


def add_array(name, entry):
    result, error = answer(M.entry_array, entry)
    cases["entry_array"].append({"name": name, "entry": entry,
                                 "expected": None if result is None
                                 else bits(result), "error": error})


def add_window(name, entry, x0, y0, width, height):
    for prepared in (False, True):
        given = entry
        if prepared:
            given, error = answer(M.prepare_entry, entry)
            if given is None:
                continue                # the prepare case says it raised
        result, error = answer(M.entry_in_window, given, x0, y0, width,
                               height)
        cases["entry_in_window"].append({
            "name": name, "entry": entry, "prepared": prepared, "x0": x0,
            "y0": y0, "width": width, "height": height,
            "expected": None if result is None else bits(result),
            "error": error})


def random_entry(max_image=(120, 90), window=24):
    """A mask painted in a window of an image: anchored to the whole image
    (4.0) or to its window (3.9), which may hang off the image."""
    iw, ih = rng.randint(1, max_image[0]), rng.randint(1, max_image[1])
    h, w = random_size(1, window)
    x0, y0 = rng.randint(-6, iw + 2), rng.randint(-6, ih + 2)
    mask = random_mask(h, w)
    if rng.random() < 0.6:
        return M.full_image_entry("m", x0, y0, mask, iw, ih), iw, ih
    return M.mask_entry("m", x0, y0, mask), iw, ih


def random_window(entry, iw, ih):
    """A window that falls inside the mask's box, across its edge, or well
    away from it."""
    kind = rng.random()
    w, h = rng.randint(0, 30), rng.randint(0, 30)
    prepared = M.prepare_entry(entry)
    box = prepared["_bbox"]
    if box is not None and kind < 0.7:
        row0, row1, col0, col1 = box
        x0 = rng.randint(col0 - w - 2, col1 + 2)
        y0 = rng.randint(row0 - h - 2, row1 + 2)
    else:
        x0, y0 = rng.randint(-40, iw + 40), rng.randint(-40, ih + 40)
    return x0, y0, w, h


SMALL = M.mask_entry("m", 9, 4, np.array([[0, 1, 1, 0, 0],
                                          [1, 1, 1, 1, 0],
                                          [0, 0, 1, 1, 1]], bool))
FULL = M.full_image_entry("hull", 5, 3, blobs(8, 9, 3), 20, 15)

for n in range(150):
    entry, iw, ih = random_entry()
    add_prepare(f"random {n}", entry)
    if n < 60:
        add_array(f"random {n}", entry)
    for k in range(2):
        x0, y0, w, h = random_window(entry, iw, ih)
        add_window(f"random {n}.{k}", entry, x0, y0, w, h)

survey = M.full_image_entry("hull", 12040, 9000, blobs(40, 40, 4), 30000,
                            24000)
whole = M.full_image_entry("m", 0, 0, np.ones((30, 40), bool), 40, 30)
huge = M.full_image_entry("m", 0, 0, np.ones((1, 1), bool), 60000, 60000)
huge_band = M.full_image_entry("m", 0, 59990, np.ones((3, 60000), bool),
                               60000, 60000)
for name, entry in (("a survey image of 720 million pixels", survey),
                    ("the whole image masked", whole),
                    ("3.6 billion pixels, the first set", huge),
                    ("3.6 billion pixels, rows near the end", huge_band)):
    add_prepare(name, entry)
for x0, y0, w, h in ((12030, 8990, 64, 64), (12050, 9010, 16, 16),
                     (0, 0, 32, 32), (29990, 23990, 10, 10),
                     (12039, 9000, 1, 40), (12079, 9039, 5, 5)):
    add_window(f"a survey image, window at {x0},{y0}", survey, x0, y0, w, h)
add_window("the whole image masked, inside", whole, 5, 5, 10, 10)
add_window("the whole image masked, overhanging", whole, -5, 25, 20, 10)
add_window("3.6 billion pixels, the first pixel", huge, -1, -1, 3, 3)
add_window("3.6 billion pixels, the far corner", huge, 59998, 59998, 4, 4)
add_window("3.6 billion pixels, across the band", huge_band, 59995, 59985,
           10, 10)
add_window("a window of no size", SMALL, 9, 4, 0, 0)
add_window("a window of no width", SMALL, 9, 4, 0, 3)
add_window("a window of negative width", SMALL, 9, 4, -1, 3)
add_window("a window of negative height", SMALL, 9, 4, 3, -2)
add_window("the window of the entry itself", SMALL, 9, 4, 5, 3)
add_window("one pixel of it", SMALL, 10, 4, 1, 1)
add_window("a window just right of it", SMALL, 14, 4, 5, 3)
add_window("a window just below it", SMALL, 9, 7, 5, 3)
add_window("a window just above it", SMALL, 9, 1, 5, 3)
add_window("a window just left of it", SMALL, 4, 4, 5, 3)
add_window("a window ending on its last column", SMALL, 0, 0, 14, 7)
add_window("a window ending on its first column", SMALL, 0, 0, 10, 7)
add_array("the small entry", SMALL)
add_array("the full entry", FULL)
add_prepare("the small entry", SMALL)
add_prepare("the full entry", FULL)
add_window("an entry with nothing set", M.mask_entry(
    "m", 2, 2, np.zeros((4, 4), bool)), 0, 0, 8, 8)
add_prepare("an entry with nothing set", M.mask_entry(
    "m", 2, 2, np.zeros((4, 4), bool)))
left = M.mask_entry("m", -10, 0, np.array([[0, 1, 0, 0, 0]], bool))
add_prepare("a window left of the image: so does the box", left)
add_window("a window left of the image", left, -12, 0, 4, 1)
add_window("left of the image, nothing near", left, -3, 0, 2, 1)

# How an entry may be spelled, and what is refused.
spelled = [
    ("the runs as the old array", dict(SMALL, rle=M.entry_runs(SMALL))),
    ("spaces, plus signs and empty places among the runs",
     dict(SMALL, rle=" 1, +2,,2,4 ,3,3")),
    ("an underscore inside a run", dict(SMALL, rle="1,2,2,4,3,0_3")),
    ("the window as text and fractions",
     dict(SMALL, x0="9", y0=4.0, width=" 5 ", height=3.9)),
    ("true and false for the window",
     {"name": "m", "x0": False, "y0": True, "width": True, "height": True,
      "rle": "0,1"}),
    ("a window of no width", {"name": "m", "x0": 4, "y0": 4, "width": 0,
                              "height": 5, "rle": ""}),
    ("a negative run", dict(SMALL, rle="1,-2,5,4,3,4")),
    ("a run of -1 late, the sum still right",
     dict(SMALL, rle="1,2,2,4,3,-1,4")),
    ("runs short of the window", dict(SMALL, rle="1,2,2")),
    ("runs past the window", dict(SMALL, rle="1,2,2,4,3,3,1")),
    ("a run that is not a number", dict(SMALL, rle="1,2,x,4,3,3")),
    ("a run with a fraction", dict(SMALL, rle="1,2.0,12")),
    ("runs that are a number", dict(SMALL, rle=15)),
    ("no rle", {k: v for k, v in SMALL.items() if k != "rle"}),
    ("no x0", {k: v for k, v in SMALL.items() if k != "x0"}),
    ("no y0", {k: v for k, v in SMALL.items() if k != "y0"}),
    ("no width", {k: v for k, v in SMALL.items() if k != "width"}),
    ("no height", {k: v for k, v in SMALL.items() if k != "height"}),
    ("no name", {k: v for k, v in SMALL.items() if k != "name"}),
    ("a width that is text", dict(SMALL, width="5")),
    ("a width that is a fraction", dict(SMALL, width=5.0)),
    ("a width that is null", dict(SMALL, width=None)),
    ("a negative width", dict(SMALL, width=-5)),
    ("the entry is a list", [1, 2, 3]),
    ("the entry is text", "hull"),
]
for runs in ("12", "0,12", "3,2,7", "1,1,1,1,1,1,1,1,1,1,1,1", "0,1,11",
             "11,1"):
    spelled.append((f"a window of negative size, runs {runs}",
                    {"name": "m", "x0": 5, "y0": 5, "width": -4,
                     "height": -3, "rle": runs}))
for name, entry in spelled:
    add_prepare(name, entry)
    add_array(name, entry)
    add_window(name, entry, 0, 0, 16, 10)
    add_window(name + ", a window round it", entry, 2, 0, 9, 9)


# -- merged_entry ----------------------------------------------------------------

def add_merged(name, label, x0, y0, layer, previous, image_size):
    result, error = answer(M.merged_entry, label, x0, y0, layer, previous,
                           image_size=image_size)
    cases["merged"].append({
        "name": name, "label": label, "x0": x0, "y0": y0,
        "layer": bits(layer), "previous": previous,
        "image_size": None if image_size is None else list(image_size),
        "expected": result, "error": error})


for n in range(160):
    iw, ih = rng.randint(1, 60), rng.randint(1, 50)
    kind = rng.random()
    if kind < 0.15:
        previous = None
    elif kind < 0.75:
        x0, y0 = rng.randint(-5, iw), rng.randint(-5, ih)
        previous = M.full_image_entry("m", x0, y0,
                                      random_mask(*random_size(1, 25)), iw, ih)
    else:
        previous = M.mask_entry("m", rng.randint(-5, iw), rng.randint(-5, ih),
                                random_mask(*random_size(1, 20)))
    h, w = random_size(0, 20) if rng.random() < 0.1 else random_size(1, 20)
    place = rng.random()
    if place < 0.2:
        x0, y0 = 0, 0                               # at the image's corner
    elif place < 0.35:
        x0, y0 = iw - w, ih - h                     # at the far edges
    elif place < 0.5:
        x0, y0 = rng.randint(-w, 0), rng.randint(ih - h, ih)  # hanging off
    else:
        x0, y0 = rng.randint(-3, iw), rng.randint(-3, ih)
    layer = random_mask(h, w)
    image_size = (iw, ih) if rng.random() < 0.8 else None
    add_merged(f"random {n}", "m", x0, y0, layer, previous, image_size)

# Edits at the edges of what was stored.
band = M.full_image_entry("m", 0, 5, np.ones((3, 40), bool), 40, 30)
for x0, y0, w, h in ((0, 5, 40, 3), (10, 5, 5, 3), (10, 4, 5, 5),
                     (-3, 6, 6, 1), (37, 6, 6, 1), (0, 0, 40, 30),
                     (10, 7, 5, 1), (10, 8, 5, 4), (39, 7, 1, 1)):
    add_merged(f"an erasure at {x0},{y0} {w}x{h} across a band", "m", x0,
               y0, np.zeros((h, w), bool), band, (40, 30))
    add_merged(f"a fill at {x0},{y0} {w}x{h} beside a band", "m", x0, y0,
               np.ones((h, w), bool), band, (40, 30))
add_merged("nothing stored, the image size known", "m", 4, 4,
           blobs(6, 6), None, (20, 20))
add_merged("nothing stored, no image size", "m", 4, 4, blobs(6, 6), None,
           None)
add_merged("a window of no size", "m", 4, 4, np.zeros((0, 0), bool), FULL,
           (20, 15))
add_merged("a window of no width", "m", 4, 4, np.zeros((5, 0), bool), FULL,
           (20, 15))
add_merged("a survey image", "hull", 12030, 8990, blobs(64, 64, 5), survey,
           (30000, 24000))
add_merged("a survey image, erased", "hull", 12030, 8990,
           np.zeros((64, 64), bool), survey, (30000, 24000))
add_merged("3.6 billion pixels", "m", 59990, 59988, blobs(12, 12), huge_band,
           (60000, 60000))
add_merged("onto an image of no size", "m", 0, 0, np.ones((2, 2), bool),
           FULL, (0, 0))
add_merged("the stored entry lies", "m", 0, 0, np.ones((2, 2), bool),
           dict(FULL, rle="1,2,3"), (20, 15))
add_merged("the stored entry lies, no image size", "m", 0, 0,
           np.ones((2, 2), bool), dict(SMALL, rle="1,2,3"), None)
add_merged("the stored window as text, no image size", "m", 5, 5,
           np.ones((2, 2), bool), dict(SMALL, x0="9"), None)
add_merged("the stored window as a fraction, no image size", "m", 5, 5,
           np.ones((2, 2), bool), dict(SMALL, x0=9.5), None)
add_merged("the stored window as true, no image size", "m", 5, 5,
           np.ones((2, 2), bool),
           {"name": "m", "x0": True, "y0": 0, "width": 2, "height": True,
            "rle": "1,1"}, None)
add_merged("the stored size as text and fractions, no image size", "m", 5, 5,
           np.ones((2, 2), bool), dict(SMALL, width=" 5 ", height=3.9), None)
add_merged("the stored window as text that is no number, no image size",
           "m", 5, 5, np.ones((2, 2), bool), dict(SMALL, y0="four"), None)
add_merged("the stored window as text, the image size known", "m", 5, 5,
           np.ones((2, 2), bool), dict(SMALL, x0="9", y0=4.0), (20, 15))
add_merged("no x0 stored", "m", 5, 5, np.ones((2, 2), bool),
           {k: v for k, v in SMALL.items() if k != "x0"}, (20, 15))
add_merged("no x0 stored, no image size", "m", 5, 5, np.ones((2, 2), bool),
           {k: v for k, v in SMALL.items() if k != "x0"}, None)
add_merged("no rle stored", "m", 5, 5, np.ones((2, 2), bool),
           {k: v for k, v in SMALL.items() if k != "rle"}, (20, 15))
for runs in ("12", "3,2,7", "0,1,11", "11,1", "1,1,1,1,1,1,1,1,1,1,1,1"):
    add_merged(f"a stored window of negative size, runs {runs}", "m", 3, 2,
               blobs(4, 5), {"name": "m", "x0": 5, "y0": 5, "width": -4,
                             "height": -3, "rle": runs}, (12, 12))


# -- flood and the Wand ----------------------------------------------------------

def add_flood(name, seed, ground):
    for diagonal in (False, True):
        cases["flood"].append({
            "name": name, "seed": bits(seed), "ground": bits(ground),
            "diagonal": diagonal,
            "expected": bits(M.flood(seed, ground, diagonal=diagonal))})


for name, mask in edge_masks():
    add_flood(name + ", seeded everywhere", np.ones(mask.shape, bool), mask)
    add_flood(name + ", seeded nowhere", np.zeros(mask.shape, bool), mask)
for n in range(90):
    h, w = random_size(1, 40)
    ground = random_mask(h, w)
    if rng.random() < 0.3:
        ground = noise(h, w, rng.choice((0.45, 0.55, 0.6)))
    seed = noise(h, w, rng.choice((0.005, 0.02, 0.1)))
    if not seed.any():
        seed[rng.randrange(h), rng.randrange(w)] = True
    add_flood(f"random {n}", seed, ground)
spiral = np.zeros((41, 41), bool)
y, x, length, step = 20, 20, 1, 0
directions = ((0, 1), (1, 0), (0, -1), (-1, 0))
while 0 <= y < 41 and 0 <= x < 41:
    for _ in range(2):
        dy, dx = directions[step % 4]
        for _ in range(length):
            if 0 <= y < 41 and 0 <= x < 41:
                spiral[y, x] = True
            y, x = y + dy, x + dx
        step += 1
    length += 2
seed = np.zeros_like(spiral)
seed[20, 20] = True
add_flood("a spiral: a long way round", seed, spiral)
add_flood("a large noisy field", noise(150, 200, 0.02) | blobs(150, 200),
          blobs(150, 200, 12) | noise(150, 200, 0.55))
diag = np.eye(12, dtype=bool) | np.eye(12, k=1, dtype=bool)[:, ::-1]
seed = np.zeros_like(diag)
seed[0, 0] = True
add_flood("a diagonal that 4-connection cannot follow", seed, np.eye(12,
                                                                    dtype=bool))
add_flood("two crossing diagonals", seed, diag)


def make_image(name, h, w, channels):
    """A picture of flat patches with a little noise and a gradient: what
    the Wand is for."""
    shape = (h, w) if channels == 0 else (h, w, channels)
    planes = max(1, channels)
    image = np.zeros((h, w, planes), dtype=np.int16)
    image += np.array([rng.randint(0, 255) for _ in range(planes)],
                      dtype=np.int16)
    for _ in range(rng.randint(2, 7)):
        patch = blobs(h, w, 1)
        image[patch] = [rng.randint(0, 255) for _ in range(planes)]
    if rng.random() < 0.5:
        image += (np.arange(w)[None, :, None] * rng.choice((0, 1, 2))
                  // max(1, w // 8)).astype(np.int16)
    image += np_rng.integers(-rng.choice((0, 2, 6)) - 0,
                             rng.choice((0, 2, 6)) + 1,
                             size=image.shape).astype(np.int16)
    image = np.clip(image, 0, 255).astype(np.uint8).reshape(shape)
    images[name] = {"w": w, "h": h, "channels": max(1, channels),
                    "bytes": image.tobytes().hex()}
    arrays[name] = image
    return image


def add_difference(name, image_name, image, x, y):
    result, error = answer(M.pixel_difference, image, x, y)
    cases["pixel_difference"].append({
        "name": name, "image": image_name, "x": x, "y": y,
        "expected": None if result is None else result.astype(
            np.uint8).tobytes().hex(), "error": error})


def add_wand(name, image_name, image, x, y, tolerance, barrier=None,
             difference_from=None):
    difference = None
    if difference_from is not None:
        difference = M.pixel_difference(image, *difference_from)
    result = M.similar_region(image, x, y, tolerance, barrier=barrier,
                              difference=difference)
    cases["similar_region"].append({
        "name": name, "image": image_name, "x": x, "y": y,
        "tolerance": tolerance,
        "barrier": None if barrier is None else bits(barrier),
        "difference_from": difference_from, "expected": bits(result)})


for n in range(24):
    h, w = random_size(4, 44)
    channels = (0, 1, 3, 3, 3, 4)[n % 6]
    image_name = f"picture {n}"
    image = make_image(image_name, h, w, channels)
    for k in range(3):
        add_difference(f"{image_name}, pixel {k}", image_name, image,
                       rng.randrange(w), rng.randrange(h))
    for k in range(7):
        x, y = rng.randrange(w), rng.randrange(h)
        tolerance = rng.choice((0, 1, 3, 8, 20, 40, 90, 255))
        barrier = blobs(h, w, 2) if rng.random() < 0.35 else None
        add_wand(f"{image_name}, click {k}", image_name, image, x, y,
                 tolerance, barrier=barrier)
    x, y = rng.randrange(w), rng.randrange(h)
    add_wand(f"{image_name}, a difference found at another pixel",
             image_name, image, x, y, 20,
             difference_from=[rng.randrange(w), rng.randrange(h)])
    add_wand(f"{image_name}, the difference found already", image_name,
             image, x, y, 20, difference_from=[x, y])
    add_wand(f"{image_name}, outside on the left", image_name, image, -1, 0,
             50)
    add_wand(f"{image_name}, outside below", image_name, image, 0, h, 50)
    add_wand(f"{image_name}, a negative tolerance", image_name, image, x, y,
             -1)
    barrier = np.zeros((h, w), bool)
    barrier[y, x] = True
    add_wand(f"{image_name}, a click on the barrier", image_name, image, x,
             y, 255, barrier=barrier)
    wall = np.zeros((h, w), bool)
    wall[:, w // 2] = True
    add_wand(f"{image_name}, a wall down the middle", image_name, image,
             0, 0, 255, barrier=wall)
# Off the snippet: a negative x or y too (numpy would count it from the
# far side; Python refuses it since 3.0.0).
add_difference("a negative x and y", "picture 0", arrays["picture 0"],
               -1, -2)
add_difference("a negative x, one channel of three dimensions", "picture 1",
               arrays["picture 1"], -3, 0)
add_difference("a negative y alone", "picture 1", arrays["picture 1"], 0, -1)
p3 = arrays["picture 2"]
add_difference("x one past the right", "picture 2", p3, images["picture 2"]
               ["w"], 0)
add_difference("x past the left even from the right", "picture 2", p3,
               -images["picture 2"]["w"] - 1, 0)
add_difference("y one past the bottom", "picture 2", p3, 0,
               images["picture 2"]["h"])
add_difference("both as far back as numpy would count", "picture 2", p3,
               -images["picture 2"]["w"], -images["picture 2"]["h"])
add_difference("the last pixel", "picture 2", p3, images["picture 2"]["w"] - 1,
               images["picture 2"]["h"] - 1)
# A wide flat picture: the patch reaches past the first windows Python
# tries round the click (129 pixels), so the widening is exercised.
wide = np.full((40, 300, 3), 100, np.uint8)
wide[:, 150:152] = 30
wide[20, :] = 101
images["wide flat"] = {"w": 300, "h": 40, "channels": 3,
                       "bytes": wide.tobytes().hex()}
for x, tolerance in ((0, 0), (0, 1), (299, 1), (151, 0), (151, 80)):
    add_wand(f"a wide flat picture from column {x}, tolerance {tolerance}",
             "wide flat", wide, x, 10, tolerance)


# -- grow, shrink, pieces, specks, fill --------------------------------------

def add_grow(name, mask, barrier=None):
    cases["grow"].append({"name": name, "mask": bits(mask),
                          "barrier": None if barrier is None
                          else bits(barrier),
                          "expected": bits(M.grow(mask, barrier=barrier))})


def add_shrink(name, mask):
    cases["shrink"].append({"name": name, "mask": bits(mask),
                            "expected": bits(M.shrink(mask))})


def label_runs(labels):
    """A label array as [value, count, value, count, ...] row-major."""
    flat = labels.ravel()
    out = []
    for value in flat.tolist():
        if out and out[-2] == value:
            out[-1] += 1
        else:
            out += [value, 1]
    return out


def add_pieces(name, mask):
    labels, count = M.pieces(mask)
    cases["pieces"].append({"name": name, "mask": bits(mask),
                            "labels": label_runs(labels), "count": count})


def add_specks(name, mask, smaller_than):
    cleaned, removed = M.remove_specks(mask, smaller_than)
    cases["remove_specks"].append({"name": name, "mask": bits(mask),
                                   "smaller_than": smaller_than,
                                   "expected": bits(cleaned),
                                   "removed": removed})


def add_fill(name, mask, barrier=None):
    result, error = answer(M.fill_enclosed, mask, barrier=barrier)
    cases["fill_enclosed"].append({
        "name": name, "mask": bits(mask),
        "barrier": None if barrier is None else bits(barrier),
        "expected": None if result is None else bits(result[0]),
        "added": None if result is None else result[1], "error": error})


for name, mask in edge_masks():
    add_grow(name, mask)
    add_grow(name + ", walled everywhere", mask, np.ones(mask.shape, bool))
    add_shrink(name, mask)
    add_pieces(name, mask)
    add_specks(name, mask, 2)
    add_fill(name, mask)
    add_fill(name + ", walls", mask, np.zeros(mask.shape, bool))
for n in range(80):
    h, w = random_size(1, 36)
    mask = random_mask(h, w)
    add_grow(f"random {n}", mask)
    add_grow(f"random {n}, walls", mask, blobs(h, w, 3))
    add_shrink(f"random {n}", mask)
    add_pieces(f"random {n}", mask)
    add_specks(f"random {n}", mask, rng.choice((0, 1, 2, 3, 5, 10, 40, 1000)))
for n in range(30):
    h, w = random_size(6, 40)
    mask = strokes(h, w) | noise(h, w, 0.04)
    add_pieces(f"strokes and specks {n}", mask)
    add_specks(f"strokes and specks {n}", mask, rng.choice((2, 3, 6)))
for n in range(70):
    h, w = random_size(3, 36)
    gap = rng.random() < 0.3
    mask = outline(h, w, gap=gap, thick=rng.choice((1, 1, 2)))
    if rng.random() < 0.4:
        mask |= blobs(h, w, 1)
    label = f"outline {n}{' with a gap' if gap else ''}"
    add_fill(label, mask)
    walls = None
    kind = rng.random()
    if kind < 0.4:
        walls = blobs(h, w, 2) & ~mask
    elif kind < 0.7:
        walls = outline(h, w, thick=1) & ~mask
    if walls is not None:
        add_fill(label + ", other masks as walls", mask, walls)
for n in range(20):
    h, w = random_size(3, 36)
    mask = random_mask(h, w)
    add_fill(f"random {n}", mask)
    add_fill(f"random {n}, walls", mask, blobs(h, w, 2) & ~mask)

# Specks: ties for the largest, and the largest that is small.
twins = np.zeros((6, 12), bool)
twins[1:3, 1:3] = True
twins[3:5, 8:10] = True
twins[0, 11] = True
add_specks("two largest pieces alike: the first stays", twins, 10)
add_specks("one small piece is no speck of itself",
           np.pad(np.ones((1, 1), bool), 3), 50)
add_specks("nothing below the limit", twins, 1)
add_specks("a negative limit", twins, -5)

# Fill: a hull drawn as an outline and a shadow drawn up to it.
hull = np.zeros((20, 24), bool)
hull[3, 3:15] = hull[14, 3:15] = True
hull[3:15, 3] = hull[3:15, 14] = True
shadow = np.zeros_like(hull)
shadow[8:18, 15:22] = True
shadow[8, 15:22] = shadow[17, 15:22] = True
add_fill("a hull outline, the shadow beside it as walls", hull, shadow)
shadow_outline = np.zeros_like(hull)
shadow_outline[8, 14:22] = shadow_outline[17, 14:22] = True
shadow_outline[8:18, 21] = True
add_fill("a shadow closed by the hull's edge", shadow_outline, hull)
add_fill("the hull, the shadow's outline as walls", hull, shadow_outline)
ring = outline(9, 9, thick=1)
add_fill("a ring touching the window's edge", np.pad(ring, 0))
add_fill("a ring a pixel in", np.pad(ring, 1))
add_fill("one pixel", np.ones((1, 1), bool))
add_fill("one empty pixel", np.zeros((1, 1), bool))
add_fill("one row", np.array([[1, 0, 1]], bool))
# A window of no rows or columns comes back as it was (it raised until
# 3.0.0).
add_fill("an empty window, no rows", np.zeros((0, 4), bool))
add_fill("an empty window, no columns", np.zeros((4, 0), bool))
add_fill("an empty window, nothing", np.zeros((0, 0), bool))
add_fill("an empty window, no rows, walls", np.zeros((0, 4), bool),
         np.zeros((0, 4), bool))
add_fill("an empty window, no columns, walls", np.zeros((4, 0), bool),
         np.zeros((4, 0), bool))


# -- polygon_mask ----------------------------------------------------------------

def add_polygon(name, points, width, height):
    result, error = answer(M.polygon_mask, points, width, height)
    cases["polygon"].append({
        "name": name, "points": [[hexf(x), hexf(y)] for x, y in points],
        "width": width, "height": height,
        "expected": None if result is None else bits(result),
        "error": error})


def regular(cx, cy, r, n, turn=0.0, star=1.0):
    points = []
    for k in range(n):
        a = turn + 2 * math.pi * k / n
        rr = r if k % 2 == 0 else r * star
        points.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    return points


for n in range(110):
    w, h = random_size(1, 40)
    kind = n % 6
    if kind == 0:                                    # convex
        pts = regular(rng.uniform(-3, w + 3), rng.uniform(-3, h + 3),
                      rng.uniform(1, max(w, h)), rng.randint(3, 9),
                      rng.uniform(0, 6.3))
    elif kind == 1:                                  # concave: a star
        pts = regular(rng.uniform(0, w), rng.uniform(0, h),
                      rng.uniform(2, max(w, h)), 2 * rng.randint(3, 6),
                      rng.uniform(0, 6.3), star=rng.uniform(0.2, 0.6))
    elif kind == 2:                                  # anywhere at all
        pts = [(rng.uniform(-8, w + 8), rng.uniform(-8, h + 8))
               for _ in range(rng.randint(3, 10))]
    elif kind == 3:                                  # whole numbers
        pts = [(float(rng.randint(-3, w + 3)), float(rng.randint(-3, h + 3)))
               for _ in range(rng.randint(3, 8))]
    elif kind == 4:                                  # on the centre lines
        pts = [(rng.randint(-2, w + 2) + 0.5, rng.randint(-2, h + 2) + 0.5)
               for _ in range(rng.randint(3, 8))]
    else:                                            # a click / zoom
        zoom = rng.choice((0.5, 1.5, 3.0, 7.0))
        pts = [(rng.randint(0, int(w * zoom)) / zoom,
                rng.randint(0, int(h * zoom)) / zoom)
               for _ in range(rng.randint(3, 8))]
    add_polygon(f"random {n}", pts, w, h)

add_polygon("a figure of eight (a bow tie)",
            [(1, 1), (9, 7), (9, 1), (1, 7)], 10, 8)
add_polygon("a square on the pixel grid", [(2, 2), (6, 2), (6, 5), (2, 5)],
            8, 8)
add_polygon("the same square the other way round",
            [(2, 5), (6, 5), (6, 2), (2, 2)], 8, 8)
add_polygon("two squares sharing an edge, the left",
            [(1, 1), (4, 1), (4, 6), (1, 6)], 8, 8)
add_polygon("two squares sharing an edge, the right",
            [(4, 1), (7, 1), (7, 6), (4, 6)], 8, 8)
add_polygon("corners on the centre lines",
            [(1.5, 1.5), (6.5, 1.5), (6.5, 5.5), (1.5, 5.5)], 8, 8)
add_polygon("a diamond through the centres",
            [(4.5, 0.5), (8.5, 4.5), (4.5, 8.5), (0.5, 4.5)], 10, 10)
add_polygon("a triangle hanging off every side",
            [(-10, -10), (30, 2), (5, 25)], 12, 12)
add_polygon("the window inside a large square",
            [(-100, -100), (100, -100), (100, 100), (-100, 100)], 6, 5)
add_polygon("a polygon wholly to the left", [(-9, 1), (-2, 1), (-5, 6)],
            6, 6)
add_polygon("a polygon wholly to the right", [(9, 1), (12, 1), (10, 6)],
            6, 6)
add_polygon("a polygon wholly above", [(1, -9), (5, -9), (3, -2)], 6, 6)
add_polygon("a polygon wholly below", [(1, 9), (5, 9), (3, 12)], 6, 6)
add_polygon("all on one line", [(0, 0), (3, 3), (6, 6)], 8, 8)
add_polygon("all on one row", [(0, 2), (3, 2), (6, 2)], 8, 8)
add_polygon("the same point three times", [(2, 2), (2, 2), (2, 2)], 8, 8)
add_polygon("a corner repeated", [(1, 1), (6, 1), (6, 1), (6, 6), (1, 6)],
            8, 8)
add_polygon("two points", [(1, 1), (6, 6)], 8, 8)
add_polygon("one point", [(1, 1)], 8, 8)
add_polygon("no points", [], 8, 8)
add_polygon("no points, a negative width", [], -1, 8)
add_polygon("a triangle, a negative height", [(0, 0), (4, 0), (0, 4)], 5,
            -2)
add_polygon("a triangle, no width", [(0, 0), (4, 0), (0, 4)], 0, 5)
add_polygon("a triangle, no height", [(0, 0), (4, 0), (0, 4)], 5, 0)
add_polygon("a one-pixel window", [(0, 0), (1, 0), (1, 1), (0, 1)], 1, 1)
add_polygon("a sliver between centres", [(0, 1.6), (8, 1.6), (8, 2.4),
                                          (0, 2.4)], 8, 5)
add_polygon("a sliver over a centre", [(0, 1.4), (8, 1.4), (8, 1.6),
                                        (0, 1.6)], 8, 5)
add_polygon("a column edge exactly on a centre",
            [(2.5, 0), (5.5, 0), (5.5, 5), (2.5, 5)], 8, 5)
add_polygon("huge coordinates",
            [(0, -1e300), (3, 1e300), (0, 5)], 5, 5)
# Corners that are not finite enclose nothing (until 3.0.0 most raised,
# and this first one filled).
add_polygon("a corner at infinity that would cross cleanly",
            [(0, 0), (float("inf"), 10), (0, 10)], 5, 5)
add_polygon("a corner at infinity on a centre line",
            [(0, 0.5), (float("inf"), 10), (0, 10)], 5, 5)
add_polygon("a corner at minus infinity",
            [(0, 0), (-float("inf"), 10), (3, 10)], 5, 5)
add_polygon("a corner of no number", [(0, 0), (float("nan"), 10), (0, 10)],
            5, 5)
add_polygon("a y of no number", [(0, 0), (3, float("nan")), (0, 10)], 5, 5)
add_polygon("a y at infinity", [(0, 0), (3, float("inf")), (0, 10)], 5, 5)
add_polygon("a level edge at infinity",
            [(0, float("inf")), (3, float("inf")), (3, 3)], 5, 5)
add_polygon("a band down to infinity, its crossings all finite",
            [(1, 0), (1, float("inf")), (3, float("inf")), (3, 0)], 5, 5)
add_polygon("whole numbers as ints", [(1, 1), (7, 2), (4, 7)], 8, 8)
add_polygon("finite corners whose crossing overflows",
            [(-1.7e308, -1.7e308), (1.7e308, 1.7e308), (0, 4)], 5, 5)
add_polygon("finite corners whose crossing overflows to infinity",
            [(-1.7e308, 0.0), (1.7e308, 3.0), (0, 4)], 5, 5)
add_polygon("a corner at infinity, a negative width",
            [(0, 0), (float("inf"), 10), (0, 10)], -2, 5)
add_polygon("a triangle, both sizes negative", [(0, 0), (4, 0), (0, 4)],
            -3, -1)


# -- statistics ------------------------------------------------------------------

MASK64 = (1 << 64) - 1


class SplitMix:
    """splitmix64, as tests/test_masks.cpp has it."""

    def __init__(self, seed):
        self.state = seed & MASK64

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK64
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK64
        return z ^ (z >> 31)


def unhex(text):
    return struct.unpack(">d", bytes.fromhex(text))[0]


def raw_window(recipe):
    """The raw window a recipe makes: values offset + scale * u for u in
    [0, 1) from the generator - with ``raise``'s amount added inside its
    rectangle, when the recipe has one - cut to whole numbers or to
    float32 when asked, then some made NaN, the nodata value or an
    infinity, by thousandths. The dtype is the recipe's: float64, float32
    or int32."""
    gen = SplitMix(recipe["seed"])
    offset = unhex(recipe["offset"])
    scale = unhex(recipe["scale"])
    nodata = (None if recipe["nodata_value"] is None else
              unhex(recipe["nodata_value"]))
    lift = recipe.get("raise")
    width, height = recipe["width"], recipe["height"]
    values = []
    for index in range(recipe["bands"] * height * width):
        value = offset + scale * ((gen.next() >> 11) * 2.0 ** -53)
        if lift is not None:
            x, y = index % width, (index // width) % height
            if (lift["x0"] <= x < lift["x0"] + lift["w"]
                    and lift["y0"] <= y < lift["y0"] + lift["h"]):
                value += unhex(lift["by"])
        if recipe["dtype"] == "int32":
            value = float(math.floor(value))
        elif recipe["dtype"] == "float32":
            value = float(np.float32(value))
        r = gen.next() % 1000
        if r < recipe["nan"]:
            value = math.nan
        elif r < recipe["nan"] + recipe["nodata"]:
            value = nodata
        elif r < recipe["nan"] + recipe["nodata"] + recipe["inf"]:
            value = math.inf if r % 2 == 0 else -math.inf
        values.append(value)
    array = np.array(values, dtype=np.float64).reshape(
        recipe["bands"], recipe["height"], recipe["width"])
    if recipe["dtype"] == "int32":
        return array.astype(np.int32)
    if recipe["dtype"] == "float32":
        return array.astype(np.float32)
    return array


def add_statistics(name, recipe, mask, nodata):
    pixels = raw_window(recipe)
    totals = M.window_totals(pixels, nodata=nodata)
    result, error = answer(M.mask_statistics, pixels, mask, nodata=nodata)
    expected = None
    if result is not None:
        expected = {key: (value if isinstance(value, int)
                          else [hexf(v) for v in value])
                    for key, value in result.items()}
    # Each band's strips, row by row: how many valid, their sum, their
    # spread about their own mean.
    cases["statistics"].append({
        "name": name, "recipe": recipe, "mask": bits(mask),
        "nodata": None if nodata is None else hexf(nodata),
        "totals": [{"count": [int(v) for v in count.ravel()],
                    "total": [hexf(v) for v in total.ravel()],
                    "spread": [hexf(v) for v in spread.ravel()]}
                   for count, total, spread in totals],
        "expected": expected, "error": error})


def recipe(width, height, bands, *, dtype="float64", offset=0.0, scale=1.0,
           nan=0, nodata=0, inf=0, nodata_value=None, seed=None,
           lift=None):
    out = {"seed": rng.getrandbits(64) if seed is None else seed,
           "width": width, "height": height, "bands": bands,
           "dtype": dtype, "offset": hexf(offset), "scale": hexf(scale),
           "nan": nan, "nodata": nodata, "inf": inf,
           "nodata_value": None if nodata_value is None
           else hexf(nodata_value)}
    if lift is not None:
        x0, y0, w, h, by = lift
        out["raise"] = {"x0": x0, "y0": y0, "w": w, "h": h, "by": hexf(by)}
    return out


def box(width, height, x0, y0, w, h):
    mask = np.zeros((height, width), bool)
    mask[y0:y0 + h, x0:x0 + w] = True
    return mask


for n in range(140):
    w, h = random_size(1, 40)
    bands = rng.randint(1, 4)
    dtype = rng.choice(("float64", "float64", "float32", "int32"))
    offset = rng.choice((0.0, -1000.0, 1e6, 0.001, 273.15, -3.5e4))
    scale = rng.choice((1.0, 0.01, 255.0, 4000.0, 1e-6, 3.7))
    nan = 0 if dtype == "int32" else rng.choice((0, 0, 10, 100, 500))
    nodata_value = rng.choice((None, -9999.0, 0.0))
    nodata_rate = 0 if nodata_value is None else rng.choice((0, 20, 200))
    inf = 0 if dtype == "int32" else rng.choice((0, 0, 0, 5))
    declared = nodata_value if rng.random() < 0.8 else rng.choice(
        (None, math.nan, 12345.0))
    mask = random_mask(h, w)
    add_statistics(f"random {n}", recipe(
        w, h, bands, dtype=dtype, offset=offset, scale=scale, nan=nan,
        nodata=nodata_rate, inf=inf, nodata_value=nodata_value), mask,
        declared)

# Large windows: the pairwise sums split many times over.
for n, (w, h, bands) in enumerate(((300, 200, 2), (129, 131, 1),
                                   (512, 64, 3))):
    add_statistics(f"a large window {n}", recipe(
        w, h, bands, offset=-12.5, scale=1e4, nan=30, nodata=10, inf=2,
        nodata_value=-9999.0), blobs(h, w, 8), -9999.0)
    add_statistics(f"a large window {n}, a speck of object", recipe(
        w, h, bands, offset=1e9, scale=1.0), np.pad(np.ones((3, 2), bool),
                                                   ((5, h - 8), (7, w - 9))),
        None)

# Made by hand.
add_statistics("no pixel masked", recipe(5, 4, 2), np.zeros((4, 5), bool),
               None)
add_statistics("every pixel masked", recipe(5, 4, 2), np.ones((4, 5), bool),
               None)
add_statistics("a window of no pixels", recipe(0, 0, 2),
               np.zeros((0, 0), bool), None)
one = np.zeros((4, 5), bool)
one[1, 2] = True
add_statistics("one pixel masked", recipe(5, 4, 3), one, None)
add_statistics("one pixel left over", recipe(5, 4, 1), ~one, None)
add_statistics("no bands", recipe(5, 4, 0), one, None)
add_statistics("the object all NaN", recipe(1, 1, 1, nan=1000),
               np.ones((1, 1), bool), None)
add_statistics("everything NaN", recipe(5, 4, 2, nan=1000), one, None)
add_statistics("everything nodata", recipe(5, 4, 2, nodata=1000,
                                           nodata_value=-9999.0), one,
               -9999.0)
add_statistics("nodata everywhere but undeclared", recipe(
    5, 4, 2, nodata=1000, nodata_value=-9999.0), one, None)
add_statistics("a NaN declared as nodata", recipe(6, 6, 2, nan=300),
               blobs(6, 6), math.nan)
add_statistics("infinity declared as nodata", recipe(6, 6, 2, inf=300),
               blobs(6, 6), math.inf)
add_statistics("a constant band", recipe(8, 6, 2, offset=42.0, scale=0.0),
               blobs(6, 8), None)
add_statistics("a constant band of a large number", recipe(
    8, 6, 1, offset=1e15 + 0.25, scale=0.0), blobs(6, 8), None)
add_statistics("minus zero everywhere", recipe(4, 4, 1, offset=-0.0,
                                               scale=0.0), one[:4, :4], None)
add_statistics("values so large their squares overflow", recipe(
    6, 5, 1, offset=1e200, scale=1e200), blobs(5, 6), None)
add_statistics("tiny values", recipe(9, 9, 2, offset=1e-300, scale=1e-300),
               blobs(9, 9), None)
stripe = np.zeros((10, 12), bool)
stripe[:, 0] = True
add_statistics("one band all nodata on the object's side", recipe(
    12, 10, 1, nodata=0, nodata_value=0.0, dtype="int32", offset=0.0,
    scale=0.9), stripe, 0.0)

# An object far above a background that is nearly constant: the window's
# sums less the object's cancelled here, and the background read a spread
# of rounding noise (5e-06) until 3.0.0.
add_statistics("a flat sea round a bright object", recipe(
    64, 64, 3, offset=7.3, scale=0.0, lift=(10, 10, 10, 10, 905.47)),
    box(64, 64, 10, 10, 10, 10), None)
add_statistics("a nearly flat sea round a bright object", recipe(
    150, 90, 2, offset=1000.1, scale=1e-9, lift=(20, 15, 100, 60, 4000.2)),
    box(150, 90, 20, 15, 100, 60), None)
add_statistics("a bright object on noise", recipe(
    130, 70, 1, offset=-20.0, scale=5.0, nan=20, lift=(60, 5, 9, 60, 3e4)),
    box(130, 70, 60, 5, 9, 60), None)
# Masks across the strips' edges (every 64 columns), windows whose last
# strip is short, a mask in a single strip.
for n, (w, h, bands) in enumerate(((65, 30, 2), (128, 9, 1), (129, 40, 3),
                                   (200, 33, 2), (64, 64, 1), (191, 12, 2))):
    for k in range(3):
        x0, y0 = rng.randint(0, w - 1), rng.randint(0, h - 1)
        mask = box(w, h, x0, y0, rng.randint(1, w - x0), rng.randint(1, h - y0))
        if k == 2:
            mask = blobs(h, w, 4)
        add_statistics(f"strips {n}.{k}", recipe(
            w, h, bands, offset=rng.choice((0.0, 273.15, -1e4)),
            scale=rng.choice((1.0, 300.0)), nan=rng.choice((0, 30)),
            nodata=20, nodata_value=-9999.0,
            lift=(x0, y0, w // 3, h // 2, rng.choice((0.0, 5e3)))),
            mask, -9999.0)

(OUT / "cases.json").write_text(
    json.dumps({"images": images, **cases}, indent=0, ensure_ascii=False,
               separators=(",", ":")),
    encoding="utf-8", newline="\n")
counts = ", ".join(f"{key} {len(value)}" for key, value in cases.items())
refused = sum(1 for value in cases.values() for case in value
              if case.get("error"))
size = (OUT / "cases.json").stat().st_size
print(f"masks: {counts}; {refused} refused; {size / 1e6:.2f} MB")
