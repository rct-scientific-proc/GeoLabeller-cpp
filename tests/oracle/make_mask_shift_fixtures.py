"""Expected results for core/mask_shift, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_mask_shift_fixtures.py

It writes tests/fixtures/mask_shift/cases.json: mask entries, the call
made on each (app.masks.shift_entry or entry_to_full_image) and what the
Python app answered - the entry that came back, or null where it raised,
with the error it raised for a reader of the file.
"""
import json
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402

from app import masks as M                                  # noqa: E402

OUT = CPP / "tests" / "fixtures" / "mask_shift"
OUT.mkdir(parents=True, exist_ok=True)

cases = []


def answer(function, *args):
    try:
        return function(*args), None
    except Exception as error:      # noqa: BLE001 - whatever it raises
        return None, f"{type(error).__name__}: {error}"


def shift(name, entry, dx, dy, width, height):
    expected, error = answer(M.shift_entry, entry, dx, dy, width, height)
    cases.append({"name": name, "call": "shift", "entry": entry, "dx": dx,
                  "dy": dy, "width": width, "height": height,
                  "expected": expected, "error": error})


def full(name, entry, width, height):
    expected, error = answer(M.entry_to_full_image, entry, width, height)
    cases.append({"name": name, "call": "full_image", "entry": entry,
                  "width": width, "height": height, "expected": expected,
                  "error": error})


def ones(height, width):
    return np.ones((height, width), dtype=bool)


# -- what the Python app's own tests pin --------------------------------------

blob = M.full_image_entry("blob", 95, 55, ones(10, 10), 200, 120)
shift("a crop on the left and the right moves the mask", blob, 30, 0, 120,
      120)
shift("a mask shift clips what leaves the image", blob, 100, 0, 100, 120)
shift("rows cut from the top", blob, 0, 10, 200, 105)
shift("columns and rows added move the mask the other way", blob, -7, -3,
      220, 130)
shift("nothing cut: the same entry again", blob, 0, 0, 200, 120)
shift("a crop on the right only cuts the mask off", blob, 0, 0, 100, 120)
shift("everything cut away leaves one run of nothing", blob, 150, 0, 50, 120)
shift("shifted far beyond the image", blob, 10 ** 15, -10 ** 15, 200, 120)

signed = dict(blob, by="ana", at="2026-11-01T10:05:00Z", note="kept?")
shift("who painted it is not carried by a shift", signed, 30, 0, 120, 120)
full("an entry already on the whole image keeps every field", signed, 200,
     120)
full("an entry on another image size is worked out again", signed, 210, 130)
# Each of the four things that make an entry "already on the whole image",
# one at a time not so.
full("an entry as wide as the image but not as tall", signed, 200, 130)
full("an entry as tall as the image but not as wide", signed, 210, 120)
full("an entry the size of the image that starts three columns in",
     dict(signed, x0=3), 200, 120)
full("an entry the size of the image that starts three rows down",
     dict(signed, y0=3), 200, 120)

window = np.zeros((6, 7), dtype=bool)
window[1:4, 2:6] = True
windowed = M.mask_entry("m", 9, 4, window)
full("a windowed entry is anchored to the whole image", windowed, 40, 30)
full("the anchored entry passes through unchanged",
     M.entry_to_full_image(windowed, 40, 30), 40, 30)
shift("a windowed entry shifts as its place on the image says", windowed, 3,
      2, 30, 20)
full("a window that hangs off the image is clipped",
     M.mask_entry("m", -3, -2, ones(8, 9)), 5, 4)
full("a window wholly off the image is an empty mask",
     M.mask_entry("m", 50, 50, ones(3, 3)), 40, 30)

band = M.full_image_entry("m", 0, 5, ones(3, 40), 40, 30)
shift("rows that touch end to end stay one run", band, 0, 2, 40, 28)
shift("a band cut on the left breaks into a run per row", band, 4, 0, 36, 30)
shift("a band widened on the right breaks into a run per row", band, 0, 0, 44,
      30)
empty = M.full_image_entry("m", 3, 3, np.zeros((4, 4), bool), 40, 30)
shift("an empty mask stays empty", empty, 5, 5, 20, 20)
corner = M.full_image_entry("m", 0, 0, ones(2, 3), 40, 30)
shift("a mask on the first pixel starts with an empty run of zeros", corner,
      0, 0, 40, 30)
shift("the whole image masked", M.full_image_entry("m", 0, 0, ones(30, 40),
                                                   40, 30), 0, 0, 40, 30)
shift("the whole image masked, cropped all round",
      M.full_image_entry("m", 0, 0, ones(30, 40), 40, 30), 5, 6, 20, 10)

survey = M.full_image_entry("hull", 12040, 9000, ones(14, 14), 30000, 24000)
shift("a survey image of 720 million pixels", survey, 2000, 1500, 26000,
      21000)
full("a survey image anchored to its cropped size", survey, 26000, 21000)

# -- how an entry may be spelled ----------------------------------------------

array_form = dict(windowed, rle=M.entry_runs(windowed))
shift("the runs as the old array", array_form, 1, 1, 40, 30)
full("the runs as the old array, anchored", array_form, 40, 30)
shift("spaces, plus signs and empty places among the runs",
      dict(windowed, rle=" 9, +4,,4,3 ,4,3,4,+11,"), 0, 0, 40, 30)
shift("an underscore inside a run",
      dict(blob, rle=blob["rle"].replace("11095", "11_095")), 0, 0, 200, 120)
shift("the window as text and fractions",
      dict(windowed, x0="9", y0=4.0, width=" 7 ", height=6.9), 0, 0, 40, 30)
shift("runs as text and fractions in the array",
      dict(windowed, rle=["9", 4.0, 3, 4.9, "3", 4, " 15"]), 0, 0, 40, 30)
shift("a name that is not text is kept as it is", dict(windowed, name=7), 0,
      0, 40, 30)
shift("a name that is null", dict(windowed, name=None), 0, 0, 40, 30)
full("a whole-image entry with a fraction for its origin",
     dict(blob, x0=0.5, y0="0"), 200, 120)
shift("a window of no width", {"name": "m", "x0": 4, "y0": 4, "width": 0,
                                "height": 5, "rle": ""}, 0, 0, 10, 10)
shift("a window of no width with a run of nothing",
      {"name": "m", "x0": 4, "y0": 4, "width": 0, "height": 5, "rle": "0,0"},
      0, 0, 10, 10)
shift("onto an image of no size", windowed, 0, 0, 0, 0)
shift("onto an image of no height", windowed, 0, 0, 12, 0)
full("true and false as numbers", {"name": "m", "x0": False, "y0": False,
                                   "width": True, "height": True,
                                   "rle": [False, True]}, 3, 3)

# -- what is refused ----------------------------------------------------------

for key in ("name", "x0", "y0", "width", "height", "rle"):
    shift(f"no {key}", {k: v for k, v in windowed.items() if k != key}, 0, 0,
          40, 30)
    full(f"no {key}, anchoring",
         {k: v for k, v in windowed.items() if k != key}, 40, 30)
    full(f"no {key}, already on the whole image",
         {k: v for k, v in blob.items() if k != key}, 200, 120)
shift("a negative run", dict(windowed, rle="9,-4,8,3,4,3,4,15"), 0, 0, 40, 30)
shift("runs that fall short of the window", dict(windowed, rle="9,4,3,4"), 0,
      0, 40, 30)
shift("runs that overrun the window", dict(windowed, rle="9,4,3,4,3,4,3,4,12"),
      0, 0, 40, 30)
shift("a run that is not a number", dict(windowed, rle="9,4,x,4"), 0, 0, 40,
      30)
shift("a letter inside a run", dict(windowed, rle="9,4,3,4,3,4,1x5"), 0, 0,
      40, 30)
shift("a letter after a run", dict(windowed, rle="9,4,3,4,3,4,15a"), 0, 0, 40,
      30)
shift("a run in hexadecimal", dict(windowed, rle="9,4,3,4,3,4,0xf"), 0, 0, 40,
      30)
shift("a sign inside a run", dict(windowed, rle="9,4,3,4,3,4,1-5"), 0, 0, 40,
      30)
shift("a run with a fraction", dict(windowed, rle="9,4.0,29"), 0, 0, 40, 30)
shift("a run that ends in an underscore", dict(windowed, rle="42_"), 0, 0, 40,
      30)
shift("a run of two underscores", dict(windowed, rle="4__2"), 0, 0, 40, 30)
shift("only a sign", dict(windowed, rle="+"), 0, 0, 40, 30)
shift("a space for a run", dict(windowed, rle="42, "), 0, 0, 40, 30)
shift("runs that are a number", dict(windowed, rle=42), 0, 0, 40, 30)
shift("runs that are null", dict(windowed, rle=None), 0, 0, 40, 30)
shift("a width that is null", dict(windowed, width=None), 0, 0, 40, 30)
shift("a width that is a list", dict(windowed, width=[7]), 0, 0, 40, 30)
shift("a height that is not a number", dict(windowed, height="six"), 0, 0, 40,
      30)
shift("a negative width", dict(windowed, width=-7), 0, 0, 40, 30)
shift("an array run that is null", dict(windowed, rle=[9, None, 33]), 0, 0, 40,
      30)
shift("the entry is a list", [1, 2, 3], 0, 0, 40, 30)
shift("the entry is text", "hull", 0, 0, 40, 30)
full("the entry is null", None, 40, 30)
full("a whole-image entry is not checked on the way through",
     dict(blob, rle="1,2,3"), 200, 120)
full("a windowed entry that lies is refused", dict(windowed, rle="1,2,3"), 40,
     30)

# A window of negative width and height whose runs add up to its "area":
# nonsense, which the two programs must still answer alike.
for runs in ("12", "0,12", "3,2,7", "1,1,1,1,1,1,1,1,1,1,1,1", "5,7",
             "0,1,11", "11,1"):
    shift(f"a window of negative size, runs {runs}",
          {"name": "m", "x0": 5, "y0": 5, "width": -4, "height": -3,
           "rle": runs}, 0, 0, 12, 12)
    shift(f"a window of negative size moved, runs {runs}",
          {"name": "m", "x0": 5, "y0": 5, "width": -4, "height": -3,
           "rle": runs}, -3, -4, 12, 12)

# -- generated ----------------------------------------------------------------

rng = random.Random(20261207)
np_rng = np.random.default_rng(20261207)


def random_entry():
    """A mask painted in a window of a small image: anchored to the whole
    image (4.0) or to its window (3.9), which may hang off the image."""
    iw, ih = rng.randint(1, 40), rng.randint(1, 30)
    w, h = rng.randint(1, 14), rng.randint(1, 12)
    x0, y0 = rng.randint(-5, iw + 2), rng.randint(-5, ih + 2)
    density = rng.choice((0.0, 0.1, 0.5, 0.9, 1.0))
    mask = np_rng.random((h, w)) < density
    if rng.random() < 0.6:
        return M.full_image_entry("m", x0, y0, mask, iw, ih), iw, ih
    return M.mask_entry("m", x0, y0, mask), iw, ih


for n in range(300):
    entry, iw, ih = random_entry()
    dx, dy = rng.randint(-8, 12), rng.randint(-8, 12)
    width = max(0, iw - dx - rng.randint(-6, 8))
    height = max(0, ih - dy - rng.randint(-6, 8))
    shift(f"generated shift {n}", entry, dx, dy, width, height)
for n in range(150):
    entry, iw, ih = random_entry()
    if rng.random() < 0.3:
        iw, ih = iw + rng.randint(-3, 3), ih + rng.randint(-3, 3)
    full(f"generated anchoring {n}", entry, max(0, iw), max(0, ih))

(OUT / "cases.json").write_text(
    json.dumps(cases, indent=1, ensure_ascii=False), encoding="utf-8",
    newline="\n")
refused = sum(1 for case in cases if case["expected"] is None)
print(f"mask_shift: {len(cases)} cases, {refused} of them refused")
