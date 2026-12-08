"""Snippets and hover snippets as the Python app reads them, for the C++ port.

    ../python/.venv/Scripts/python.exe tests/oracle/make_snippet_read_fixtures.py

Writes tests/fixtures/snippet_read/:

  cases.json    images    the recipes of the test images (raster_recipes.py)
                          and what each holds once written
                snippets  snippets.read_label_snippet
                windows   snippets.read_display_window
                raw       snippets.read_label_window_raw
                overviews snippets.read_image_overview
                hover     hover_snippet.read_map_oriented_snippet, with the
                          window it read and the two transforms it warped
                          between
                looks     hover_snippet.read_hover_snippet under each
                          setting of the switch and of Waterfall
                places    where HoverSnippet puts its window beside the
                          cursor on a screen
                constants hover_snippet's sizes and keys
  expected.bin  the RGB bytes of the warped hover snippets up to 48 pixels
                a side, one after another (a case says where: offset,
                length)

Every picture is told by its shape, the SHA-256 of its bytes and a few
pixels. No image is committed (the repository ignores *.tif).
"""
import hashlib
import json
import math
import os
import shutil
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np                                          # noqa: E402
from affine import Affine                                   # noqa: E402
from PyQt5.QtCore import QPoint, QRect, QSize               # noqa: E402

from app import display_settings as D                       # noqa: E402
from app import hover_snippet as H                          # noqa: E402
from app import snippets as S                               # noqa: E402
import raster_recipes as rr                                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "snippet_read"
OUT.mkdir(parents=True, exist_ok=True)
WORK = Path(tempfile.mkdtemp(prefix="geolabeller_snippet_oracle_"))
SRC = WORK / "src"
SRC.mkdir()

UTM18 = "EPSG:32618"
UTM33 = "EPSG:32633"


def north(pixel, east=500000.0, top=4650000.0):
    return [pixel, 0.0, east, 0.0, -pixel, top]


def turned(degrees, pixel=0.5, east=431200.0, top=4582100.0):
    return list(Affine.translation(east, top) * Affine.rotation(degrees)
                * Affine.scale(pixel, -pixel))[:6]


def noise(seed, mod=256, offset=0, **more):
    return {"kind": "noise", "seed": seed, "mod": mod, "offset": offset,
            **more}


# What float32 holds for 0.3 and 77777.7, and values between them (see
# f32_edge.tif).
EDGE_LOW = 0.30000001192092896
EDGE_HIGH = 77777.703125
EDGE_VALUES = [305.3094177246094, 610.31884765625, 915.3282470703125,
               1220.3377685546875, 1525.34716796875, 1830.3565673828125]

PALETTE = [[20, 20, 60, 255], [220, 40, 40, 255], [40, 60, 220, 255],
           [250, 250, 0, 255], [0, 160, 90, 255], [255, 255, 255, 255]]

RECIPES = [
    # -- how a file is stored, and how it says "no data" ----------------------
    {"name": "rgb8.tif", "width": 120, "height": 100, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(0.5),
     "options": {"compress": "deflate", "tiled": True, "blockxsize": 64,
                 "blockysize": 64},
     "pattern": noise(21)},
    {"name": "grey8.tif", "width": 60, "height": 50, "bands": 1,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0),
     "pattern": noise(3)},
    {"name": "two8.tif", "width": 60, "height": 50, "bands": 2,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0),
     "options": {"alpha": "NO"}, "pattern": noise(4)},
    # A nodata value: a hole where every band holds it, dark water where
    # only the red does.
    {"name": "holes8.tif", "width": 120, "height": 100, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(0.5), "nodata": 0,
     "pattern": noise(22, 200, 30),
     "patches": [{"rows": [0, 40], "cols": [0, 50], "value": 0},
                 {"bands": [1], "rows": [50, 80], "cols": [60, 100],
                  "value": 0}]},
    {"name": "rgba8.tif", "width": 90, "height": 80, "bands": 4,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0),
     "options": {"photometric": "RGB", "alpha": "YES"},
     "pattern": noise(23, 170, 30),
     "patches": [{"bands": [4], "rows": [0, 80], "cols": [0, 90],
                  "value": 255},
                 {"bands": [4], "rows": [0, 80], "cols": [0, 30],
                  "value": 0}]},
    # A fourth band GDAL calls alpha and that holds data.
    {"name": "rgbnir8.tif", "width": 90, "height": 80, "bands": 4,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0),
     "pattern": noise(24, 170, 0)},
    {"name": "mask8.tif", "width": 80, "height": 80, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0),
     "pattern": noise(25),
     "mask": {"internal": True,
              "patches": [{"rows": [0, 40], "cols": [0, 80], "value": 0}]}},
    {"name": "ext/masked8.tif", "width": 80, "height": 80, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0),
     "pattern": noise(26),
     "mask": {"internal": False,
              "patches": [{"rows": [0, 80], "cols": [40, 80], "value": 0}]}},
    {"name": "u16.tif", "width": 110, "height": 90, "bands": 3,
     "dtype": "uint16", "crs": UTM33, "transform": north(2.0),
     "nodata": 65535, "pattern": noise(4, 3000, 500),
     "patches": [{"rows": [0, 30], "cols": [0, 40], "value": 65535},
                 {"bands": [2], "rows": [40, 60], "cols": [50, 90],
                  "value": 65535},
                 {"rows": [70, 80], "cols": [90, 100], "value": 60000}]},
    {"name": "f32.tif", "width": 100, "height": 90, "bands": 1,
     "dtype": "float32", "crs": UTM33, "transform": north(2.0),
     "options": {"compress": "lzw"}, "nodata": "nan",
     "pattern": noise(9, 4001, -2000, scale=[1, 64]),
     "patches": [{"rows": [10, 30], "cols": [10, 40], "value": "nan"},
                 {"rows": [40, 50], "cols": [50, 60], "value": "inf"},
                 {"rows": [60, 70], "cols": [20, 30], "value": "-inf"}]},
    # No nodata value: a float that is not finite is no data where the
    # band is drawn, and only there.
    {"name": "f64x2.tif", "width": 80, "height": 70, "bands": 2,
     "dtype": "float64", "crs": UTM33, "transform": north(2.0),
     "pattern": noise(10, 100001, 0, scale=[1, 100000]),
     "patches": [{"bands": [1], "rows": [0, 20], "cols": [0, 30],
                  "value": "nan"},
                 {"bands": [2], "rows": [30, 60], "cols": [30, 70],
                  "value": "nan"},
                 {"bands": [1], "rows": [40, 44], "cols": [40, 44],
                  "value": "inf"}]},
    {"name": "five16.tif", "width": 80, "height": 70, "bands": 5,
     "dtype": "int16", "crs": UTM33, "transform": north(1.5),
     "options": {"compress": "lzw", "interleave": "band"},
     "nodata": -32768,
     "pattern": {"kind": "ramp", "kx": 30, "ky": -12, "kb": 211, "kd": 5,
                 "mod": 9000, "offset": -4500},
     "patches": [{"rows": [0, 25], "cols": [0, 30], "value": -32768},
                 {"bands": [4], "rows": [30, 60], "cols": [40, 70],
                  "value": -32768},
                 {"bands": [1, 2, 3], "rows": [30, 40], "cols": [0, 20],
                  "value": -32768}]},
    # A colour table: values 6 and 7 have no colour, 255 is no data.
    {"name": "palette.tif", "width": 80, "height": 70, "bands": 1,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0), "nodata": 255,
     "pattern": noise(5, 8, 0), "colormap": PALETTE,
     "patches": [{"rows": [0, 20], "cols": [0, 25], "value": 255}]},
    {"name": "small.tif", "width": 20, "height": 15, "bands": 1,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0),
     "pattern": noise(6)},
    # The stretch to the last bit. The exports' read works its scale out
    # in single precision, the read through Display Settings in double; a
    # low of 0.3 and a high of 77777.7 (the bands at the top and bottom,
    # wide enough to be the 2nd and 98th percentiles) give two scales one
    # step apart, and each value in the row below is a grey level darker
    # by the first than by the second.
    {"name": "f32_edge.tif", "width": 40, "height": 30, "bands": 1,
     "dtype": "float32", "crs": UTM18, "transform": north(1.0),
     "pattern": {"kind": "constant", "value": 40000},
     "patches": [{"rows": [0, 4], "cols": [0, 40], "value": EDGE_LOW},
                 {"rows": [26, 30], "cols": [0, 40], "value": EDGE_HIGH}]
     + [{"rows": [10, 11], "cols": [5 + i, 6 + i], "value": value}
        for i, value in enumerate(EDGE_VALUES)]},
    # A colour table whose nodata value has a colour of its own, one with
    # nothing but nodata, and an image of nothing but its nodata value.
    {"name": "palette_zero.tif", "width": 60, "height": 50, "bands": 1,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0), "nodata": 0,
     "pattern": noise(7, 6, 0), "colormap": PALETTE},
    {"name": "palette_void.tif", "width": 60, "height": 50, "bands": 1,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0), "nodata": 3,
     "pattern": {"kind": "constant", "value": 3}, "colormap": PALETTE},
    {"name": "void8.tif", "width": 60, "height": 50, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0), "nodata": 7,
     "pattern": {"kind": "constant", "value": 7}},
    # -- larger than the overview window shows them ---------------------------
    {"name": "big8.tif", "width": 700, "height": 500, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(0.5),
     "options": {"compress": "deflate", "tiled": True, "blockxsize": 256,
                 "blockysize": 256},
     "pattern": {"kind": "ramp", "kx": 3, "ky": 5, "kb": 60, "kd": 7,
                 "mod": 256, "offset": 0},
     "overviews": {"factors": [2, 4], "resampling": "average"}},
    {"name": "big8_plain.tif", "width": 330, "height": 250, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(0.5),
     "options": {"interleave": "band"}, "pattern": noise(31)},
    {"name": "big16.tif", "width": 300, "height": 260, "bands": 1,
     "dtype": "uint16", "crs": UTM18, "transform": north(0.5), "nodata": 0,
     "pattern": noise(32, 5000, 100),
     "patches": [{"rows": [0, 60], "cols": [0, 80], "value": 0}],
     "overviews": {"factors": [2], "resampling": "nearest"}},
    # Taller than wide: the width is the side that is rounded.
    {"name": "tall8.tif", "width": 90, "height": 200, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(0.5),
     "pattern": noise(34)},
    {"name": "bigpal.tif", "width": 260, "height": 200, "bands": 1,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0), "nodata": 255,
     "pattern": noise(33, 6, 0), "colormap": PALETTE,
     "patches": [{"rows": [150, 200], "cols": [0, 90], "value": 255}],
     "overviews": {"factors": [2], "resampling": "nearest"}},
    # -- where a file lies on the map -----------------------------------------
    {"name": "turned.tif", "width": 140, "height": 120, "bands": 3,
     "dtype": "uint8", "crs": UTM33, "transform": turned(30.0),
     "pattern": noise(41, 170, 30)},
    {"name": "u16_turned.tif", "width": 130, "height": 110, "bands": 3,
     "dtype": "uint16", "crs": UTM33, "transform": turned(-75.0, 2.0),
     "pattern": noise(42, 3000, 500)},
    {"name": "palette_turned.tif", "width": 90, "height": 80, "bands": 1,
     "dtype": "uint8", "crs": UTM33, "transform": turned(20.0, 1.0),
     "pattern": noise(43, 6, 0), "colormap": PALETTE},
    {"name": "rgba_turned.tif", "width": 90, "height": 80, "bands": 4,
     "dtype": "uint8", "crs": UTM33, "transform": turned(-12.0, 1.0),
     "options": {"photometric": "RGB", "alpha": "YES"},
     "pattern": noise(44, 170, 30),
     "patches": [{"bands": [4], "rows": [0, 80], "cols": [0, 90],
                  "value": 255},
                 {"bands": [4], "rows": [0, 80], "cols": [0, 40],
                  "value": 0}]},
    # Degrees at 60 north: a pixel is twice as tall as it is wide on the
    # map.
    {"name": "degrees.tif", "width": 160, "height": 140, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:4326",
     "transform": [0.0001, 0.0, 10.0, 0.0, -0.0001, 60.0],
     "pattern": noise(45)},
    {"name": "wide.tif", "width": 200, "height": 60, "bands": 3,
     "dtype": "uint8", "crs": UTM18,
     "transform": [0.25, 0.0, 520000.0, 0.0, -1.0, 4650000.0],
     "pattern": noise(46)},
    {"name": "sheared.tif", "width": 120, "height": 100, "bands": 3,
     "dtype": "uint8", "crs": UTM18,
     "transform": [0.8, 0.3, 520000.0, 0.1, -0.9, 4650000.0],
     "pattern": noise(47)},
    # South up: rows run north.
    {"name": "mirrored.tif", "width": 100, "height": 90, "bands": 3,
     "dtype": "uint8", "crs": UTM18,
     "transform": [1.0, 0.0, 520000.0, 0.0, 1.0, 4650000.0],
     "pattern": noise(48)},
    {"name": "mercator.tif", "width": 150, "height": 150, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:3857",
     "transform": [2.0, 0.0, 1113000.0, 0.0, -2.0, 8400000.0],
     "pattern": noise(49)},
    # Another datum: the map's coordinates go through a datum shift.
    {"name": "osgb.tif", "width": 120, "height": 100, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:27700",
     "transform": [1.0, 0.0, 530000.0, 0.0, -1.0, 180000.0],
     "pattern": noise(50)},
    # Written across 180 degrees, on either side of it.
    {"name": "past180.tif", "width": 100, "height": 80, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:4326",
     "transform": [0.0001, 0.0, 179.995, 0.0, -0.0001, -16.0],
     "pattern": noise(51)},
    {"name": "before180.tif", "width": 100, "height": 80, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:4326",
     "transform": [0.0001, 0.0, -180.005, 0.0, -0.0001, 52.0],
     "pattern": noise(52)},
    # At the origin of its system, rows running south: the part read can
    # have the transform rasterio takes for "no transform at all".
    {"name": "origin.tif", "width": 60, "height": 50, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:3857",
     "transform": [1.0, 0.0, -10.0, 0.0, -1.0, 20.0],
     "pattern": noise(53)},
    # Pixels of ten kilometres far north: the map's grid is curved against
    # the file's, more than the warp may take for straight.
    {"name": "coarse.tif", "width": 60, "height": 60, "bands": 3,
     "dtype": "uint8", "crs": UTM33,
     "transform": [10000.0, 0.0, 300000.0, 0.0, -10000.0, 8700000.0],
     "pattern": noise(59)},
    {"name": "coarse_turned.tif", "width": 60, "height": 60, "bands": 3,
     "dtype": "uint8", "crs": UTM33,
     "transform": turned(25.0, 10000.0, 400000.0, 8600000.0),
     "pattern": noise(60)},
    # No map to turn to.
    {"name": "nogeo.tif", "width": 70, "height": 60, "bands": 3,
     "dtype": "uint8", "pattern": noise(54)},
    {"name": "untransformed.tif", "width": 70, "height": 60, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "pattern": noise(55)},
    {"name": "nocrs.tif", "width": 70, "height": 60, "bands": 3,
     "dtype": "uint8", "transform": north(1.0), "pattern": noise(56)},
    # Latitudes no place on earth has, and a transform that folds the
    # image onto a line.
    {"name": "beyond.tif", "width": 40, "height": 40, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:4326",
     "transform": [0.001, 0.0, 10.0, 0.0, -0.001, 95.0],
     "pattern": noise(57)},
    {"name": "folded.tif", "width": 60, "height": 50, "bands": 3,
     "dtype": "uint8", "crs": UTM18,
     "transform": [1.0, 1.0, 520000.0, 1.0, 1.0, 4650000.0],
     "pattern": noise(58)},
]

DEFAULT = D.DisplaySettings()
SWAPPED = D.DisplaySettings(bands=(3, 2, 1))
REPEATED = D.DisplaySettings(bands=(2, 2, 1))
SINGLE2 = D.DisplaySettings(mode=D.MODE_SINGLE, band=2)
BRIGHT = D.DisplaySettings(channels=(
    D.ChannelAdjust(brightness=40, contrast=20, gamma=1.4),
    D.ChannelAdjust(brightness=-10),
    D.ChannelAdjust(hidden=True)))
SINGLE_BRIGHT = D.DisplaySettings(
    mode=D.MODE_SINGLE, band=1,
    channels=(D.ChannelAdjust(brightness=30, contrast=-20),
              D.ChannelAdjust(), D.ChannelAdjust()))
NARROW = D.DisplaySettings(stretch=D.Stretch(D.STRETCH_PERCENTILE, 5.0, 95.0))
RANGE = D.DisplaySettings(stretch=D.Stretch(D.STRETCH_RANGE, 600.0, 3200.0))
UNIT = D.DisplaySettings(stretch=D.Stretch(D.STRETCH_RANGE, 0.0, 1.0))
NO_PALETTE = D.DisplaySettings(palette=False)
PALETTE_BRIGHT = D.DisplaySettings(channels=(
    D.ChannelAdjust(brightness=25), D.ChannelAdjust(brightness=25),
    D.ChannelAdjust(brightness=25)))
FAR_BANDS = D.DisplaySettings(bands=(5, 4, 9))
SINGLE4 = D.DisplaySettings(mode=D.MODE_SINGLE, band=4)

# (image, x, y, size, settings)
SNIPPETS = [
    ("rgb8.tif", 60.2, 50.7, 32, DEFAULT),
    ("rgb8.tif", 10.5, 11.5, 32, DEFAULT),      # halves go to the even pixel
    ("rgb8.tif", 11.5, 10.5, 32, DEFAULT),
    ("rgb8.tif", 0.0, 0.0, 48, DEFAULT),
    ("rgb8.tif", 119.9, 99.9, 48, DEFAULT),
    ("rgb8.tif", 60.0, 50.0, 31, DEFAULT),      # an odd size
    ("rgb8.tif", 60.0, 50.0, 500, DEFAULT),     # larger than the image
    ("rgb8.tif", 60.0, 50.0, 1, DEFAULT),
    ("rgb8.tif", 60.0, 50.0, 0, DEFAULT),
    ("rgb8.tif", -40.0, 300.0, 32, DEFAULT),    # a label outside the image
    ("rgb8.tif", 60.2, 50.7, 32, SWAPPED),
    ("rgb8.tif", 60.2, 50.7, 32, REPEATED),
    ("rgb8.tif", 60.2, 50.7, 32, SINGLE2),
    ("rgb8.tif", 60.2, 50.7, 32, BRIGHT),
    ("rgb8.tif", 60.2, 50.7, 32, SINGLE_BRIGHT),
    ("rgb8.tif", 60.2, 50.7, 32, RANGE),        # 8-bit: drawn as stored
    ("grey8.tif", 30.0, 25.0, 32, DEFAULT),
    ("grey8.tif", 30.0, 25.0, 32, BRIGHT),
    ("two8.tif", 30.0, 25.0, 32, DEFAULT),
    ("two8.tif", 30.0, 25.0, 32, SINGLE2),
    ("small.tif", 10.0, 7.0, 64, DEFAULT),      # clamped to the image
    ("small.tif", 3.0, 12.0, 16, DEFAULT),
    ("holes8.tif", 25.0, 20.0, 32, DEFAULT),    # nothing but the hole
    ("holes8.tif", 50.0, 40.0, 32, DEFAULT),    # the hole's corner
    ("holes8.tif", 80.0, 65.0, 32, DEFAULT),    # dark water
    ("holes8.tif", 25.0, 20.0, 32, SWAPPED),
    ("holes8.tif", 50.0, 40.0, 32, SWAPPED),
    ("holes8.tif", 50.0, 40.0, 32, BRIGHT),
    ("rgba8.tif", 15.0, 40.0, 24, DEFAULT),     # all transparent
    ("rgba8.tif", 30.0, 40.0, 32, DEFAULT),
    ("rgba8.tif", 30.0, 40.0, 32, SWAPPED),
    ("rgba8.tif", 15.0, 40.0, 24, SINGLE2),
    ("rgbnir8.tif", 45.0, 40.0, 32, DEFAULT),
    ("rgbnir8.tif", 45.0, 40.0, 32, SINGLE4),
    ("mask8.tif", 40.0, 20.0, 32, DEFAULT),     # all masked
    ("mask8.tif", 40.0, 40.0, 32, DEFAULT),
    ("mask8.tif", 40.0, 40.0, 32, BRIGHT),
    ("ext/masked8.tif", 60.0, 40.0, 32, DEFAULT),
    ("ext/masked8.tif", 40.0, 40.0, 32, DEFAULT),
    ("u16.tif", 55.0, 45.0, 32, DEFAULT),
    ("u16.tif", 20.0, 15.0, 24, DEFAULT),       # nothing but nodata
    ("u16.tif", 40.0, 30.0, 32, DEFAULT),
    ("u16.tif", 70.0, 50.0, 32, DEFAULT),       # nodata in the green alone
    ("u16.tif", 95.0, 75.0, 32, DEFAULT),       # brighter than the stretch
    ("u16.tif", 55.0, 45.0, 32, NARROW),
    ("u16.tif", 55.0, 45.0, 32, RANGE),
    ("u16.tif", 40.0, 30.0, 32, SWAPPED),
    ("u16.tif", 70.0, 50.0, 32, SINGLE2),
    ("u16.tif", 55.0, 45.0, 32, BRIGHT),
    ("f32.tif", 50.0, 45.0, 32, DEFAULT),
    ("f32.tif", 25.0, 20.0, 16, DEFAULT),       # nothing but NaN
    ("f32.tif", 40.0, 30.0, 32, DEFAULT),
    ("f32.tif", 55.0, 45.0, 32, DEFAULT),       # +inf
    ("f32.tif", 25.0, 65.0, 32, DEFAULT),       # -inf
    ("f32.tif", 55.0, 45.0, 32, NARROW),
    ("f32.tif", 55.0, 45.0, 32, RANGE),
    ("f32.tif", 55.0, 45.0, 32, SINGLE_BRIGHT),
    ("f64x2.tif", 40.0, 35.0, 32, DEFAULT),
    ("f64x2.tif", 15.0, 10.0, 16, DEFAULT),     # band 1 all NaN
    ("f64x2.tif", 50.0, 45.0, 24, DEFAULT),     # band 2 NaN: not drawn
    ("f64x2.tif", 50.0, 45.0, 24, SINGLE2),     # ... and drawn
    ("f64x2.tif", 42.0, 42.0, 16, UNIT),
    ("f64x2.tif", 42.0, 42.0, 16, DEFAULT),
    ("five16.tif", 40.0, 35.0, 32, DEFAULT),
    ("five16.tif", 15.0, 12.0, 16, DEFAULT),    # every band at nodata
    ("five16.tif", 10.0, 35.0, 16, DEFAULT),    # the first three only
    ("five16.tif", 55.0, 45.0, 24, DEFAULT),    # the fourth only
    ("five16.tif", 40.0, 35.0, 32, FAR_BANDS),
    ("five16.tif", 55.0, 45.0, 24, SINGLE4),
    ("five16.tif", 10.0, 35.0, 16, FAR_BANDS),
    ("palette.tif", 40.0, 35.0, 32, DEFAULT),
    ("palette.tif", 12.0, 10.0, 16, DEFAULT),   # nothing but nodata
    ("palette.tif", 25.0, 20.0, 32, DEFAULT),
    ("palette.tif", 25.0, 20.0, 32, PALETTE_BRIGHT),
    ("palette.tif", 25.0, 20.0, 32, NO_PALETTE),
    ("palette.tif", 25.0, 20.0, 32, SINGLE_BRIGHT),
    ("palette.tif", 25.0, 20.0, 32, SWAPPED),   # bands chosen: no palette
    ("f32_edge.tif", 20.0, 15.0, 64, DEFAULT),
    ("f32_edge.tif", 20.0, 15.0, 64, NARROW),
    ("f32_edge.tif", 20.0, 15.0, 64, SINGLE_BRIGHT),
    ("palette_zero.tif", 30.0, 25.0, 32, DEFAULT),
    ("palette_zero.tif", 30.0, 25.0, 32, PALETTE_BRIGHT),
    ("palette_zero.tif", 30.0, 25.0, 32, NO_PALETTE),
    ("palette_void.tif", 30.0, 25.0, 32, DEFAULT),
    ("palette_void.tif", 30.0, 25.0, 32, NO_PALETTE),
    ("void8.tif", 30.0, 25.0, 32, DEFAULT),
    ("void8.tif", 30.0, 25.0, 32, SWAPPED),
    ("missing.tif", 10.0, 10.0, 32, DEFAULT),
    ("junk.tif", 10.0, 10.0, 32, DEFAULT),
]

# (image, x0, y0, w, h, settings)
WINDOWS = [
    ("rgb8.tif", 0, 0, 120, 100, DEFAULT),
    ("rgb8.tif", 37, 21, 50, 9, DEFAULT),
    ("rgb8.tif", 37, 21, 50, 9, BRIGHT),
    ("rgb8.tif", 100, 90, 40, 40, DEFAULT),     # runs off the image
    ("rgb8.tif", -5, 0, 20, 20, DEFAULT),
    ("rgb8.tif", 10, 10, 0, 5, DEFAULT),
    ("u16.tif", 30, 20, 40, 30, DEFAULT),
    ("u16.tif", 30, 20, 40, 30, RANGE),
    ("u16.tif", 0, 0, 40, 30, DEFAULT),
    ("f32.tif", 5, 5, 60, 70, DEFAULT),
    ("palette.tif", 0, 0, 80, 70, DEFAULT),
    ("palette.tif", 0, 0, 25, 20, DEFAULT),
    ("rgba8.tif", 20, 0, 30, 10, DEFAULT),
    ("missing.tif", 0, 0, 10, 10, DEFAULT),
]

# (image, x, y, size)
RAW = [
    ("rgb8.tif", 60.2, 50.7, 32),
    ("rgb8.tif", 0.0, 0.0, 500),
    ("rgb8.tif", 60.0, 50.0, 0),
    ("holes8.tif", 50.0, 40.0, 16),
    ("u16.tif", 40.0, 30.0, 24),
    ("f32.tif", 40.0, 30.0, 32),
    ("f64x2.tif", 42.0, 42.0, 16),
    ("five16.tif", 10.0, 35.0, 16),
    ("palette.tif", 25.0, 20.0, 16),
    ("small.tif", 10.0, 7.0, 64),
    ("rgba8.tif", 30.0, 40.0, 16),
    ("nogeo.tif", 35.0, 30.0, 16),
    ("missing.tif", 10.0, 10.0, 32),
    ("junk.tif", 10.0, 10.0, 32),
]

# (image, max_side, settings)
OVERVIEWS = [
    ("big8.tif", 1600, DEFAULT),
    ("big8.tif", 350, DEFAULT),
    ("big8.tif", 175, DEFAULT),
    ("big8.tif", 100, DEFAULT),
    ("big8.tif", 99, SWAPPED),
    ("big8.tif", 64, BRIGHT),
    ("big8.tif", 3, DEFAULT),
    ("big8.tif", 1, SINGLE2),
    ("big8_plain.tif", 100, DEFAULT),
    ("big8_plain.tif", 77, REPEATED),
    ("big8_plain.tif", 330, DEFAULT),
    ("big16.tif", 1600, DEFAULT),
    ("big16.tif", 150, DEFAULT),
    ("big16.tif", 64, NARROW),
    ("big16.tif", 64, RANGE),
    ("big16.tif", 64, SINGLE_BRIGHT),
    ("bigpal.tif", 1600, DEFAULT),
    ("bigpal.tif", 130, DEFAULT),
    ("bigpal.tif", 50, PALETTE_BRIGHT),
    ("bigpal.tif", 50, NO_PALETTE),
    ("f32.tif", 40, DEFAULT),
    ("f64x2.tif", 30, SINGLE2),
    ("rgba8.tif", 45, DEFAULT),
    ("small.tif", 1600, DEFAULT),
    ("tall8.tif", 100, DEFAULT),
    ("tall8.tif", 50, DEFAULT),         # 22.5 wide: halves go to the even
    ("tall8.tif", 30, DEFAULT),         # 13.5 wide
    ("tall8.tif", 37, SWAPPED),
    ("palette_zero.tif", 40, DEFAULT),
    ("palette_void.tif", 40, DEFAULT),  # nothing but nodata: drawn all the same
    ("palette_void.tif", 40, PALETTE_BRIGHT),
    ("void8.tif", 40, DEFAULT),
    ("void8.tif", 40, SWAPPED),
    ("f32_edge.tif", 1600, DEFAULT),
]

# (image, x, y, size, settings)
HOVER = [
    ("turned.tif", 70.0, 60.0, 40, DEFAULT),
    ("turned.tif", 70.3, 60.8, 41, DEFAULT),
    ("turned.tif", 70.0, 60.0, 96, DEFAULT),
    ("turned.tif", 2.0, 3.0, 40, DEFAULT),          # a corner: black beyond
    ("turned.tif", 139.5, 119.5, 40, DEFAULT),
    ("turned.tif", 70.0, 60.0, 150, DEFAULT),       # the whole image, small
    ("turned.tif", 70.0, 60.0, 1, DEFAULT),
    ("turned.tif", 70.0, 60.0, 0, DEFAULT),
    ("turned.tif", 70.0, 60.0, 40, SWAPPED),
    ("turned.tif", 70.0, 60.0, 40, BRIGHT),
    ("turned.tif", 500.0, 60.0, 40, DEFAULT),       # a label off the image
    ("turned.tif", 150.0, 60.0, 40, DEFAULT),       # ... and just off it
    ("u16_turned.tif", 65.0, 55.0, 40, DEFAULT),
    ("u16_turned.tif", 65.0, 55.0, 40, RANGE),
    ("palette_turned.tif", 45.0, 40.0, 40, DEFAULT),
    ("palette_turned.tif", 45.0, 40.0, 40, NO_PALETTE),
    ("palette_turned.tif", 45.0, 40.0, 40, PALETTE_BRIGHT),
    ("rgba_turned.tif", 40.0, 40.0, 40, DEFAULT),
    ("rgba_turned.tif", 10.0, 40.0, 20, DEFAULT),   # all transparent
    ("degrees.tif", 80.0, 70.0, 40, DEFAULT),
    ("degrees.tif", 80.4, 70.6, 96, DEFAULT),
    ("degrees.tif", 0.0, 0.0, 40, DEFAULT),
    ("wide.tif", 100.0, 30.0, 40, DEFAULT),
    ("wide.tif", 190.0, 55.0, 40, DEFAULT),
    ("sheared.tif", 60.0, 50.0, 40, DEFAULT),
    ("mirrored.tif", 50.0, 45.0, 40, DEFAULT),
    ("mercator.tif", 75.0, 75.0, 40, DEFAULT),
    ("mercator.tif", 75.5, 75.5, 40, DEFAULT),
    ("osgb.tif", 60.0, 50.0, 40, DEFAULT),
    ("past180.tif", 50.0, 40.0, 40, DEFAULT),
    ("past180.tif", 80.0, 40.0, 40, DEFAULT),       # east of 180 degrees
    ("past180.tif", 20.0, 40.0, 40, DEFAULT),
    ("before180.tif", 50.0, 40.0, 40, DEFAULT),
    ("before180.tif", 20.0, 40.0, 40, DEFAULT),     # west of -180 degrees
    ("origin.tif", 30.0, 25.0, 40, DEFAULT),
    ("origin.tif", 32.0, 42.0, 40, DEFAULT),        # the part read starts at
    ("origin.tif", 40.0, 40.0, 30, DEFAULT),        # the system's origin
    ("rgb8.tif", 60.2, 50.7, 40, DEFAULT),
    ("grey8.tif", 30.0, 25.0, 40, DEFAULT),
    ("f32.tif", 55.0, 45.0, 40, DEFAULT),
    ("holes8.tif", 50.0, 40.0, 40, DEFAULT),
    ("holes8.tif", 20.0, 15.0, 12, DEFAULT),        # nothing but the hole
    ("coarse.tif", 30.0, 30.0, 40, DEFAULT),
    ("coarse.tif", 12.0, 45.0, 48, DEFAULT),
    ("coarse_turned.tif", 30.0, 30.0, 40, DEFAULT),
    ("coarse_turned.tif", 30.0, 30.0, 40, BRIGHT),
    ("palette_zero.tif", 30.0, 25.0, 40, DEFAULT),
    ("void8.tif", 30.0, 25.0, 40, DEFAULT),
    ("nogeo.tif", 35.0, 30.0, 40, DEFAULT),
    ("untransformed.tif", 35.0, 30.0, 40, DEFAULT),
    ("nocrs.tif", 35.0, 30.0, 40, DEFAULT),
    ("beyond.tif", 20.0, 20.0, 24, DEFAULT),
    ("folded.tif", 30.0, 25.0, 24, DEFAULT),
    ("missing.tif", 10.0, 10.0, 40, DEFAULT),
    ("junk.tif", 10.0, 10.0, 40, DEFAULT),
]


# (cursor, the window's size, the screen's usable area: left, top, width,
# height - or None for no screen known)
SCREEN = (0, 0, 1920, 1040)
LEFT_SCREEN = (-1920, 0, 1920, 1080)
PLACES = [
    ((500, 400), (136, 160), SCREEN),
    ((1800, 400), (136, 160), SCREEN),          # no room to the right
    ((500, 1000), (136, 160), SCREEN),          # no room below
    ((1900, 1030), (136, 160), SCREEN),
    ((1767, 863), (136, 160), SCREEN),          # touches both edges: stays
    ((1768, 863), (136, 160), SCREEN),
    ((1767, 864), (136, 160), SCREEN),
    ((40, 30), (300, 300), (0, 0, 200, 200)),   # larger than the screen
    ((-1500, 300), (136, 160), LEFT_SCREEN),
    ((-30, 1060), (136, 160), LEFT_SCREEN),
    ((-1915, 5), (136, 160), LEFT_SCREEN),
    ((500, 400), (136, 160), None),
    ((-70, -90), (136, 160), None),
]


class FakeScreen:
    def __init__(self, area):
        self.area = QRect(*area)

    def availableGeometry(self):
        return self.area


class FakeApplication:
    """The screens HoverSnippet._place asks about."""
    area = None

    @staticmethod
    def screenAt(_where):
        return (FakeScreen(FakeApplication.area)
                if FakeApplication.area else None)

    @staticmethod
    def primaryScreen():
        return None


def places():
    real = H.QApplication
    H.QApplication = FakeApplication
    try:
        out = []
        for cursor, size, area in PLACES:
            FakeApplication.area = area
            put = H.HoverSnippet._place(QPoint(*cursor), QSize(*size))
            out.append({"cursor": list(cursor), "size": list(size),
                        "screen": None if area is None else list(area),
                        "place": [put.x(), put.y()]})
        return out
    finally:
        H.QApplication = real


# The bytes of a warped snippet are kept up to this size; a larger one is
# told by its SHA-256 alone.
RAW_KEPT_TO = 48


def spots(height, width):
    return [(0, 0), (height // 2, width // 2), (height - 1, width - 1),
            (height // 3, (2 * width) // 3)]


def picture(arr):
    """What tells one picture: its shape, its bytes' SHA-256, a few of its
    pixels. None for no picture."""
    if arr is None:
        return {"shape": None}
    arr = np.ascontiguousarray(arr)
    assert arr.dtype == np.uint8 and arr.ndim == 3 and arr.shape[2] == 3
    height, width = arr.shape[:2]
    return {"shape": [height, width],
            "sha256": hashlib.sha256(arr.tobytes()).hexdigest(),
            "samples": [[int(v) for v in arr[r, c]]
                        for r, c in spots(height, width)]
            if height and width else []}


def path_of(name):
    return (SRC / name).as_posix()


class Spy:
    """What read_map_oriented_snippet did on the way to its picture."""

    def __init__(self):
        self.real_window = H.read_display_window
        self.real_reproject = H.reproject
        self.real_snippet = H.read_label_snippet
        H.read_display_window = self.window
        H.reproject = self.reproject
        H.read_label_snippet = self.snippet
        self.reset()

    def reset(self):
        self.read = None
        self.source_transform = None
        self.output_transform = None
        self.resampling = None
        self.as_it_lies = False

    def window(self, path, x0, y0, w, h, display=None):
        self.read = [int(x0), int(y0), int(w), int(h)]
        return self.real_window(path, x0, y0, w, h, display=display)

    def reproject(self, source, destination, **kw):
        self.source_transform = list(kw["src_transform"])[:6]
        self.output_transform = list(kw["dst_transform"])[:6]
        self.resampling = kw["resampling"].name
        assert kw["dst_nodata"] == 0 and kw["dst_crs"] == H.MAP_CRS
        return self.real_reproject(source, destination, **kw)

    def snippet(self, *args, **kw):
        self.as_it_lies = True
        return self.real_snippet(*args, **kw)


def main():
    images = []
    for recipe in RECIPES:
        path = rr.write_image(recipe, SRC)
        images.append({"recipe": recipe, "describe": rr.describe(path)})
    (SRC / "junk.tif").write_text("not a TIFF at all")

    snippets = []
    for name, x, y, size, display in SNIPPETS:
        arr = S.read_label_snippet(path_of(name), x, y, size, display=display)
        snippets.append({"image": name, "x": x, "y": y, "size": size,
                         "settings": display.to_dict(), **picture(arr)})

    windows = []
    for name, x0, y0, w, h, display in WINDOWS:
        arr = S.read_display_window(path_of(name), x0, y0, w, h,
                                    display=display)
        windows.append({"image": name, "window": [x0, y0, w, h],
                        "settings": display.to_dict(), **picture(arr)})

    raw = []
    for name, x, y, size in RAW:
        found = S.read_label_window_raw(path_of(name), x, y, size)
        entry = {"image": name, "x": x, "y": y, "size": size}
        if found is None:
            entry["frame"] = None
        else:
            data, frame, nodata = found
            entry.update(
                frame=[int(v) for v in frame], dtype=str(data.dtype),
                bands=int(data.shape[0]), nodata=rr._value(nodata),
                pixels=[rr._digest(band.astype(np.float64))
                        for band in data],
                samples=[[rr._value(data[b, r, c])
                          for b in range(data.shape[0])]
                         for r, c in spots(*data.shape[1:])]
                if data.shape[1] and data.shape[2] else [])
        raw.append(entry)

    overviews = []
    for name, max_side, display in OVERVIEWS:
        D.set_resolver(lambda _path, display=display: display)
        arr, factor = S.read_image_overview(path_of(name), max_side)
        overviews.append({"image": name, "max_side": max_side,
                          "settings": display.to_dict(),
                          "factor": float(factor), **picture(arr)})
    D.set_resolver(None)

    spy = Spy()
    hover = []
    blob = bytearray()
    for name, x, y, size, display in HOVER:
        spy.reset()
        arr = H.read_map_oriented_snippet(path_of(name), x, y, size,
                                          display=display)
        entry = {"image": name, "x": x, "y": y, "size": size,
                 "settings": display.to_dict(),
                 "as_it_lies": spy.as_it_lies, "read": spy.read,
                 "source_transform": spy.source_transform,
                 "output_transform": spy.output_transform,
                 "resampling": spy.resampling, **picture(arr)}
        if (arr is not None and spy.resampling is not None
                and size <= RAW_KEPT_TO):
            entry["offset"] = len(blob)
            entry["length"] = arr.size
            blob += np.ascontiguousarray(arr).tobytes()
        hover.append(entry)

    # The switch (View > Hover Snippet > Oriented as on the map) and
    # Waterfall, which shows images as stored.
    looks = []
    for north_up in (True, False):
        for raw_display in (False, True):
            H.set_north_up(north_up)
            H.set_raw_display(raw_display)
            spy.reset()
            arr = H.read_hover_snippet(path_of("turned.tif"), 70.0, 60.0,
                                       40, display=DEFAULT)
            looks.append({"north_up": north_up, "raw_display": raw_display,
                          "oriented": H.oriented(),
                          "as_it_lies": spy.as_it_lies,
                          "warped": spy.resampling is not None,
                          **picture(arr)})
    H.set_raw_display(False)

    cases = {
        "images": images, "snippets": snippets, "windows": windows,
        "raw": raw, "overviews": overviews, "hover": hover, "looks": looks,
        "places": places(),
        "constants": {"sizes": list(H.HOVER_SIZES),
                      "default": H.DEFAULT_HOVER_PX, "offset": H.OFFSET_PX,
                      "size_key": H.HOVER_KEY, "north_up_key": H.NORTH_UP_KEY,
                      "overview_side": 1600},
    }
    text = json.dumps(cases, indent=1, ensure_ascii=True)
    (OUT / "cases.json").write_text(text, encoding="utf-8", newline="\n")
    (OUT / "expected.bin").write_bytes(bytes(blob))
    print(f"{len(images)} images, {len(snippets)} snippets, "
          f"{len(windows)} windows, {len(raw)} raw, {len(overviews)} "
          f"overviews, {len(hover)} hover, {len(text) / 1e3:.0f} kB + "
          f"{len(blob) / 1e3:.0f} kB")
    for entry in snippets:
        if entry["shape"] is None:
            print("no snippet:", entry["image"], entry["x"], entry["y"],
                  entry["size"], entry["settings"].get("mode"))
    for entry in hover:
        print(entry["image"], entry["x"], entry["y"], entry["size"],
              "as it lies" if entry["as_it_lies"] else "",
              entry["read"], entry["resampling"], entry["shape"],
              None if entry["output_transform"] is None
              else [round(v, 3) for v in entry["output_transform"]])
    for entry in looks:
        print(entry["north_up"], entry["raw_display"], entry["oriented"],
              entry["as_it_lies"], entry["warped"])
    for entry in cases["places"]:
        print(entry["cursor"], entry["size"], entry["screen"], "->",
              entry["place"])
    assert not math.isnan(cases["overviews"][0]["factor"])
    shutil.rmtree(WORK, ignore_errors=True)


main()
