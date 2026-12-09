"""The square of ground and the resampled image, as the Python app's
app/detection/snippet.py makes them, for the C++ port (core/snippet_spec,
raster/pillow_resample, raster/resampled).

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_resampled_fixtures.py

It writes tests/fixtures/resampled/. The files are committed, so a C++
test run needs no Python; run this again only when those modules change.

  cases.json    pillow    PIL.Image.resize of RGB pictures made by formula
                          (pictures(): "formula" and "checker"), BOX and
                          BICUBIC, with and without a box, odd boxes, and
                          Pillow's errors
                images    the recipes of the test images (raster_recipes.py)
                          and what each holds once written
                specs     SnippetSpec: accepted or Python's error
                metres    metres_per_pixel and scale_of of ImageData built
                          from georeferencing (each with its to_dict, which
                          the C++ test reads back as its own image entry)
                sizes     resampled_size, halves included
                resampled Resampled(path, scale, display): its sizes and
                          factors, read() over rectangles inside, over every
                          edge and wholly outside, chips() and original()
  expected.bin  the bytes of every picture up to KEEP bytes, one after
                another (an entry says where: offset, length)

Every picture is told by its shape, the SHA-256 of its bytes and a few
pixels, and the small ones by their bytes: the C++ must match byte for
byte. No image is committed (the repository ignores *.tif).
"""
import hashlib
import json

import os
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np                                          # noqa: E402
import PIL                                                  # noqa: E402
from PIL import Image                                       # noqa: E402

from app import display_settings as D                       # noqa: E402
from app.detection import snippet as SN                     # noqa: E402
from app.labels import ImageData                            # noqa: E402
import raster_recipes as rr                                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "resampled"
OUT.mkdir(parents=True, exist_ok=True)
WORK = Path(tempfile.mkdtemp(prefix="geolabeller_resampled_oracle_"))
SRC = WORK / "src"
SRC.mkdir()

KEEP = 1200         # pictures up to this many bytes are kept whole

UTM18 = "EPSG:32618"
UTM33 = "EPSG:32633"


def north(pixel, east=500000.0, top=4650000.0):
    return [pixel, 0.0, east, 0.0, -pixel, top]


def noise(seed, mod=256, offset=0, **more):
    return {"kind": "noise", "seed": seed, "mod": mod, "offset": offset,
            **more}


PALETTE = [[20, 20, 60, 255], [220, 40, 40, 255], [40, 60, 220, 255],
           [250, 250, 0, 255], [0, 160, 90, 255], [255, 255, 255, 255]]

RECIPES = [
    {"name": "rgb8.tif", "width": 120, "height": 100, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(0.5),
     "options": {"compress": "deflate", "tiled": True, "blockxsize": 64,
                 "blockysize": 64},
     "pattern": noise(21)},
    {"name": "smooth8.tif", "width": 90, "height": 70, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0),
     "pattern": {"kind": "ramp", "kx": 3, "ky": 5, "kb": 60, "kd": 7,
                 "mod": 256, "offset": 0}},
    # The square the Python app's comment names: 32 px, enlarged 1.25 x.
    {"name": "sq32.tif", "width": 32, "height": 32, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(0.25),
     "pattern": noise(11)},
    {"name": "tiny.tif", "width": 5, "height": 4, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(2.0),
     "pattern": noise(12)},
    # No data: a hole where every band holds it.
    {"name": "holes8.tif", "width": 120, "height": 100, "bands": 3,
     "dtype": "uint8", "crs": UTM18, "transform": north(0.5), "nodata": 0,
     "pattern": noise(22, 200, 30),
     "patches": [{"rows": [0, 40], "cols": [0, 50], "value": 0}]},
    {"name": "u16.tif", "width": 110, "height": 90, "bands": 3,
     "dtype": "uint16", "crs": UTM33, "transform": north(2.0),
     "nodata": 65535, "pattern": noise(4, 3000, 500),
     "patches": [{"rows": [0, 30], "cols": [0, 40], "value": 65535},
                 {"bands": [2], "rows": [40, 60], "cols": [50, 90],
                  "value": 65535},
                 {"rows": [70, 80], "cols": [90, 100], "value": 60000}]},
    {"name": "palette.tif", "width": 80, "height": 70, "bands": 1,
     "dtype": "uint8", "crs": UTM18, "transform": north(1.0), "nodata": 255,
     "pattern": noise(5, 8, 0), "colormap": PALETTE,
     "patches": [{"rows": [0, 20], "cols": [0, 25], "value": 255}]},
    {"name": "five16.tif", "width": 80, "height": 70, "bands": 5,
     "dtype": "int16", "crs": UTM33, "transform": north(1.5),
     "options": {"compress": "lzw", "interleave": "band"},
     "nodata": -32768,
     "pattern": {"kind": "ramp", "kx": 30, "ky": -12, "kb": 211, "kd": 5,
                 "mod": 9000, "offset": -4500},
     "patches": [{"rows": [0, 25], "cols": [0, 30], "value": -32768}]},
    # Degrees at 60 north: a pixel is about half as wide as it is tall on
    # the ground, so the scale differs across and down.
    {"name": "degrees.tif", "width": 160, "height": 140, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:4326",
     "transform": [0.0001, 0.0, 10.0, 0.0, -0.0001, 60.0],
     "pattern": noise(45)},
]

DEFAULT = D.DisplaySettings()
SWAPPED = D.DisplaySettings(bands=(3, 2, 1))
SINGLE2 = D.DisplaySettings(mode=D.MODE_SINGLE, band=2)
BRIGHT = D.DisplaySettings(channels=(
    D.ChannelAdjust(brightness=40, contrast=20, gamma=1.4),
    D.ChannelAdjust(brightness=-10),
    D.ChannelAdjust(hidden=True)))
NARROW = D.DisplaySettings(stretch=D.Stretch(D.STRETCH_PERCENTILE, 5.0, 95.0))
RANGE = D.DisplaySettings(stretch=D.Stretch(D.STRETCH_RANGE, 600.0, 3200.0))
NO_PALETTE = D.DisplaySettings(palette=False)
PALETTE_BRIGHT = D.DisplaySettings(channels=(
    D.ChannelAdjust(brightness=25), D.ChannelAdjust(brightness=25),
    D.ChannelAdjust(brightness=25)))
CHOSEN = D.DisplaySettings(bands=(5, 2, 4))
SINGLE4 = D.DisplaySettings(mode=D.MODE_SINGLE, band=4,
                            stretch=D.Stretch(D.STRETCH_PERCENTILE, 1.0, 99.0))


# -- pictures made by formula, both programs alike ----------------------------

def picture_of(spec):
    """(h, w, 3) uint8 from a formula the C++ test repeats."""
    h, w = spec["height"], spec["width"]
    y, x = np.mgrid[0:h, 0:w].astype(np.int64)
    out = np.empty((h, w, 3), np.uint8)
    for c in range(3):
        if spec["kind"] == "formula":
            v = (x * 31 + y * 17 + c * 59 + (x * y) % 23 + (x ^ y)
                 + spec["salt"] * 7) % 256
        elif spec["kind"] == "checker":
            # Hard edges: the bicubic filter overshoots past 0 and 255.
            v = np.where(((x // spec["cell"]) + (y // spec["cell"]) + c) % 2,
                         255, 0)
        else:
            raise ValueError(spec["kind"])
        out[:, :, c] = v
    return out


BOX, BICUBIC = Image.BOX, Image.BICUBIC
FILTERS = {BOX: "box", BICUBIC: "bicubic"}


def formula(h, w, salt=0):
    return {"kind": "formula", "height": h, "width": w, "salt": salt}


def checker(h, w, cell):
    return {"kind": "checker", "height": h, "width": w, "cell": cell}


# (picture, size, filter, box)
PILLOW = []
for how in (BOX, BICUBIC):
    PILLOW += [
        (formula(40, 50, 1), (20, 16), how, None),          # shrinking
        (formula(40, 50, 2), (73, 61), how, None),          # enlarging
        (formula(13, 17, 3), (17, 13), how, None),          # the same: a copy
        (formula(13, 17, 3), (17, 13), how, (0, 0, 17, 13)),
        (formula(13, 17, 3), (17, 13), how,                 # single precision
         (0, 0, 17.000000001, 13)),                         # makes it whole
        (formula(30, 30, 4), (11, 9), how, (0.3, 1.7, 17.2, 13.9)),
        (formula(30, 30, 4), (41, 37), how, (0.3, 1.7, 17.2, 13.9)),
        (formula(30, 30, 5), (13, 30), how, (2.25, 0, 27.6, 30)),   # across
        (formula(30, 30, 5), (30, 13), how, (0, 2.25, 30, 27.6)),   # down
        (formula(30, 30, 6), (8, 7), how, (3, 4, 11, 11)),  # a crop
        (formula(30, 30, 6), (8, 7), how, (3, 4, 11.5, 11)),
        (formula(30, 30, 6), (9, 7), how, (3, 4, 11, 11)),
        (formula(25, 31, 7), (31, 25), how, (0.5, 0.5, 30.5, 24.5)),
        (formula(25, 31, 7), (19, 23), how,
         (1 / 3, 0.1, 29 + 2 / 3, 24.9)),
        # The height shrinking by more than twice what the width does: the
        # pass down first.
        (formula(60, 40, 8), (38, 10), how, None),
        (formula(60, 40, 8), (35, 11), how, (1.5, 2.25, 39.0, 58.75)),
        (formula(60, 40, 8), (52, 9), how, None),
        (formula(1, 1, 9), (9, 7), how, None),              # one pixel
        (formula(23, 19, 9), (1, 1), how, None),            # to one pixel
        (formula(23, 19, 9), (1, 1), how, (4.5, 6.25, 5.0, 6.5)),
        (formula(23, 19, 9), (5, 4), how, (4.5, 6.25, 4.5, 6.25)),  # empty
        (checker(24, 24, 3), (55, 47), how, None),
        (checker(24, 24, 1), (31, 29), how, (0.75, 0.25, 23.5, 23.75)),
        (checker(32, 32, 2), (40, 40), how, (1.2, 0.0, 31.6, 32.0)),
        (checker(48, 36, 4), (13, 17), how, None),
    ]
# Pillow's errors.
PILLOW += [
    (formula(10, 10, 0), (0, 5), BOX, None),
    (formula(10, 10, 0), (5, 5), BOX, (-0.5, 0, 10, 10)),
    (formula(10, 10, 0), (5, 5), BICUBIC, (0, 0, 10.5, 10)),
    (formula(10, 10, 0), (5, 5), BICUBIC, (0, 0, 10, 11)),
    (formula(10, 10, 0), (5, 5), BOX, (6, 0, 4, 10)),
    (formula(10, 10, 0), (5, 5), BOX, (0, 7, 10, 6.5)),
]


# -- the pictures, told ----------------------------------------------------------

BLOB = bytearray()


def spots(height, width):
    return [(0, 0), (height // 2, width // 2), (height - 1, width - 1),
            (height // 3, (2 * width) // 3)]


def told(arr):
    """Shape, SHA-256, a few pixels, and the bytes when small."""
    arr = np.ascontiguousarray(arr)
    assert arr.dtype == np.uint8 and arr.ndim == 3 and arr.shape[2] == 3
    height, width = arr.shape[:2]
    out = {"shape": [height, width],
           "sha256": hashlib.sha256(arr.tobytes()).hexdigest(),
           "samples": [[int(v) for v in arr[r, c]]
                       for r, c in spots(height, width)]
           if height and width else []}
    if arr.size <= KEEP:
        out["offset"] = len(BLOB)
        out["length"] = int(arr.size)
        BLOB.extend(arr.tobytes())
    return out


def pillow_cases():
    cases = []
    for spec, size, how, box in PILLOW:
        entry = {"picture": spec, "size": list(size),
                 "filter": FILTERS[how],
                 "box": None if box is None else [float(v) for v in box]}
        image = Image.fromarray(picture_of(spec))
        try:
            entry.update(told(np.asarray(image.resize(size, how, box=box))))
        except ValueError as exc:
            entry["error"] = str(exc)
        cases.append(entry)
    return cases


# -- the square of ground ---------------------------------------------------------

def spec_cases():
    out = []
    for metres, pixels in ((50.0, 100), (12.5, 64), (0.001, 1), (7, 33),
                           (0.0, 100), (-3.0, 100), (5.0, 0), (5.0, -2),
                           (float("nan"), 10)):
        entry = {"metres": None if metres != metres else metres,
                 "pixels": pixels}
        try:
            SN.SnippetSpec(metres, pixels)
            entry["error"] = None
        except ValueError as exc:
            entry["error"] = str(exc)
        out.append(entry)
    return out


def image_data(name, width, height, affine, epsg):
    return ImageData(path=f"C:/images/{name}", name=name.split(".")[0],
                     group="g", original_width=width,
                     original_height=height, affine_coeffs=affine,
                     crs_epsg=epsg)


def gdal_affine(transform):
    """rasterio's (a, b, c, d, e, f) is the app's affine_coeffs order."""
    return None if transform is None else [float(v) for v in transform]


SPECS = [(50.0, 100), (12.5, 64), (7.0, 33), (100.0, 32)]


def metres_cases():
    images = [image_data(r["name"], r["width"], r["height"],
                         gdal_affine(r.get("transform")),
                         int(r["crs"].split(":")[1]) if r.get("crs") else None)
              for r in RECIPES]
    images += [
        image_data("turned.tif", 140, 120,
                   [0.4330127018922193, 0.25, 431200.0,
                    0.25, -0.4330127018922193, 4582100.0], 32633),
        image_data("mercator.tif", 150, 150,
                   [2.0, 0.0, 1113000.0, 0.0, -2.0, 8400000.0], 3857),
        image_data("nocrs.tif", 70, 60, north(1.0), None),
        image_data("noaffine.tif", 70, 60, None, 32618),
        image_data("nosize.tif", 0, 60, north(1.0), 32618),
        image_data("noheight.tif", 70, 0, north(1.0), 32618),
        # A line, not an area: no height on the ground.
        image_data("flat.tif", 70, 60, [1.0, 0.0, 520000.0, 0.0, 0.0,
                                        4650000.0], 32618),
    ]
    out = []
    for image in images:
        per = SN.metres_per_pixel(image)
        entry = {"image": image.to_dict(),
                 "metres_per_pixel": None if per is None else list(per),
                 "scales": []}
        for metres, pixels in SPECS:
            scale = SN.scale_of(image, SN.SnippetSpec(metres, pixels))
            entry["scales"].append({
                "metres": metres, "pixels": pixels,
                "scale": None if scale is None else list(scale)})
        out.append(entry)
    return out


def size_cases():
    out = []
    for width, height, scale in (
            (5, 7, (0.5, 0.5)), (3, 1, (0.5, 0.5)), (9, 11, (0.5, 0.5)),
            (1, 1, (0.4, 0.6)), (1, 1, (1.5, 2.5)), (10, 10, (0.25, 0.75)),
            (10, 10, (0.05, 0.15)), (25, 35, (0.1, 0.3)),
            (100, 100, (1.005, 0.995)), (120, 100, (1.25, 1.25)),
            (32, 32, (1.25, 1.25)), (20000, 15000, (0.123, 7.77)),
            (7, 9, (1.5, 0.5)), (13, 6, (2.5, 3.5)), (1, 3, (0.5, 0.5)),
            (120, 100, (0.37, 0.41)), (4, 4, (0.125, 0.375))):
        out.append({"width": width, "height": height, "scale": list(scale),
                    "size": list(SN.resampled_size(width, height, scale))})
    return out


# -- reading -------------------------------------------------------------------------

def rects(W, H):
    """Rectangles of a W x H resampled image: inside, over every edge and
    corner, past them all, mostly and wholly outside."""
    return [
        (0, 0, W, H),
        (W // 4, H // 5, max(1, W // 3), max(1, H // 3)),
        (-6, H // 3, 14, 9),                # over the left edge
        (W // 3, -7, 11, 13),               # the top
        (W - 5, H // 4, 13, 8),             # the right
        (W // 5, H - 4, 10, 12),            # the bottom
        (-5, -4, 12, 10),                   # the top left corner
        (W - 3, H - 2, 9, 7),               # the bottom right corner
        (-9, -8, W + 17, H + 15),           # past every edge
        (-25, 1, 27, 4),                    # mostly left: mirrored again
        (1, H - 2, 3, 30),                  # mostly below
        (-20, 3, 10, 6),                    # wholly left
        (W + 4, H // 2, 7, 5),              # wholly right
        (2, -15, 6, 9),                     # wholly above
        (W + 2, H + 3, 4, 4),               # wholly past the corner
        (W // 2, H // 2, 1, 1),
        (W - 1, H - 1, 1, 1),
        (3, 2, 0, 5),                       # no width
    ]


def chip_places(width, height):
    xs = [0.0, 2.0, 6.0, 17.0, 21.0, 23.4, width / 2.0, width - 1.0,
          width + 5.0, -7.0, 33.3]
    ys = [0.0, 3.0, 6.0, 9.0, 13.5, height - 0.5, height / 3.0, 1.0,
          height + 2.0, 11.0, -4.0]
    return xs, ys


def spec_scale(name, metres, pixels):
    recipe = next(r for r in RECIPES if r["name"] == name)
    image = image_data(name, recipe["width"], recipe["height"],
                       gdal_affine(recipe["transform"]),
                       int(recipe["crs"].split(":")[1]))
    return list(SN.scale_of(image, SN.SnippetSpec(metres, pixels)))


# (image, scale, settings, chip sizes, original() windows)
RESAMPLED = [
    ("rgb8.tif", (0.5, 0.5), DEFAULT, (16, 15), [(0, 0, 120, 100)]),
    ("rgb8.tif", (0.37, 0.41), DEFAULT, (16,), []),
    ("rgb8.tif", (1.25, 1.25), DEFAULT, (16, 15), [(10, 20, 7, 5)]),
    ("rgb8.tif", (2.3, 1.7), DEFAULT, (16,), []),
    ("rgb8.tif", (1.0, 1.0), DEFAULT, (16, 15), []),     # the same size
    ("rgb8.tif", (1.004, 0.996), DEFAULT, (16,), []),    # rounds to it
    ("rgb8.tif", (1.0, 0.5), DEFAULT, (16,), []),        # down only
    # A filter per axis: BOX across, BICUBIC down (once one for both, from
    # fx * fy: BOX for the first and BICUBIC for the second)
    ("rgb8.tif", (0.8, 1.2), DEFAULT, (16,), []),
    ("rgb8.tif", (0.6, 1.9), DEFAULT, (16,), []),
    ("rgb8.tif", (0.41, 2.6), DEFAULT, (16,), []),
    ("rgb8.tif", (2.6, 0.41), DEFAULT, (16,), []),       # BICUBIC, BOX
    ("rgb8.tif", (0.1, 0.1), DEFAULT, (8,), []),
    ("rgb8.tif", spec_scale("rgb8.tif", 20.0, 32), DEFAULT, (32,), []),
    ("sq32.tif", (1.25, 1.25), DEFAULT, (16, 40), []),
    ("sq32.tif", (0.75, 0.75), DEFAULT, (16,), []),
    ("smooth8.tif", (3.0, 3.0), DEFAULT, (24,), []),
    ("smooth8.tif", (0.33, 0.33), DEFAULT, (8,), []),
    ("tiny.tif", (0.2, 0.2), DEFAULT, (3,), [(0, 0, 5, 4)]),
    ("tiny.tif", (2.5, 2.5), DEFAULT, (4, 7), []),
    ("holes8.tif", (0.5, 0.5), DEFAULT, (16,),
     [(0, 0, 40, 30), (40, 30, 20, 20), (100, 80, 30, 30)]),
    ("holes8.tif", (1.5, 1.5), BRIGHT, (16,), []),
    ("u16.tif", (0.7, 0.7), DEFAULT, (16,), [(0, 0, 50, 40)]),
    ("u16.tif", (1.5, 1.5), RANGE, (16,), []),
    ("u16.tif", (0.45, 0.45), NARROW, (12,), []),
    ("u16.tif", (1.25, 1.25), SWAPPED, (16,), []),
    ("palette.tif", (1.3, 1.3), DEFAULT, (16,), [(10, 10, 30, 30)]),
    ("palette.tif", (0.45, 0.45), DEFAULT, (12,), []),
    ("palette.tif", (1.3, 1.3), NO_PALETTE, (16,), []),
    ("palette.tif", (0.9, 0.9), PALETTE_BRIGHT, (16,), []),
    ("five16.tif", (1.2, 1.2), CHOSEN, (16,), []),
    ("five16.tif", (0.6, 0.6), SINGLE4, (16,), []),
    ("five16.tif", (2.0, 2.0), SINGLE2, (16,), []),
    ("degrees.tif", spec_scale("degrees.tif", 400.0, 32), DEFAULT, (16,),
     []),
    ("degrees.tif", spec_scale("degrees.tif", 150.0, 40), BRIGHT, (16,), []),
]


def resampled_cases():
    out = []
    for name, scale, display, sizes, windows in RESAMPLED:
        with SN.Resampled(str(SRC / name), scale, display) as r:
            entry = {"image": name, "scale": [float(v) for v in scale],
                     "settings": display.to_dict(),
                     "width": r.width, "height": r.height,
                     "out_width": r.out_width, "out_height": r.out_height,
                     "fx": r.fx, "fy": r.fy, "reads": [], "chips": [],
                     "originals": []}
            for rect in rects(r.out_width, r.out_height):
                entry["reads"].append({"rect": list(rect),
                                       **told(r.read(*rect))})
            xs, ys = chip_places(r.width, r.height)
            rx, ry = r.to_resampled(xs, ys)
            entry["places"] = {"xs": xs, "ys": ys,
                               "rx": [float(v) for v in rx],
                               "ry": [float(v) for v in ry]}
            for size in sizes:
                chips = r.chips(xs, ys, size)
                entry["chips"].append({"size": size,
                                       "chips": [told(c) for c in chips]})
            for window in windows:
                entry["originals"].append({"window": list(window),
                                           **told(r.original(*window))})
        out.append(entry)
    return out


def main():
    images = []
    for recipe in RECIPES:
        path = rr.write_image(recipe, SRC)
        images.append({"recipe": recipe, "describe": rr.describe(path)})
    data = {
        "pillow_version": PIL.__version__,
        "margin": SN.RESAMPLE_MARGIN,
        "pillow": pillow_cases(),
        "images": images,
        "specs": spec_cases(),
        "metres": metres_cases(),
        "sizes": size_cases(),
        "resampled": resampled_cases(),
    }
    (OUT / "cases.json").write_text(
        json.dumps(data, separators=(",", ":")) + "\n", encoding="utf-8")
    (OUT / "expected.bin").write_bytes(bytes(BLOB))
    print(f"wrote {OUT}: {len(data['pillow'])} Pillow cases, "
          f"{len(data['resampled'])} resampled images, "
          f"{sum(len(c['reads']) for c in data['resampled'])} reads, "
          f"{len(BLOB)} bytes kept")


if __name__ == "__main__":
    main()
