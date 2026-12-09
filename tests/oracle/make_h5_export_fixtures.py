"""Export > HDF5 Dataset as the Python app does it, for the C++ port.

    ../python/.venv/Scripts/python.exe tests/oracle/make_h5_export_fixtures.py

Writes tests/fixtures/h5_export/:

  cases.json  everything below
  seeds/*.h5  files an export appends to that only another tool makes (a
              file rewritten at a fixed size, one carrying the trainer's
              ``removed`` column, one from before the optional columns,
              one that is not HDF5...), written here with h5py and
              committed, so the C++ tests append to the very bytes h5py
              left

cases.json holds:

  images     the recipes of the test images (raster_recipes.py) and what
             each holds once written
  plan       the arithmetic: _snippet_positions, the grid step,
             _positive_windows (and which label owns each crop),
             _excluded_grid, _negative_split_pool from a seeded generator,
             float16 rounding, estimate_export and format_estimate
  windows    _window_pixels and _float_window_pixels on windows of the
             images: the pixels by SHA-256, how many held no data
  exports    H5ExportWorker.process over requests: the options, the
             generator's seed, where Cancel was pressed (the n-th read of
             the flag), the progress signals, the summary or the error, the
             message the main window shows, and what the file then holds
             (h5_describe: every dataset's type, shape, layout, filters,
             fill value and values, every attribute) and read_settings of it
  settings   read_settings of the seeds and of paths that are no file, and
             the note the dialog shows under each (existing_file_note)
  gather     the main window's part over a project and the layers loaded:
             _h5_counts, _h5_selection, _h5_images_for for every pair of
             scopes, _h5_estimate, the refusals, what _export_h5 remembers
             for the next dialog, the progress text and the final message
  last_options  the settings key the last export's options are kept
             under, and what parse_last_options reads from texts of every
             kind (last_options_text's among them)

uuid4 is counted while it runs, so the project's label ids - and the whole
file - come out the same each time.

No image is committed (the repository ignores *.tif). Paths are written with
{SRC} for the folder of the test images, {OUT} for the folder the files are
written to and {SEEDS} for the seeds' folder.
"""
import hashlib
import json
import math
import os
import shutil
import sys
import tempfile
import types
import uuid
from pathlib import Path
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app beside it - beside the main checkout when this runs in a
# helper worktree (.worktrees/<name>).
ROOT = next(p / "python" for p in CPP.parents if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import h5py                                                 # noqa: E402
import numpy as np                                          # noqa: E402
from h5py import h5, h5a, h5d, h5o, h5p, h5t                # noqa: E402
from PyQt5.QtWidgets import QApplication                    # noqa: E402

from app import gdal_config                                 # noqa: E402
from app import h5_export as h5e                            # noqa: E402
from app import labels as labels_module                     # noqa: E402
from app import main_window as mw                           # noqa: E402
from app import snippets                                    # noqa: E402
import raster_recipes as rr                                 # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv)

OUT = CPP / "tests" / "fixtures" / "h5_export"
SEEDS = OUT / "seeds"
OUT.mkdir(parents=True, exist_ok=True)
WORK = Path(tempfile.mkdtemp(prefix="geolabeller_h5_oracle_"))
SRC = WORK / "src"
DST = WORK / "out"
SRC.mkdir()
DST.mkdir()


def tokens(text):
    """``text`` with the work folders named by their tokens, however the
    folder is written."""
    if text is None:
        return None
    for folder, token in ((SRC, "{SRC}"), (DST, "{OUT}"), (SEEDS, "{SEEDS}")):
        text = text.replace(str(folder).replace("\\", "\\\\"), token)
        text = text.replace(str(folder), token)
        text = text.replace(folder.as_posix(), token)
    return text


def value(v):
    """A number for JSON: NaN and the infinities as text."""
    if isinstance(v, (bool, np.bool_)):
        return int(v)
    if isinstance(v, (int, np.integer)):
        return int(v)
    if isinstance(v, (float, np.floating)):
        f = float(v)
        if f != f:
            return "nan"
        if f in (math.inf, -math.inf):
            return "inf" if f > 0 else "-inf"
        return f
    if isinstance(v, bytes):
        return v.decode("utf-8")
    if isinstance(v, str):
        return v
    raise TypeError(type(v))


def sha(array) -> str:
    array = np.ascontiguousarray(array)
    return hashlib.sha256(
        array.astype(array.dtype.newbyteorder("<")).tobytes()).hexdigest()


# --- what an HDF5 file holds ---------------------------------------------------

CLASS = {h5t.INTEGER: "integer", h5t.FLOAT: "float", h5t.STRING: "string",
         h5t.ENUM: "enum", h5t.BITFIELD: "bitfield", h5t.OPAQUE: "opaque",
         h5t.COMPOUND: "compound", h5t.VLEN: "vlen", h5t.ARRAY: "array",
         h5t.REFERENCE: "reference"}
PADS = {h5t.STR_NULLTERM: "nullterm", h5t.STR_NULLPAD: "nullpad",
        h5t.STR_SPACEPAD: "spacepad"}
LAYOUTS = {h5d.COMPACT: "compact", h5d.CONTIGUOUS: "contiguous",
           h5d.CHUNKED: "chunked"}
FILL_DEFINED = {h5d.FILL_VALUE_UNDEFINED: "undefined",
                h5d.FILL_VALUE_DEFAULT: "default",
                h5d.FILL_VALUE_USER_DEFINED: "user"}
ALLOC = {h5d.ALLOC_TIME_DEFAULT: "default", h5d.ALLOC_TIME_EARLY: "early",
         h5d.ALLOC_TIME_LATE: "late", h5d.ALLOC_TIME_INCR: "incremental"}
FILL_TIME = {h5d.FILL_TIME_ALLOC: "alloc", h5d.FILL_TIME_NEVER: "never",
             h5d.FILL_TIME_IFSET: "ifset"}
# Datasets whose values are many: said by SHA-256 of their bytes.
DIGESTED = ("images", "mask_pixels")


def type_info(tid) -> dict:
    cls = tid.get_class()
    out = {"class": CLASS.get(cls, str(cls)), "size": tid.get_size()}
    if cls in (h5t.INTEGER, h5t.FLOAT, h5t.BITFIELD):
        out["order"] = "LE" if tid.get_order() == h5t.ORDER_LE else "BE"
        out["precision"] = tid.get_precision()
        out["offset"] = tid.get_offset()
        out["pad"] = list(tid.get_pad())
    if cls == h5t.INTEGER:
        out["signed"] = tid.get_sign() == h5t.SGN_2
    if cls == h5t.FLOAT:
        out["fields"] = list(tid.get_fields())
        out["ebias"] = tid.get_ebias()
        out["norm"] = tid.get_norm()
        out["inpad"] = tid.get_inpad()
    if cls == h5t.STRING:
        out["variable"] = bool(tid.is_variable_str())
        out["cset"] = "utf-8" if tid.get_cset() == h5t.CSET_UTF8 else "ascii"
        out["strpad"] = PADS[tid.get_strpad()]
    if cls == h5t.ENUM:
        out["base"] = type_info(tid.get_super())
        out["members"] = [[tid.get_member_name(i).decode("utf-8"),
                           int(tid.get_member_value(i))]
                          for i in range(tid.get_nmembers())]
    return out


def plain(data):
    """Values for JSON: a number, text, or a list of them."""
    if isinstance(data, np.ndarray):
        return [plain(v) for v in data.tolist()] if data.ndim else plain(
            data[()])
    if isinstance(data, list):
        return [plain(v) for v in data]
    return value(data)


def attributes(obj) -> dict:
    out = {}
    for name in sorted(obj.attrs.keys()):
        aid = h5a.open(obj.id, name.encode("utf-8"))
        tid = aid.get_type()
        if tid.get_class() == h5t.STRING:
            data = obj.attrs[name]
            data = data.decode("utf-8") if isinstance(data, bytes) else data
            shown = data if isinstance(data, str) else plain(np.asarray(data))
        else:
            shown = plain(np.asarray(obj.attrs[name]))
        out[name] = {"type": type_info(tid), "shape": list(aid.shape),
                     "value": shown}
    return out


def attribute_order(d) -> list:
    tracked = (d.id.get_create_plist().get_attr_creation_order()
               & h5p.CRT_ORDER_TRACKED)
    names = []
    h5a.iterate(d.id, names.append,
                index_type=h5.INDEX_CRT_ORDER if tracked else h5.INDEX_NAME)
    return [n.decode("utf-8") if isinstance(n, bytes) else n for n in names]


def dataset_info(d) -> dict:
    dcpl = d.id.get_create_plist()
    layout = dcpl.get_layout()
    tid = d.id.get_type()
    filters = []
    for i in range(dcpl.get_nfilters()):
        code, flags, values, _name = dcpl.get_filter(i)
        filters.append([int(code), int(flags), [int(v) for v in values]])
    info = {
        "type": type_info(tid),
        "shape": list(d.shape),
        "maxshape": [-1 if m is None else int(m) for m in d.maxshape],
        "layout": LAYOUTS[layout],
        "chunks": (list(dcpl.get_chunk()) if layout == h5d.CHUNKED
                   else None),
        "filters": filters,
        "fill_defined": FILL_DEFINED[dcpl.fill_value_defined()],
        "alloc_time": ALLOC[dcpl.get_alloc_time()],
        "fill_time": FILL_TIME[dcpl.get_fill_time()],
        # Whether the object header carries times. The creation property
        # list cannot say: HDF5 reports track_times on for every dataset it
        # reopens, so a header with times shows only in the object info.
        "times": bool(h5o.get_info(d.id).ctime or h5o.get_info(d.id).mtime),
        "attr_order": int(dcpl.get_attr_creation_order()),
        # The attributes in the order the file lists them: as made when it
        # tracks that order, else by name. An append that makes a column
        # again keeps both (3.0.0).
        "attr_names": attribute_order(d),
        "attrs": attributes(d),
    }
    if (info["fill_defined"] == "user"
            and tid.get_class() in (h5t.INTEGER, h5t.FLOAT, h5t.ENUM)):
        fill = np.zeros((1,), dtype=d.dtype)
        dcpl.get_fill_value(fill)
        info["fill"] = value(fill[0])
    name = d.name.lstrip("/")
    if tid.get_class() == h5t.STRING:
        info["values"] = [value(v) for v in d.asstr()[()].tolist()] \
            if d.shape else value(d.asstr()[()])
    elif name in DIGESTED:
        info["digest"] = sha(d[()])
    else:
        info["values"] = plain(d[()])
    return info


def h5_describe(path) -> dict:
    """What the HDF5 file at ``path`` holds, as the C++ tests'
    h5_describe() says it too: same fields, same order."""
    with h5py.File(path, "r") as f:
        out = {"superblock": int(f.id.get_create_plist().get_version()[0]),
               "attrs": attributes(f), "links": {}, "datasets": {},
               "groups": []}
        for name in sorted(f.keys()):
            link = f.id.links.get_info(name.encode("utf-8"))
            out["links"][name] = {
                "cset": "utf-8" if link.cset == h5t.CSET_UTF8 else "ascii"}
            node = f[name]
            if isinstance(node, h5py.Dataset):
                out["datasets"][name] = dataset_info(node)
            else:
                out["groups"].append(name)
        return out


def settings_json(settings):
    if settings is None:
        return None
    out = dict(settings)
    if "negative_ratio" in out:
        out["negative_ratio"] = list(out["negative_ratio"])
    return out


# --- the images --------------------------------------------------------------

def utm(px, east=500000.0):
    return [px, 0.0, east, 0.0, -px, 4650000.0]


NOISE8 = {"kind": "noise", "seed": 21, "mod": 200, "offset": 30}

RECIPES = [
    {"name": "rgb8.tif", "width": 64, "height": 48, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": utm(1.0),
     "pattern": NOISE8},
    # Black is no data: a pixel is empty where every band holds it, so the
    # strip where band 1 alone is 0 is data.
    {"name": "rgb8_nd.tif", "width": 64, "height": 48, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": utm(1.0),
     "nodata": 0, "pattern": NOISE8,
     "patches": [{"rows": [0, 20], "cols": [0, 24], "value": 0},
                 {"bands": [1], "rows": [30, 40], "cols": [40, 60],
                  "value": 0},
                 {"rows": [40, 41], "cols": [0, 64], "value": 0}]},
    {"name": "gray8.tif", "width": 50, "height": 40, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": utm(1.0),
     "pattern": {"kind": "noise", "seed": 3, "mod": 256, "offset": 0}},
    {"name": "u16.tif", "width": 60, "height": 50, "bands": 3,
     "dtype": "uint16", "crs": "EPSG:32633", "transform": utm(2.0),
     "nodata": 65535,
     "pattern": {"kind": "noise", "seed": 4, "mod": 3000, "offset": 500},
     "patches": [{"rows": [0, 18], "cols": [0, 18], "value": 65535},
                 {"rows": [30, 34], "cols": [30, 50], "value": 65535}]},
    {"name": "f32.tif", "width": 60, "height": 50, "bands": 1,
     "dtype": "float32", "crs": "EPSG:32618", "transform": utm(1.0),
     "nodata": "nan",
     "pattern": {"kind": "noise", "seed": 9, "mod": 4001, "offset": -2000,
                 "scale": [1, 64]},
     "patches": [{"rows": [0, 18], "cols": [40, 60], "value": "nan"},
                 {"rows": [30, 33], "cols": [5, 25], "value": "nan"},
                 {"rows": [45, 46], "cols": [0, 3], "value": "inf"},
                 {"rows": [46, 47], "cols": [0, 2], "value": "-inf"}]},
    {"name": "f32_sentinel.tif", "width": 50, "height": 40, "bands": 1,
     "dtype": "float32", "crs": "EPSG:32618", "transform": utm(1.0),
     "nodata": -9999,
     "pattern": {"kind": "ramp", "kx": 7, "ky": 3, "kb": 1, "kd": 5,
                 "mod": 997, "offset": -300, "scale": [1, 8]},
     "patches": [{"rows": [0, 40], "cols": [0, 17], "value": -9999},
                 {"rows": [20, 22], "cols": [20, 40], "value": -9999},
                 {"rows": [5, 6], "cols": [30, 31], "value": -9999}]},
    {"name": "f64.tif", "width": 40, "height": 40, "bands": 1,
     "dtype": "float64", "crs": "EPSG:32618", "transform": utm(1.0),
     "pattern": {"kind": "noise", "seed": 13, "mod": 100003,
                 "offset": -50000, "scale": [1, 3]}},
    {"name": "f32_rgb.tif", "width": 40, "height": 40, "bands": 3,
     "dtype": "float32", "crs": "EPSG:32618", "transform": utm(1.0),
     "pattern": {"kind": "noise", "seed": 17, "mod": 1000, "offset": 0,
                 "scale": [1, 7]}},
    {"name": "rgba.tif", "width": 50, "height": 40, "bands": 4,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": utm(1.0),
     "options": {"photometric": "RGB", "alpha": "YES"}, "pattern": NOISE8,
     "patches": [{"bands": [4], "rows": [0, 40], "cols": [0, 50],
                  "value": 255},
                 {"bands": [4], "rows": [0, 40], "cols": [0, 20],
                  "value": 0}]},
    {"name": "masked.tif", "width": 50, "height": 40, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": utm(1.0),
     "pattern": NOISE8,
     "mask": {"internal": True,
              "patches": [{"rows": [0, 20], "cols": [0, 50], "value": 0}]}},
    {"name": "five.tif", "width": 50, "height": 40, "bands": 5,
     "dtype": "int16", "crs": "EPSG:32633", "transform": utm(1.5),
     "options": {"interleave": "band"}, "nodata": -32768,
     "pattern": {"kind": "ramp", "kx": 30, "ky": -12, "kb": 211, "kd": 5,
                 "mod": 9000, "offset": -4500},
     "patches": [{"rows": [0, 10], "cols": [0, 10], "value": -32768}]},
    {"name": "i32.tif", "width": 40, "height": 40, "bands": 1,
     "dtype": "int32", "crs": "EPSG:32618", "transform": utm(1.0),
     "pattern": {"kind": "noise", "seed": 23, "mod": 2000000000,
                 "offset": -1000000000}},
    {"name": "palette.tif", "width": 40, "height": 40, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": utm(1.0),
     "pattern": {"kind": "noise", "seed": 5, "mod": 3, "offset": 0},
     "colormap": [[20, 20, 60, 255], [220, 40, 40, 255],
                  [40, 60, 220, 255]]},
    {"name": "small.tif", "width": 10, "height": 8, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": utm(1.0),
     "pattern": NOISE8},
    {"name": "big.tif", "width": 300, "height": 260, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": utm(1.0),
     "pattern": NOISE8},
    {"name": "u16_one.tif", "width": 40, "height": 30, "bands": 1,
     "dtype": "uint16", "crs": "EPSG:32618", "transform": utm(1.0),
     "nodata": 0,
     "pattern": {"kind": "noise", "seed": 31, "mod": 60000, "offset": 1},
     "patches": [{"rows": [0, 30], "cols": [0, 12], "value": 0}]},
]


def src(name):
    return (SRC / name).as_posix()


# --- the arithmetic ----------------------------------------------------------

def plan_cases():
    out = {}
    positions = []
    for total, window, step in ((64, 16, 8), (50, 16, 8), (16, 16, 8),
                                (15, 16, 8), (40, 16, 1), (40, 16, 0),
                                (40, 16, -3), (100, 30, 21), (17, 16, 100),
                                (0, 1, 1), (260, 16, 8)):
        positions.append({"total": total, "window": window, "step": step,
                          "positions": h5e._snippet_positions(
                              total, window, step)})
    out["positions"] = positions

    steps = []
    for side in (1, 2, 3, 5, 10, 12, 16, 33, 64, 100, 8192):
        for overlap in (0.0, 0.05, 0.15, 0.25, 0.5, 0.75, 0.9, 0.95):
            steps.append({"side": side, "overlap": overlap,
                          "step": max(1, int(round(side * (1.0 - overlap))))})
    out["steps"] = steps

    windows = []
    point_sets = [
        [(20.3, 15.7, 0, "a"), (22.0, 16.0, 1, "b"), (2.0, 46.5, 0, "c")],
        [(0.0, 0.0, 0, "corner"), (63.9, 47.9, 1, "far")],
        [(30.5, 20.5, 0, "half"), (31.5, 21.5, 0, "half2"),
         (30.5, 21.5, 1, "")],
        [(10.0, 10.0, 0, "x"), (10.0, 10.0, 1, "y")],
        [(5.49, 5.51, 0, "r"), (-3.0, 60.0, 1, "out")],
        [],
    ]
    for points in point_sets:
        for (iw, ih, w, h, offset) in ((64, 48, 16, 16, 4),
                                       (64, 48, 16, 16, 0),
                                       (64, 48, 12, 10, 5),
                                       (64, 48, 16, 16, 8),
                                       (16, 16, 16, 16, 4),
                                       (15, 48, 16, 16, 4),
                                       (64, 48, 7, 9, 3)):
            owners = {}
            crops = h5e._positive_windows(points, iw, ih, w, h, offset,
                                          owners=owners)
            windows.append({
                "points": [list(p) for p in points], "image_width": iw,
                "image_height": ih, "width": w, "height": h,
                "offset": offset,
                "crops": [[x0, y0, ci, oid, owners[(x0, y0)]]
                          for (x0, y0), (ci, oid) in crops.items()]})
    nan_points = []
    for bad in (float("nan"), float("inf"), float("-inf")):
        try:
            h5e._positive_windows([(bad, 3.0, 0, "")], 64, 48, 16, 16, 4)
            nan_points.append({"x": value(bad), "error": None})
        except Exception as exc:     # noqa: BLE001 - recorded
            nan_points.append({"x": value(bad), "error": str(exc)})
    out["positive_windows"] = windows
    out["bad_points"] = nan_points

    grids = []
    for positions_, xs, ys, w, h in (
            ([(0, 0)], [0, 8, 16, 24, 32, 40, 48], [0, 8, 16, 24, 32], 16, 16),
            ([(20, 10), (40, 32)], [0, 8, 16, 24, 32, 40, 48],
             [0, 8, 16, 24, 32], 16, 16),
            ([(16, 16)], [0, 16, 32, 48], [0, 16, 32], 16, 16),
            ([], [0, 8], [0, 8], 16, 16),
            ([(5, 5)], [], [0, 8], 16, 16),
            ([(48, 32), (0, 32)], [0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40,
                                   44, 48], [0, 10, 20, 30, 32], 12, 10)):
        mask = h5e._excluded_grid(set(positions_), xs, ys, w, h)
        grids.append({"positions": [list(p) for p in positions_], "xs": xs,
                      "ys": ys, "width": w, "height": h,
                      "excluded": mask.astype(int).tolist()})
    out["excluded"] = grids

    pools = []
    for count, ratio, seed in ((10, (0.7, 0.15, 0.15), 1),
                               (1, (0.7, 0.15, 0.15), 2),
                               (3, (0.7, 0.15, 0.15), 3),
                               (7, (0.5, 0.5, 0.0), 4),
                               (100, (0.6, 0.2, 0.2), 5),
                               (0, (0.7, 0.15, 0.15), 6),
                               (5, (0.0, 0.0, 1.0), 7),
                               (9, (1.0, 0.0, 0.0), 8),
                               (2, (0.25, 0.25, 0.5), 9),
                               (1000, (0.33, 0.33, 0.34), 2 ** 63 + 5)):
        rng = np.random.default_rng(seed)
        pool = h5e._negative_split_pool(count, ratio, rng)
        pools.append({"count": count, "ratio": list(ratio), "seed": seed,
                      "pool": [int(v) for v in pool],
                      "next": str(int(rng.bit_generator.random_raw()))})
    out["pools"] = pools

    floats = np.array(
        [0.0, -0.0, 1.0, -1.0, 0.5, 1.0 / 3.0, 65504.0, 65519.0, 65520.0,
         1e6, -1e6, 6.1e-5, 6.0e-8, 5.9e-8, 2.98e-8, 3.0e-8, 1e-10, -1e-10,
         2049.0, 2051.0, 2050.0, 0.1, 0.2, 0.7, 3.14159265, 1.00048828125,
         1.0009765625, 1.00146484375, 123.456, -987.654, float("inf"),
         float("-inf"), 6.103515625e-05, 6.097555160522461e-05,
         0.00006103515625 * 0.5, 255.0, 0.9999, 1e-4, 1.5e-7, 2.0 ** -24,
         2.0 ** -25, 2.0 ** -25 * 1.0000001, 3.0 * 2.0 ** -25],
        dtype=np.float32)
    out["halves"] = [{"value": value(v),
                      "bits": int(np.asarray(v, dtype=np.float32)
                                  .astype(np.float16).view(np.uint16))}
                     for v in floats]
    out["half_nan"] = int(np.array([np.nan], dtype=np.float32)
                          .astype(np.float16).view(np.uint16)[0])
    return out


def ns_label(entry):
    """A label as the export reads it, from a request's entry."""
    return types.SimpleNamespace(
        id=entry["id"], class_name=entry["class_name"],
        pixel_x=rr.number(entry["pixel_x"]),
        pixel_y=rr.number(entry["pixel_y"]),
        object_id=entry.get("object_id", ""),
        confidence=entry.get("confidence", 0),
        orientation_px_rad=entry.get("px_rad"),
        orientation_deg=entry.get("deg"),
        orientation_derived=entry.get("derived", False),
        masks=entry.get("masks", []))


def requests_of(spec):
    """ExportImages from a case's requests: a protect entry with the id of
    an exported label is that same label, as the main window hands them."""
    out = []
    for item in spec:
        labels = [ns_label(e) for e in item.get("labels", [])]
        by_id = {lab.id: lab for lab in labels}
        protect = [by_id.get(e["id"]) or ns_label(e)
                   for e in item.get("protect", [])]
        path = item["path"]
        if path and not path.startswith("{"):
            path = src(path)
        else:
            path = path.replace("{SRC}", SRC.as_posix())
        out.append(h5e.ExportImage(
            path=path, labels=labels,
            examples_only=item.get("examples_only", False),
            location=item.get("location", ""), protect=protect,
            src_width=item.get("src_width", 0),
            src_height=item.get("src_height", 0)))
    return out


def lab(label_id, x, y, cls="ship", obj="", conf=0, px=None, deg=None,
        derived=False, masks=None):
    entry = {"id": label_id, "class_name": cls, "pixel_x": value(float(x)),
             "pixel_y": value(float(y)), "object_id": obj,
             "confidence": conf, "px_rad": px, "deg": deg,
             "derived": derived}
    if masks:
        entry["masks"] = masks
    return entry


def rle(width, height, rects):
    """A mask entry's run string: ``rects`` (x0, y0, x1, y1) painted, in a
    width x height window."""
    grid = np.zeros((height, width), dtype=bool)
    for x0, y0, x1, y1 in rects:
        grid[y0:y1, x0:x1] = True
    runs, current, run = [], False, 0
    for v in grid.ravel():
        if bool(v) == current:
            run += 1
        else:
            runs.append(run)
            current, run = bool(v), 1
    runs.append(run)
    return ",".join(str(r) for r in runs)


def mask(name, x0, y0, width, height, rects):
    return {"name": name, "x0": x0, "y0": y0, "width": width,
            "height": height, "rle": rle(width, height, rects)}


def estimate_cases():
    cases = []
    sets = {
        "plain": [
            {"path": "rgb8.tif", "src_width": 64, "src_height": 48,
             "labels": [lab(1, 20.3, 15.7), lab(2, 22.0, 16.0, "boat"),
                        lab(3, 2.0, 46.5)],
             "protect": [{"id": 1}, {"id": 2}, {"id": 3},
                         lab(4, 50.0, 10.0, "car")]},
            {"path": "gray8.tif", "src_width": 50, "src_height": 40,
             "labels": [], "protect": []},
            {"path": "small.tif", "src_width": 10, "src_height": 8,
             "labels": [lab(5, 5.0, 4.0, "boat")]},
            {"path": "unknown.tif", "src_width": 0, "src_height": 0,
             "labels": [lab(6, 5.0, 4.0), lab(7, 6.0, 4.0, "boat")]},
            {"path": "only.tif", "src_width": 64, "src_height": 48,
             "examples_only": True, "labels": [lab(8, 30.0, 30.0)]},
        ],
        "none": [],
        "nan": [{"path": "rgb8.tif", "src_width": 64, "src_height": 48,
                 "labels": [lab(9, "nan", 3.0)]}],
        "nan_unknown_size": [{"path": "x.tif", "labels": [lab(9, "nan", 3.0)]}],
    }
    for name, spec in sets.items():
        for args in ((16, 16, 0.5, 3, 4, "uint8", None),
                     (16, 16, 0.5, 1, 0, "float32", ["boat", "ship"]),
                     (12, 10, 0.25, 3, 3, "float16", ["ship", "car"]),
                     (16, 16, 0.0, 3, 16, "uint8", ["nobody"]),
                     (8, 8, 0.95, 1, 2, "uint8",
                      ["ship", "boat", "ship"])):
            w, h, overlap, channels, offset, dtype, names = args
            fixed = json.loads(json.dumps(spec))
            for item in fixed:
                item["path"] = "{SRC}/" + item["path"]
            images = requests_of(fixed)
            try:
                estimate = h5e.estimate_export(
                    images, w, h, overlap, channels, offset,
                    pixel_dtype=dtype, class_names=names)
                result = dict(estimate)
                result["per_class"] = [[k, v] for k, v in
                                       estimate["per_class"].items()]
                text = h5e.format_estimate(estimate)
                error = None
            except Exception as exc:     # noqa: BLE001 - recorded
                result, text, error = None, None, str(exc)
            cases.append({"set": name, "requests": fixed, "width": w,
                          "height": h, "overlap": overlap,
                          "channels": channels, "offset": offset,
                          "pixel_dtype": dtype, "class_names": names,
                          "estimate": result, "text": text, "error": error})
    texts = []
    for total, examples, negatives, size, spread in (
            (0, 0, 0, 0, []), (1, 1, 0, 500, [["ship", 1]]),
            (2, 1, 1, 1023, []), (3, 1, 2, 1024, [["a", 1], ["b", 2]]),
            (1234567, 1000, 1233567, 1536, []),
            (10, 5, 5, 10 * 1024 * 1024 + 1, [["Ünïcode 船", 5]]),
            (10, 5, 5, 5 * 1024 ** 4, []), (10, 5, 5, 3000 * 1024 ** 4, []),
            (10, 5, 5, 1048575, []), (10, 5, 5, 1048576 - 52, [])):
        estimate = {"total": total, "examples": examples,
                    "negatives": negatives, "bytes": size,
                    "per_class": dict(spread)}
        texts.append({"estimate": {"total": total, "examples": examples,
                                   "negatives": negatives, "bytes": size,
                                   "per_class": spread},
                      "text": h5e.format_estimate(estimate)})
    return cases, texts


# --- the pixels of one window --------------------------------------------------

WINDOWS = {
    "rgb8.tif": [(0, 0, 16, 16), (48, 32, 16, 16), (10, 7, 12, 10)],
    "rgb8_nd.tif": [(0, 0, 16, 16), (16, 12, 16, 16), (40, 28, 16, 16),
                    (0, 32, 16, 16), (2, 2, 3, 3)],
    "gray8.tif": [(0, 0, 16, 16), (34, 24, 16, 16)],
    "u16.tif": [(0, 0, 16, 16), (10, 10, 16, 16), (30, 28, 16, 16),
                (44, 34, 16, 16)],
    "f32.tif": [(40, 0, 16, 16), (36, 2, 16, 16), (0, 28, 16, 16),
                (0, 34, 16, 16), (20, 20, 16, 16), (41, 1, 3, 2),
                (38, 0, 4, 2), (40, 12, 16, 7)],
    "f32_sentinel.tif": [(0, 0, 16, 16), (10, 0, 16, 16), (20, 10, 16, 16),
                         (30, 0, 16, 16), (16, 0, 4, 4)],
    "f64.tif": [(0, 0, 16, 16), (24, 24, 16, 16)],
    "f32_rgb.tif": [(0, 0, 16, 16), (5, 9, 12, 10)],
    "rgba.tif": [(0, 0, 16, 16), (10, 10, 16, 16), (34, 24, 16, 16)],
    "masked.tif": [(0, 0, 16, 16), (0, 10, 16, 16), (30, 24, 16, 16)],
    "five.tif": [(0, 0, 16, 16), (2, 2, 6, 6), (30, 20, 16, 16)],
    "i32.tif": [(0, 0, 16, 16), (24, 24, 16, 16)],
    "palette.tif": [(0, 0, 16, 16)],
    "u16_one.tif": [(0, 0, 12, 12), (4, 4, 16, 16), (24, 14, 16, 16)],
    "big.tif": [(284, 244, 16, 16)],
}


def window_cases():
    out = []
    for name, windows in WINDOWS.items():
        with gdal_config.opened(src(name)) as dataset:
            scaling = snippets.cached_band_scaling(dataset)
            for (x, y, w, h) in windows:
                window = h5e.Window(x, y, w, h)
                entry = {"image": name, "window": [x, y, w, h]}
                for channels in (1, 3):
                    stats = {}
                    arr = snippets._window_pixels(
                        dataset, window, channels, dataset.nodata,
                        scaling=scaling, stats=stats)
                    entry[f"bytes{channels}"] = (
                        None if arr is None else
                        {"shape": list(arr.shape), "digest": sha(arr)})
                    entry[f"nodata{channels}"] = stats.get("nodata", 0)
                stats = {}
                arr = h5e._float_window_pixels(dataset, window, None,
                                               stats=stats)
                if arr is None:
                    entry["floats"] = None
                else:
                    entry["floats"] = {
                        "shape": list(arr.shape), "digest": sha(arr),
                        "half": sha(arr.astype(np.float16)),
                        "first": value(arr.flat[0]),
                        "sum": value(float(arr.astype(np.float64).sum()))}
                entry["float_nodata"] = stats.get("nodata", 0)
                out.append(entry)
    return out


# --- whole exports -------------------------------------------------------------

class CountingWorker(h5e.H5ExportWorker):
    """The worker, its cancel flag counted: True from the read after the
    ``cancel_at``-th on."""

    def __init__(self, out_path, images, options, cancel_at=None):
        self._reads = 0
        self._cancel_at = cancel_at
        super().__init__(out_path, images, options)

    @property
    def _cancelled(self):
        self._reads += 1
        return self._cancel_at is not None and self._reads > self._cancel_at

    @_cancelled.setter
    def _cancelled(self, _value):
        pass


DEFAULTS = {"height": 16, "width": 16, "overlap": 0.5, "channels": 3,
            "pixel_dtype": "uint8", "split_value": 0, "chunk": 1,
            "positive_offset": 4, "compression": None,
            "examples_scope": "all", "negatives_scope": "all",
            "object_ids": [], "split_negatives": False,
            "negative_ratio": [0.7, 0.15, 0.15],
            "classes": ["ship", "boat", "hard_negative"]}


class FakeStatus:
    def __init__(self):
        self.notes = []

    def showMessage(self, text, _ms):
        self.notes.append(text)


def finished_message(result, error, rejected):
    """MainWindow._on_h5_finished's box and status note."""
    shown = []

    def box(kind):
        def show(_parent, title, text):
            shown.append({"kind": kind, "title": title, "text": text})
        return show

    window = types.SimpleNamespace(
        _h5_dialog=None, _h5_thread=None, _h5_total=0, _h5_rejected=rejected,
        statusBar=FakeStatus())
    with mock.patch.object(mw.QMessageBox, "information", box("information")), \
            mock.patch.object(mw.QMessageBox, "warning", box("warning")):
        mw.MainWindow._on_h5_finished(window, result, error)
    return {"box": [dict(s, text=tokens(s["text"])) for s in shown],
            "status": [tokens(n) for n in window.statusBar.notes]}


def run_export(case):
    options = dict(DEFAULTS, **case.get("options", {}))
    options["negative_ratio"] = tuple(options["negative_ratio"])
    out_path = case["out"].replace("{OUT}", DST.as_posix())
    start = case.get("start")
    if start:
        if start.startswith("seed:"):
            shutil.copyfile(SEEDS / start[5:], out_path)
        elif start == "empty":
            Path(out_path).write_bytes(b"")
    images = requests_of(case["requests"])
    progress, finished = [], []
    worker = CountingWorker(out_path, images, options,
                            cancel_at=case.get("cancel_at"))
    worker.progress.connect(lambda i, t, s: progress.append([i, t, s]))
    worker.finished.connect(lambda r, e: finished.append((r, e)))
    seed = case.get("seed", 0)
    real = np.random.default_rng
    with mock.patch("numpy.random.default_rng",
                    lambda *args: real(seed)):
        worker.process()
    (result, error), = finished
    summary = None
    if result is not None:
        summary = {
            "total": result["total"], "path": tokens(result["path"]),
            "cancelled": bool(result["cancelled"]),
            "errors": [[tokens(p), tokens(e)] for p, e in result["errors"]],
            "skipped_masks": [[tokens(p), tokens(n)]
                              for p, n in result["skipped_masks"]],
            "added_classes": list(result["added_classes"]),
            "dropped_classes": list(result["dropped_classes"]),
            "split_negatives": bool(result["split_negatives"]),
            "negative_counts": list(result["negative_counts"]),
            "excluded": int(result["excluded"])}
    exists = os.path.exists(out_path) and os.path.getsize(out_path) > 0
    try:
        described = h5_describe(out_path) if exists else None
    except OSError:
        described = None
    rejected = case.get("rejected", 0)
    case_out = dict(case)
    case_out["options"] = dict(options, negative_ratio=list(
        options["negative_ratio"]))
    case_out.update({
        "progress": progress, "summary": summary, "error": tokens(error),
        "reads": worker._reads,
        "message": finished_message(result, error, rejected),
        "file": described,
        "settings": settings_json(h5e.read_settings(out_path))})
    return case_out


R1 = [lab(1, 20.3, 15.7, "ship", "o1", 3, 0.5, 120.0),
      lab(2, 22.0, 16.0, "boat", "o2", 6, None, 45.0, True),
      lab(3, 2.0, 46.5, "ship", "o3", 5, 1.0, None, True),
      lab(4, 40.0, 30.0, "car", "o4", 2, -0.25, 300.5, True)]
P1 = [{"id": 1}, {"id": 2}, {"id": 3}, {"id": 4}]


def basic(path, labels=None, protect=None, **extra):
    item = {"path": path, "labels": labels or [], "protect": protect or []}
    item.update(extra)
    return item


def many_kinds(dtype_labels=True):
    """Requests over most of the images, a label or two on each."""
    out = []
    spots = {"rgb8_nd.tif": (30, 30), "u16.tif": (40, 40),
             "f32.tif": (30, 20), "f32_sentinel.tif": (30, 25),
             "f64.tif": (20, 20), "f32_rgb.tif": (20, 20),
             "five.tif": (25, 20), "i32.tif": (20, 20), "rgba.tif": (25, 20),
             "masked.tif": (25, 20), "gray8.tif": (25, 20),
             "palette.tif": (20, 20), "u16_one.tif": (20, 15)}
    for index, (name, (x, y)) in enumerate(spots.items()):
        label_id = 100 + index
        labels = [lab(label_id, x + 0.3, y - 0.2, "ship", f"k{index}",
                      index % 6, 0.1 * index if dtype_labels else None,
                      10.0 * index)]
        out.append(basic(name, labels, [{"id": label_id}],
                         location=f"place {index}"))
    return out


def failing_big():
    """big.tif with 64 labels - 576 example crops, past a flush, each with
    an object id, a rating and an orientation, and every one touched by
    the first label's mask (576 masks, past a flush of those too) - and a
    protected label off the raster, which fails the image after them all."""
    sea = mask("sea", 0, 0, 300, 260, [(0, 0, 300, 260)])
    labels = [lab(300 + 8 * j + i, 16.0 + 36.0 * i, 16.0 + 32.0 * j, "boat",
                  f"big{8 * j + i}", 3, 0.25, 45.0,
                  masks=[sea] if i == j == 0 else None)
              for j in range(8) for i in range(8)]
    return basic("big.tif", labels,
                 [{"id": label["id"]} for label in labels]
                 + [lab(399, "inf", 3.0)])


M_ENTRY = mask("hull", 16, 10, 12, 10, [(2, 2, 8, 7)])
M_BIG = mask("wake", 0, 0, 64, 48, [(30, 20, 50, 40), (0, 0, 2, 2)])
M_EMPTY = mask("nothing", 5, 5, 4, 4, [])
M_FAR = mask("far", 60, 44, 4, 4, [(0, 0, 4, 4)])
M_PROTECT = mask("other hull", 36, 26, 8, 8, [(1, 1, 7, 7)])


def export_cases():
    cases = [
        {"name": "rgb_basic", "out": "{OUT}/rgb_basic.h5",
         "requests": [basic("rgb8.tif", R1, P1, location="Säo Paulo 港")]},
        {"name": "gray", "out": "{OUT}/gray.h5",
         "options": {"channels": 1},
         "requests": [basic("rgb8.tif", R1, P1),
                      basic("gray8.tif", [lab(10, 25.0, 20.0)]),
                      basic("u16.tif", [lab(11, 40.0, 40.0, "boat")]),
                      basic("palette.tif"), basic("rgba.tif"),
                      basic("masked.tif")]},
        {"name": "rgb_kinds", "out": "{OUT}/rgb_kinds.h5",
         "options": {"overlap": 0.25, "positive_offset": 3,
                     "compression": "gzip"},
         "requests": many_kinds()},
        {"name": "float32", "out": "{OUT}/float32.h5",
         "options": {"pixel_dtype": "float32", "channels": 1,
                     "compression": "lzf", "chunk": 3},
         "requests": many_kinds()},
        {"name": "float16", "out": "{OUT}/float16.h5",
         "options": {"pixel_dtype": "float16", "channels": 1,
                     "compression": "gzip", "chunk": 2,
                     "positive_offset": 0},
         "requests": many_kinds(False)},
        {"name": "lzf_chunks", "out": "{OUT}/lzf_chunks.h5",
         "options": {"compression": "lzf", "chunk": 4},
         "requests": [basic("rgb8.tif", R1, P1)]},
        {"name": "split", "out": "{OUT}/split.h5", "seed": 7,
         "options": {"split_negatives": True,
                     "negative_ratio": [0.6, 0.2, 0.2], "split_value": 1},
         "requests": [basic("rgb8.tif", R1, P1), basic("gray8.tif"),
                      basic("rgb8_nd.tif")]},
        {"name": "split_odd", "out": "{OUT}/split_odd.h5", "seed": 99,
         "options": {"split_negatives": True,
                     "negative_ratio": [0.5, 0.5, 0.0], "split_value": 2,
                     "overlap": 0.0},
         "requests": [basic("gray8.tif"), basic("f32_sentinel.tif"),
                      basic("u16.tif")]},
        {"name": "split_off", "out": "{OUT}/split_off.h5", "seed": 5,
         "options": {"split_negatives": False,
                     "negative_ratio": [0.2, 0.3, 0.5], "split_value": 2},
         "requests": [basic("gray8.tif")]},
        {"name": "masks", "out": "{OUT}/masks.h5",
         "requests": [
             basic("rgb8.tif",
                   [lab(20, 22.0, 15.0, "ship", "m1", 4, masks=[M_ENTRY,
                                                                M_EMPTY]),
                    lab(21, 50.0, 30.0, "boat", "m2", masks=[M_BIG])],
                   [{"id": 20}, {"id": 21},
                    lab(22, 40.0, 30.0, "car", "m3",
                        masks=[M_PROTECT, M_FAR])]),
             basic("gray8.tif", [lab(23, 10.0, 10.0, "ship", "m4",
                                     masks=[mask("hull", 0, 0, 50, 40,
                                                 [(5, 5, 15, 15)])])],
                   [{"id": 23}], examples_only=True)]},
        {"name": "masks_chunked", "out": "{OUT}/masks_chunked.h5",
         "options": {"chunk": 4, "compression": "gzip", "channels": 1},
         "requests": [basic("rgb8.tif",
                            [lab(20, 22.0, 15.0, "ship", "m1",
                                 masks=[M_ENTRY, M_BIG])],
                            [{"id": 20}], examples_only=True)]},
        {"name": "bad_masks", "out": "{OUT}/bad_masks.h5",
         "requests": [
             basic("rgb8.tif", [lab(30, 20.0, 20.0, masks=[
                 dict(M_ENTRY, rle="3,-2,119")])]),
             basic("gray8.tif", [lab(31, 20.0, 20.0, masks=[
                 dict(M_ENTRY, rle="3,2,4")])]),
             basic("rgb8_nd.tif", [lab(32, 30.0, 30.0, masks=[
                 {k: v for k, v in M_ENTRY.items() if k != "x0"}])]),
             basic("u16.tif", [lab(33, 40.0, 40.0, masks=[
                 {k: v for k, v in M_ENTRY.items() if k != "height"}])]),
             basic("masked.tif", [lab(34, 25.0, 25.0, masks=[
                 {k: v for k, v in M_ENTRY.items() if k != "rle"}])]),
             # No name: the image fails before anything of it is written
             # (it was asked for at the first crop the mask touched, and
             # the crops before stayed in the file; 3.0.0).
             basic("rgba.tif", [lab(35, 25.0, 20.0, masks=[
                 {k: v for k, v in mask("x", 20, 15, 8, 8,
                                        [(0, 0, 8, 8)]).items()
                  if k != "name"}])]),
             # On a label only protected: left out and said, the image
             # exported (it failed the whole image; 3.0.0).
             basic("palette.tif", [lab(36, 20.0, 20.0)],
                   [{"id": 36}, lab(37, 5.0, 5.0, "boat", masks=[
                       dict(M_ENTRY, rle="1,1")])]),
             basic("gray8.tif", [lab(38, 25.0, 20.0)],
                   [{"id": 38}, lab(39, 40.0, 30.0, "ship", masks=[
                       {k: v for k, v in M_ENTRY.items() if k != "name"},
                       M_FAR])])]},
        # An image that fails part way is taken back out of the file - here
        # after its examples crossed a flush (512 rows) and made columns and
        # the mask table; nothing of it stays (3.0.0).
        {"name": "rollback_fresh", "out": "{OUT}/rollback_fresh.h5",
         "options": {"channels": 1},
         "requests": [basic("gray8.tif", [lab(120, 20.0, 20.0)],
                            examples_only=True),
                      failing_big(), basic("rgb8.tif", [lab(121, 30.0, 20.0)],
                                           examples_only=True)]},
        # The same, with rows of the image before it still buffered when
        # the flush made those columns: they keep them.
        {"name": "rollback_owed", "out": "{OUT}/rollback_owed.h5",
         "options": {"channels": 1},
         "requests": [basic("rgb8.tif", [lab(20, 22.0, 15.0, "ship", "m1", 4,
                                             0.5, 30.0, masks=[M_ENTRY])],
                            [{"id": 20}], examples_only=True),
                      failing_big(),
                      basic("gray8.tif", [lab(122, 20.0, 20.0)],
                            examples_only=True)]},
        {"name": "split_minus_one", "out": "{OUT}/split_minus_one.h5",
         "options": {"split_value": -1, "split_negatives": True},
         "requests": [basic("gray8.tif")]},
        {"name": "split_three", "out": "{OUT}/split_three.h5",
         "options": {"split_value": 3},
         "requests": [basic("gray8.tif")]},
        {"name": "no_hard_negative", "out": "{OUT}/no_hard_negative.h5",
         "options": {"classes": ["ship", "boat"]},
         "requests": [basic("rgb8.tif", R1, P1)]},
        {"name": "troubles", "out": "{OUT}/troubles.h5",
         "requests": [
             basic("missing.tif", [lab(40, 5.0, 5.0)]),
             basic("junk.tif", [lab(41, 5.0, 5.0)]),
             basic("rgb8.tif", [lab(42, 20.0, 20.0), lab(43, "nan", 5.0)]),
             basic("gray8.tif", [lab(44, 20.0, 20.0)],
                   [{"id": 44}, lab(45, "inf", 3.0)]),
             basic("small.tif", [lab(46, 5.0, 4.0)]),
             basic("", [lab(47, 5.0, 4.0)]),
             basic("rgb8.tif", [lab(48, 30.0, 20.0, "nobody")]),
             basic("gray8.tif", [lab(49, 30.0, 20.0, "boat")],
                   examples_only=True)]},
        {"name": "examples_only", "out": "{OUT}/examples_only.h5",
         "requests": [basic("rgb8.tif", R1, P1, examples_only=True),
                      basic("gray8.tif", [],
                            [lab(50, 25.0, 20.0, "car"),
                             lab(51, 3.0, 3.0, "ship")]),
                      basic("u16.tif", [], [])]},
        {"name": "offset0_overlap0", "out": "{OUT}/offset0.h5",
         "options": {"positive_offset": 0, "overlap": 0.0},
         "requests": [basic("rgb8.tif", R1, P1), basic("gray8.tif")]},
        {"name": "overlap95", "out": "{OUT}/overlap95.h5",
         "options": {"overlap": 0.95, "channels": 1,
                     "positive_offset": 7},
         "requests": [basic("gray8.tif", [lab(60, 25.0, 20.0)],
                            [{"id": 60}])]},
        {"name": "rect", "out": "{OUT}/rect.h5",
         "options": {"height": 10, "width": 12, "positive_offset": 5},
         "requests": [basic("rgb8.tif", R1, P1), basic("u16.tif")]},
        {"name": "big", "out": "{OUT}/big.h5",
         "options": {"channels": 1, "chunk": 64, "compression": "gzip"},
         "requests": [basic("big.tif", [lab(70, 150.0, 130.0, "boat", "b",
                                            masks=[mask("m", 140, 120, 20,
                                                        20, [(0, 0, 20,
                                                              20)])])],
                            [{"id": 70}])]},
        {"name": "unicode", "out": "{OUT}/ünïcode 船.h5",
         "options": {"classes": ["Ünïcode 船", "voilier à quai",
                                 "hard_negative"]},
         "requests": [basic("rgb8.tif",
                            [lab(80, 20.0, 20.0, "Ünïcode 船", "objet 船"),
                             lab(81, 40.0, 30.0, "voilier à quai",
                                 "ñ")], [{"id": 80}, {"id": 81}],
                            location="Zürich")]},
        {"name": "nothing", "out": "{OUT}/nothing.h5", "requests": []},
        {"name": "no_samples", "out": "{OUT}/no_samples.h5",
         "requests": [basic("small.tif", [lab(90, 5.0, 4.0)])]},
        {"name": "missing_folder", "out": "{OUT}/no such folder/x.h5",
         "requests": [basic("rgb8.tif", R1, P1)]},
        {"name": "no_hard_negative_last", "out": "{OUT}/hn_first.h5",
         "options": {"classes": ["hard_negative", "ship", "boat"]},
         "requests": [basic("rgb8.tif", R1, P1)]},
    ]
    # Cancel at the n-th read of the flag: before the first image, inside
    # the crops, inside the grid, between images, at the very last read.
    for cancel_at in (None, 0, 1, 2, 5, 40, 41, 76, 81, 82):
        cases.append({
            "name": f"cancel_{cancel_at}", "cancel_at": cancel_at,
            "out": f"{{OUT}}/cancel_{cancel_at}.h5",
            "requests": [basic("rgb8.tif", R1[:2], P1[:2]),
                         basic("gray8.tif", [lab(91, 10.0, 10.0)],
                               examples_only=True),
                         basic("missing.tif", [lab(92, 1.0, 1.0)]),
                         basic("f64.tif")]})
    # Appends, one onto the last.
    series = [
        {"name": "series_base",
         "options": {"classes": ["ship", "boat", "hard_negative"]},
         "requests": [basic("rgb8.tif", R1, P1)]},
        {"name": "series_reorder", "rejected": 3,
         "options": {"classes": ["boat", "ship", "car", "hard_negative"]},
         "requests": [basic("gray8.tif", [lab(100, 20.0, 20.0, "car", "s",
                                              2, 0.3, 10.0)])]},
        {"name": "series_stranded",
         "options": {"classes": ["boat", "car", "hard_negative"]},
         "requests": [basic("gray8.tif")]},
        # Three gone at once, named in sorted order (not the file's).
        {"name": "series_stranded_three",
         "options": {"classes": ["dinghy", "hard_negative"]},
         "requests": [basic("gray8.tif")]},
        {"name": "series_size", "options": {"height": 12, "width": 12},
         "requests": [basic("gray8.tif")]},
        {"name": "series_dtype",
         "options": {"pixel_dtype": "float32", "channels": 3,
                     "classes": ["boat", "ship", "car", "hard_negative"]},
         "requests": [basic("gray8.tif")]},
        {"name": "series_channels", "options": {"channels": 1},
         "requests": [basic("gray8.tif")]},
        {"name": "series_masks",
         "options": {"classes": ["boat", "ship", "car", "hard_negative"],
                     "chunk": 2, "compression": "gzip",
                     "positive_offset": 0},
         "requests": [basic("rgb8.tif",
                            [lab(101, 22.0, 15.0, "ship", "q", 5,
                                 masks=[M_ENTRY])],
                            [{"id": 101}], examples_only=True,
                            location="here")]},
        {"name": "series_drop",
         "options": {"classes": ["ship", "boat", "dinghy", "hard_negative"]},
         "requests": [basic("rgb8.tif", [lab(102, 30.0, 30.0, "dinghy")],
                            examples_only=True)]},
        {"name": "series_drop_unused",
         "options": {"classes": ["boat", "ship", "car", "hard_negative"]},
         "requests": [basic("rgb8.tif", [lab(103, 30.0, 30.0, "car")],
                            examples_only=True)]},
    ]
    for step in series:
        step["out"] = "{OUT}/series.h5"
        cases.append(step)
    # Appends onto files another tool wrote.
    for seed_name, extra in (
            ("fixed.h5", {}), ("foreign_fixed.h5", {}),
            ("foreign_resizable.h5", {}), ("foreign_short.h5", {}),
            ("misaligned.h5", {}), ("fixed_misaligned.h5", {}),
            ("legacy.h5", {}),
            ("half.h5", {"pixel_dtype": "float16", "channels": 1}),
            ("gzip_masks.h5", {"compression": "gzip"}),
            ("no_classes.h5", {}), ("junk.h5", {}), ("other.h5", {}),
            ("stranded_unused.h5", {}),
            # 3.0.0: a limited column kept whole; a refused append that
            # leaves the file as it was; other data refused up front; an
            # HDF5 file of nothing written into; a mask table made on an
            # append with the file's storage, not the export's.
            ("foreign_settings.h5", {}), ("foreign_stranded.h5", {}),
            ("other_many.h5", {}), ("nothing.h5", {}),
            ("gzip_plain.h5", {"chunk": 1, "compression": None})):
        options = dict(extra)
        cases.append({
            "name": "seed_" + seed_name[:-3], "start": "seed:" + seed_name,
            "out": "{OUT}/seed_" + seed_name, "options": options,
            "requests": [basic("rgb8.tif", R1[:2], P1[:2],
                               location="seeded"),
                         basic("gray8.tif", [lab(110, 20.0, 20.0, "ship",
                                                 "z", 1, masks=[mask(
                                                     "dot", 18, 18, 4, 4,
                                                     [(1, 1, 3, 3)])])],
                               [{"id": 110}], examples_only=True)]})
    cases.append({"name": "empty_file", "start": "empty",
                  "out": "{OUT}/empty.h5",
                  "requests": [basic("gray8.tif")]})
    return cases


# --- files only another tool writes ---------------------------------------------

def python_export(path, requests, **options):
    opts = dict(DEFAULTS, **options)
    opts["negative_ratio"] = tuple(opts["negative_ratio"])
    worker = h5e.H5ExportWorker(str(path), requests_of(requests), opts)
    done = []
    worker.finished.connect(lambda r, e: done.append((r, e)))
    real = np.random.default_rng
    with mock.patch("numpy.random.default_rng", lambda *a: real(3)):
        worker.process()
    (result, error), = done
    assert not error, error


SEED_REQUESTS = [basic("gray8.tif", [lab(200, 20.0, 20.0, "boat", "s1", 2,
                                         0.25, 90.0)],
                       [{"id": 200}], location="seed place")]


def make_seeds():
    """The seed files; what each is."""
    notes = {}

    path = SEEDS / "fixed.h5"
    python_export(DST / "fixed_src.h5", SEED_REQUESTS)
    with h5py.File(DST / "fixed_src.h5", "r") as source, \
            h5py.File(path, "w") as out:
        # optimize_h5.py: plain create_dataset calls, fixed-size.
        for name in source:
            data = source[name][()]
            out.create_dataset(name, data=data, dtype=source[name].dtype)
        for key, val in source.attrs.items():
            out.attrs[key] = val
    notes["fixed.h5"] = "rewritten fixed-size, as optimize_h5.py does"

    path = SEEDS / "foreign_fixed.h5"
    python_export(path, SEED_REQUESTS)
    with h5py.File(path, "a") as f:
        rows = f["images"].shape[0]
        f["removed"] = np.array([i % 3 == 0 for i in range(rows)])
        f["removed"].attrs["by"] = "curation"
        f["score"] = np.arange(rows, dtype=">i4")
    notes["foreign_fixed.h5"] = "the trainer's removed column, fixed-size"

    path = SEEDS / "foreign_resizable.h5"
    python_export(path, SEED_REQUESTS, compression="gzip")
    with h5py.File(path, "a") as f:
        rows = f["images"].shape[0]
        f.create_dataset("removed", data=np.ones(rows, dtype="uint8"),
                         maxshape=(None,), chunks=(64,), compression="gzip")
        f["removed"].attrs["note"] = "kept"
        f.create_dataset("weight", data=np.linspace(0, 1, rows,
                                                    dtype="float32"),
                         maxshape=(None,), chunks=(16,), fillvalue=-1.0)
        f.create_dataset("pairs", data=np.zeros((rows, 2), dtype="int8"))
        f.create_dataset("notes", data=["n"] * rows,
                         dtype=h5py.string_dtype())
        f.create_group("extra").create_dataset("inside", data=[1, 2, 3])
        f.create_dataset("flags", data=np.zeros(rows, dtype=bool),
                         maxshape=(rows * 10,), chunks=(8,))
    notes["foreign_resizable.h5"] = "resizable foreign columns and others"

    path = SEEDS / "foreign_short.h5"
    python_export(path, SEED_REQUESTS)
    with h5py.File(path, "a") as f:
        rows = f["images"].shape[0]
        f["removed"] = np.zeros(rows - 1, dtype=bool)
    notes["foreign_short.h5"] = "a foreign column a row short"

    path = SEEDS / "misaligned.h5"
    python_export(path, SEED_REQUESTS)
    with h5py.File(path, "a") as f:
        f["split"].resize(f["split"].shape[0] - 2, axis=0)
    notes["misaligned.h5"] = "split two rows short"

    # Both at once: the fixed-size refusal is the one said.
    path = SEEDS / "fixed_misaligned.h5"
    with h5py.File(SEEDS / "fixed.h5", "r") as source, \
            h5py.File(path, "w") as out:
        for name in source:
            data = source[name][()]
            if name == "split":
                data = data[:-2]
            out.create_dataset(name, data=data, dtype=source[name].dtype)
        for key, val in source.attrs.items():
            out.attrs[key] = val
    notes["fixed_misaligned.h5"] = "fixed-size and split two rows short"

    path = SEEDS / "legacy.h5"
    with h5py.File(path, "w") as f:
        f.create_dataset("images", data=np.arange(2 * 16 * 16 * 3,
                                                  dtype="uint8")
                         .reshape(2, 16, 16, 3),
                         maxshape=(None, 16, 16, 3), chunks=(1, 16, 16, 3))
        f.create_dataset("labels", data=np.array([0, 1], dtype="uint16"),
                         maxshape=(None,), chunks=(4096,))
        f.create_dataset("gt", data=np.array([True, False]),
                         maxshape=(None,), chunks=(4096,))
        f.create_dataset("split", data=np.array([0, 0], dtype="uint8"),
                         maxshape=(None,), chunks=(4096,))
        f.create_dataset("classes", data=np.array(
            ["ship", "hard_negative"], dtype=h5py.string_dtype("utf-8")))
        f.attrs["height"] = 16
        f.attrs["width"] = 16
        f.attrs["channels"] = 3
    notes["legacy.h5"] = "from before the optional columns: two rows"

    path = SEEDS / "half.h5"
    python_export(path, SEED_REQUESTS, pixel_dtype="float16", channels=1)
    notes["half.h5"] = "float16 pixels"

    path = SEEDS / "gzip_masks.h5"
    python_export(path, [basic("rgb8.tif", [lab(201, 22.0, 15.0, "ship",
                                                "g", masks=[M_ENTRY])],
                               [{"id": 201}], examples_only=True)],
                  compression="gzip", chunk=2)
    notes["gzip_masks.h5"] = "gzip, with masks already"

    path = SEEDS / "no_classes.h5"
    python_export(path, SEED_REQUESTS)
    with h5py.File(path, "a") as f:
        del f["classes"]
    notes["no_classes.h5"] = "no classes dataset"

    (SEEDS / "junk.h5").write_text("not an HDF5 file at all")
    notes["junk.h5"] = "text"

    path = SEEDS / "other.h5"
    with h5py.File(path, "w") as f:
        f["foo"] = np.arange(5)
        f.attrs["made_by"] = "someone else"
    notes["other.h5"] = "HDF5 without images"

    path = SEEDS / "stranded_unused.h5"
    python_export(path, SEED_REQUESTS,
                  classes=["ship", "boat", "gone", "hard_negative"])
    notes["stranded_unused.h5"] = "a class no row uses, gone since"

    # Columns another tool wrote with a limited length: an append makes
    # each again unlimited with everything else of it kept - its type,
    # chunks, filters, fill value, attributes and their order (3.0.0).
    # (Not with times in the header: those would make the seed differ
    # each time it is written. tests/test_h5_export.cpp checks them.)
    path = SEEDS / "foreign_settings.h5"
    python_export(path, SEED_REQUESTS)
    with h5py.File(path, "a") as f:
        rows = f["images"].shape[0]
        removed = f.create_dataset(
            "removed", data=np.array([i % 2 == 0 for i in range(rows)]),
            maxshape=(rows + 3,), chunks=(2,), compression="gzip",
            compression_opts=4, shuffle=True, fletcher32=True,
            fillvalue=True, track_order=True)
        removed.attrs["zeta"] = "set by the curation tool"
        removed.attrs["alpha"] = np.array([1.5, 2.5])
        removed.attrs["mid"] = np.int8(3)
        removed.attrs["fixed"] = np.bytes_("abc")
        removed.attrs["big"] = np.array([1, 2], dtype=">i4")
        f["score"] = np.arange(rows, dtype=">i4")
        f["score"].attrs["unit"] = "points"
        f["score"].attrs["a_first"] = 1
        f.create_dataset("weight", data=np.linspace(0, 1, rows,
                                                    dtype="float32"),
                         maxshape=(rows,), chunks=(4,), fillvalue=-1.0)
    notes["foreign_settings.h5"] = ("limited columns with storage and "
                                    "attributes of their own")

    # Refused for a class in use that the project no longer has - with a
    # limited column the refused append used to have made again already.
    path = SEEDS / "foreign_stranded.h5"
    python_export(path, [basic("gray8.tif", [lab(202, 20.0, 20.0, "gone")],
                               [{"id": 202}], examples_only=True)],
                  classes=["ship", "boat", "gone", "hard_negative"])
    with h5py.File(path, "a") as f:
        rows = f["images"].shape[0]
        f.create_dataset("removed", data=np.zeros(rows, dtype=bool),
                         maxshape=(rows,), chunks=(1,))
        f["removed"].attrs["by"] = "curation"
    notes["foreign_stranded.h5"] = ("a class in use the project lost, and "
                                    "a limited column")

    path = SEEDS / "other_many.h5"
    with h5py.File(path, "w") as f:
        for name in ("b", "a", "c", "d"):
            f[name] = np.arange(3)
        f.create_group("e")
    notes["other_many.h5"] = "HDF5 without images, five names"

    path = SEEDS / "nothing.h5"
    with h5py.File(path, "w") as f:
        f.attrs["made_by"] = "someone else"
    notes["nothing.h5"] = "HDF5 holding nothing but an attribute"

    path = SEEDS / "gzip_plain.h5"
    python_export(path, SEED_REQUESTS, compression="gzip", chunk=3)
    notes["gzip_plain.h5"] = "gzip in chunks of three, no masks yet"

    path = SEEDS / "odd_attrs.h5"
    python_export(path, SEED_REQUESTS)
    with h5py.File(path, "a") as f:
        f.attrs["overlap"] = np.int32(1)
        f.attrs["split_negatives"] = np.int8(2)
        f.attrs["negative_ratio"] = np.array([0.5, 0.5], dtype="float32")
        f.attrs["positive_offset"] = np.float64(7.9)
    notes["odd_attrs.h5"] = "settings recorded in other types"

    path = SEEDS / "three_dims.h5"
    with h5py.File(path, "w") as f:
        f["images"] = np.zeros((2, 4, 4), dtype="uint8")
    notes["three_dims.h5"] = "images of three dimensions"

    path = SEEDS / "unchunked.h5"
    with h5py.File(path, "w") as f:
        f.create_dataset("images", data=np.zeros((1, 8, 8, 1), dtype="int16"))
    notes["unchunked.h5"] = "images contiguous, int16"

    path = SEEDS / "lzf_plain.h5"
    with h5py.File(path, "w") as f:
        f.create_dataset("images", shape=(0, 8, 8, 3), maxshape=(None, 8, 8, 3),
                         dtype="uint8", chunks=(5, 8, 8, 3), compression="lzf")
    notes["lzf_plain.h5"] = "lzf, chunks of five"

    (SEEDS / "empty.h5").write_bytes(b"")
    notes["empty.h5"] = "no bytes"
    return notes


def refusal_of(path):
    """_fixed_size_refusal of the file, or "" when it is no HDF5 file."""
    try:
        with h5py.File(path, "r") as f:
            return h5e._fixed_size_refusal(f)
    except OSError:
        return ""


def settings_cases(notes):
    out = []
    for name in sorted(notes):
        hdf5 = name not in ("junk.h5", "empty.h5")
        out.append({"path": "{SEEDS}/" + name,
                    "settings": settings_json(h5e.read_settings(
                        str(SEEDS / name))),
                    "described": h5_describe(SEEDS / name) if hdf5 else None,
                    "refusal": refusal_of(SEEDS / name) if hdf5 else "",
                    "note": h5e.existing_file_note(str(SEEDS / name))})
    for path in ("", "{SEEDS}/missing.h5", "{SEEDS}"):
        real = path.replace("{SEEDS}", SEEDS.as_posix())
        out.append({"path": path,
                    "settings": settings_json(h5e.read_settings(real)),
                    "described": None, "refusal": "",
                    "note": h5e.existing_file_note(real)})
    return out


def last_options_cases():
    """The last export's options as the settings keep them (3.0.0): the
    text an export leaves, and what is read back from texts of every
    kind - each option of the type the dialog takes, or left out."""
    whole = {"height": 96, "width": 64, "overlap": 0.25, "channels": 3,
             "pixel_dtype": "uint8", "split_value": 1, "chunk": 4,
             "positive_offset": 12, "compression": "gzip",
             "examples_scope": "visible", "negatives_scope": "flagged",
             "object_ids": [], "split_negatives": True,
             "negative_ratio": (0.6, 0.2, 0.2), "out_path": "C:/data/ä 船.h5"}
    on_object = {key: item for key, item in whole.items()
                 if key not in ("examples_scope", "negatives_scope",
                                "split_negatives")}
    on_object.update(object_ids=["A", "B"], compression=None,
                     pixel_dtype="float16", channels=1, positive_offset=0)
    texts = [h5e.last_options_text(whole), h5e.last_options_text(on_object),
             "", "not json", "[1, 2]", "null", "3", "{}", '"text"',
             '{"mystery": 1}',
             json.dumps({"height": "96", "width": True, "overlap": "0.5",
                         "split_negatives": 1, "negative_ratio": [0.5, 0.5],
                         "object_ids": ["a", 2], "compression": 4,
                         "chunk": 2.5, "channels": 1, "split_value": -1,
                         "out_path": None, "pixel_dtype": 8,
                         "examples_scope": ["all"]}),
             json.dumps({"overlap": 1, "negative_ratio": [1, 0, 0],
                         "positive_offset": False, "split_negatives": False,
                         "compression": "lzf", "negatives_scope": "",
                         "object_ids": []}),
             '{"overlap": NaN}', '{"overlap": 1e400}']
    cases = []
    for text in texts:
        parsed = h5e.parse_last_options(text)
        if "negative_ratio" in parsed:
            parsed["negative_ratio"] = list(parsed["negative_ratio"])
        cases.append({"text": text, "options": parsed})
    return {"key": h5e.LAST_OPTIONS_KEY, "cases": cases}


# --- the main window's part ---------------------------------------------------

class Gatherer:
    """The main window's export helpers over a project."""
    _h5_labels_for = mw.MainWindow._h5_labels_for
    _rejected_on = mw.MainWindow._rejected_on
    _h5_is_hn_source = mw.MainWindow._h5_is_hn_source
    _h5_counts = mw.MainWindow._h5_counts
    _h5_selection = mw.MainWindow._h5_selection
    _h5_images_for = mw.MainWindow._h5_images_for
    _h5_estimate = mw.MainWindow._h5_estimate
    _export_h5 = mw.MainWindow._export_h5

    def __init__(self, project, infos):
        self.project = project
        self._h5_last_options = {}
        self.canvas = types.SimpleNamespace(
            get_layer_infos=lambda: [dict(i) for i in infos])
        self.started = []

    def _start_h5_worker(self, out_path, images, options):
        self.started.append((out_path, images, options))


def make_project():
    project = labels_module.LabelProject()
    project.classes = ["ship", "boat", "car"]
    images = {}

    def image(name, width, height, location="", flagged=False):
        path = labels_module.canonical_path(src(name))
        img = project.add_image(path, Path(name).stem, "grp",
                                original_width=width,
                                original_height=height)
        img.location = location
        img.hard_negative_source = flagged
        images[name] = path
        return path

    def add(name, x, y, cls, obj, review="", conf=0, masks=None):
        path = images[name]
        made = project.add_label(cls, x, y, None, None, Path(name).stem,
                                 "grp", path)
        made.object_id = obj
        made.review = review
        made.confidence = conf
        if masks:
            made.masks = masks
        return made

    image("rgb8.tif", 64, 48, "harbour")
    image("gray8.tif", 50, 40, flagged=True)
    image("u16.tif", 60, 50)
    image("f32.tif", 60, 50, "sea", flagged=True)
    image("small.tif", 10, 8)
    image("five.tif", 50, 40)            # loaded, unlabelled
    image("unloaded.tif", 64, 48)        # labelled, not loaded
    image("unloaded_empty.tif", 64, 48)
    image("unloaded_rejected.tif", 64, 48)
    add("rgb8.tif", 20.3, 15.7, "ship", "A", conf=3, masks=[M_ENTRY])
    add("rgb8.tif", 22.0, 16.0, "boat", "B")
    add("rgb8.tif", 40.0, 30.0, "ship", "A", review="rejected")
    add("rgb8.tif", 50.0, 10.0, "gone", "C")
    add("rgb8.tif", 10.0, 40.0, "car", "", review="accepted")
    add("gray8.tif", 25.0, 20.0, "boat", "A")
    add("gray8.tif", 5.0, 5.0, "gone", "A", review="rejected")
    add("u16.tif", 30.0, 30.0, "ship", "D", review="recheck")
    add("u16.tif", 31.0, 30.0, "boat", "A")
    add("f32.tif", 30.0, 20.0, "gone", "E")
    add("small.tif", 5.0, 4.0, "car", "F")
    add("unloaded.tif", 5.0, 5.0, "ship", "A")
    add("unloaded_rejected.tif", 5.0, 5.0, "ship", "B", review="rejected")
    infos = [{"file_path": images["rgb8.tif"], "visible": True},
             {"file_path": images["gray8.tif"], "visible": False},
             {"file_path": images["u16.tif"], "visible": True},
             {"file_path": images["f32.tif"], "visible": False},
             {"file_path": images["small.tif"], "visible": True},
             {"file_path": images["five.tif"], "visible": True},
             {"file_path": src("not_in_project.tif"), "visible": True}]
    return project, infos


def request_json(request):
    return {"path": tokens(request.path),
            "labels": [lab_.id for lab_ in request.labels],
            "examples_only": request.examples_only,
            "location": request.location,
            "protect": [lab_.id for lab_ in request.protect],
            "src_width": request.src_width,
            "src_height": request.src_height}


class FakeDialog:
    """The export dialog: given what the main window gives it, says Export
    with the options the case chose."""
    answer = None
    made = []

    def __init__(self, counts, parent, defaults=None, selection=None,
                 estimator=None):
        self.counts = counts
        self.defaults = defaults
        self.selection = selection
        self.estimator = estimator
        FakeDialog.made.append(self)

    def exec_(self):
        return FakeDialog.answer is not None

    def output_path(self):
        return FakeDialog.answer[0]

    def options(self):
        return dict(FakeDialog.answer[1])


def remembered_json(memory):
    out = dict(memory)
    if "negative_ratio" in out:
        out["negative_ratio"] = list(out["negative_ratio"])
    if "out_path" in out:
        out["out_path"] = tokens(out["out_path"])
    return out


def gather_cases():
    project, infos = make_project()
    window = Gatherer(project, infos)
    out = {"project": json.loads(tokens(json.dumps(project.to_dict()))),
           "layers": [{"path": tokens(i["file_path"]),
                       "visible": i["visible"]} for i in infos]}
    out["counts"] = window._h5_counts(infos)
    out["counts_none"] = window._h5_counts([])
    out["labels_for"] = {tokens(i["file_path"]): [
        lab_.id for lab_ in window._h5_labels_for(i["file_path"])]
        for i in infos}
    out["rejected_on"] = window._rejected_on(
        [i["file_path"] for i in infos] + [src("unloaded_rejected.tif")])
    selections = []
    for ids in ([], ["A"], ["B", "F"], ["nobody"], ["A", "D", "E"]):
        selections.append({"ids": ids,
                           "selection": window._h5_selection(infos, ids)})
    out["selections"] = selections
    scopes = []
    for examples in ("none", "object", "object_visible", "visible", "all"):
        for negatives in ("none", "same", "visible", "flagged", "all"):
            for ids in ([], ["A"]):
                images = window._h5_images_for(infos, examples, negatives,
                                               ids)
                scopes.append({"examples": examples, "negatives": negatives,
                               "ids": ids,
                               "images": [request_json(r) for r in images]})
    out["scopes"] = scopes
    estimates = []
    for options in (dict(DEFAULTS),
                    dict(DEFAULTS, examples_scope="object", object_ids=["A"],
                         negatives_scope="none", width=12, height=10),
                    dict(DEFAULTS, pixel_dtype="float16", channels=1,
                         negatives_scope="flagged", overlap=0.25)):
        dialog = types.SimpleNamespace(options=lambda o=options: dict(o))
        estimate = window._h5_estimate(infos, dialog)
        estimates.append({"options": options,
                          "estimate": dict(estimate, per_class=[
                              [k, v] for k, v in
                              estimate["per_class"].items()])})
    out["estimates"] = estimates

    # _export_h5 from the refusals to what it remembers.
    flows = []

    def flow(name, gather, answer, object_ids=None):
        FakeDialog.answer = answer
        FakeDialog.made = []
        shown = []

        def box(kind):
            def show(_parent, title, text):
                shown.append({"kind": kind, "title": title, "text": text})
            return show
        before = remembered_json(gather._h5_last_options)
        gather.started = []
        with mock.patch.object(mw, "H5ExportDialog", FakeDialog), \
                mock.patch.object(mw.QMessageBox, "information",
                                  box("information")), \
                mock.patch.object(mw.QMessageBox, "warning", box("warning")):
            gather._export_h5(object_ids=object_ids)
        dialog = FakeDialog.made[0] if FakeDialog.made else None
        started = None
        if gather.started:
            out_path, images, options = gather.started[0]
            started = {"out_path": tokens(out_path),
                       "images": [request_json(r) for r in images],
                       "options": dict(options, negative_ratio=list(
                           options["negative_ratio"])),
                       "rejected": gather._h5_rejected}
        flows.append({
            "name": name, "object_ids": object_ids,
            "answer": (None if answer is None else
                       [tokens(answer[0]),
                        dict(answer[1], negative_ratio=list(
                            answer[1]["negative_ratio"]))]),
            "before": before, "shown": shown,
            "dialog": None if dialog is None else {
                "counts": dialog.counts,
                "defaults": remembered_json(dialog.defaults or {}),
                "selection": dialog.selection,
                "estimate": (lambda e: dict(e, per_class=[
                    [k, v] for k, v in e["per_class"].items()]))(
                        dialog.estimator(types.SimpleNamespace(
                            options=lambda: dict(answer[1]))))
                if answer is not None else None},
            "started": started,
            "after": remembered_json(gather._h5_last_options)})

    whole = dict(DEFAULTS)
    whole.pop("classes")
    whole["negative_ratio"] = (0.6, 0.2, 0.2)
    whole["split_negatives"] = True
    on_object = dict(whole, examples_scope="object", negatives_scope="none",
                     object_ids=["A"], split_negatives=False)
    nothing = dict(whole, examples_scope="none", negatives_scope="flagged")
    window = Gatherer(project, infos)
    flow("object_first", window, (DST.as_posix() + "/a.h5", on_object),
         ["A"])
    flow("whole", window, (DST.as_posix() + "/b.h5", whole))
    flow("object_after_whole", window,
         (DST.as_posix() + "/c.h5", dict(on_object, width=12)), ["A"])
    flow("cancelled_dialog", window, None)
    flow("visible_only", window,
         (DST.as_posix() + "/d.h5",
          dict(whole, examples_scope="visible", negatives_scope="same")))
    # Nothing flagged is loaded once gray8 and f32 are gone.
    bare_project, bare_infos = make_project()
    for name in ("gray8.tif", "f32.tif"):
        bare_project.images[labels_module.canonical_path(
            src(name))].hard_negative_source = False
    flow("no_images", Gatherer(bare_project, bare_infos),
         (DST.as_posix() + "/e.h5", nothing))
    flow("no_layers", Gatherer(project, []), (DST.as_posix() + "/f.h5", whole))
    reserved, reserved_infos = make_project()
    reserved.classes.append("hard_negative")
    flow("reserved_class", Gatherer(reserved, reserved_infos),
         (DST.as_posix() + "/g.h5", whole))
    out["flows"] = flows

    out["progress"] = [{"index": i, "total": t, "samples": s,
                        "text": f"Image {i + 1}/{t}  ({s:,} snippets so far)"}
                       for i, t, s in ((0, 1, 0), (4, 10, 1234),
                                       (99, 100, 1234567))]
    messages = []
    for result, error, rejected in (
            (None, "Unable to do it", 0),
            ({"total": 5, "path": "x.h5", "cancelled": False, "errors": [],
              "added_classes": [], "dropped_classes": [],
              "split_negatives": False, "negative_counts": [0, 0, 0],
              "excluded": 0}, "", 0),
            ({"total": 12345, "path": "C:/data/out.h5", "cancelled": True,
              "errors": [["C:/a/b.tif", "file not found"],
                         ["C:\\x\\y.tif", "boom"], ["z.tif", "e3"],
                         ["/q/r.tif", "e4"], ["s.tif", "e5"],
                         ["t.tif", "e6"]],
              "added_classes": ["car", "dinghy"],
              "dropped_classes": ["gone"], "split_negatives": True,
              "negative_counts": [1000, 20, 3], "excluded": 4321}, "", 2),
            ({"total": 0, "path": "y.h5", "cancelled": False, "errors": [],
              "added_classes": ["a"], "dropped_classes": [],
              "split_negatives": True, "negative_counts": [0, 0, 0],
              "excluded": 1}, "", 1234),
            # 3.0.0: past five, how many more; the masks left out.
            ({"total": 7, "path": "C:/o.h5", "cancelled": False,
              "errors": [[f"C:/img/{i}.tif", f"why {i}"] for i in range(1207)],
              "skipped_masks": [[f"D:\\m\\{i}.tif", f"label {i}: bad RLE"]
                                for i in range(6)],
              "added_classes": [], "dropped_classes": [],
              "split_negatives": False, "negative_counts": [0, 0, 0],
              "excluded": 0}, "", 0),
            ({"total": 2, "path": "p.h5", "cancelled": False, "errors": [],
              "skipped_masks": [["C:/a.tif", "label 3: 'name'"]],
              "added_classes": [], "dropped_classes": [],
              "split_negatives": False, "negative_counts": [0, 0, 0],
              "excluded": 0}, "", 0)):
        messages.append({"result": result, "error": error,
                         "rejected": rejected,
                         "message": finished_message(result, error,
                                                     rejected)})
    out["messages"] = messages
    return out


def write_images():
    """The test images, and what each holds."""
    images = []
    for recipe in RECIPES:
        path = rr.write_image(recipe, SRC)
        images.append({"recipe": recipe, "describe": rr.describe(path)})
    (SRC / "junk.tif").write_text("not a TIFF at all")
    return images


def main():
    if SEEDS.exists():
        shutil.rmtree(SEEDS)
    SEEDS.mkdir()
    images = write_images()

    notes = make_seeds()
    plan = plan_cases()
    estimates, estimate_texts = estimate_cases()
    plan["estimates"] = estimates
    plan["estimate_texts"] = estimate_texts
    windows = window_cases()
    exports = [run_export(case) for case in export_cases()]
    settings = settings_cases(notes)
    gather = gather_cases()

    data = {"images": images, "seeds": notes, "plan": plan,
            "windows": windows, "exports": exports, "settings": settings,
            "gather": gather, "last_options": last_options_cases()}
    text = json.dumps(data, indent=1, ensure_ascii=False, allow_nan=False)
    (OUT / "cases.json").write_text(text + "\n", encoding="utf-8")
    print(f"{len(exports)} exports, {len(windows)} windows, "
          f"{len(settings)} settings, {len(gather['scopes'])} scopes")
    shutil.rmtree(WORK, ignore_errors=True)


def counted_uuids():
    """uuid4 as a count, so the project's label ids - and the fixture -
    are the same each time it is made."""
    made = iter(range(1, 1 << 30))
    return lambda: uuid.UUID(int=next(made))


if __name__ == "__main__":
    with mock.patch("uuid.uuid4", counted_uuids()):
        main()
