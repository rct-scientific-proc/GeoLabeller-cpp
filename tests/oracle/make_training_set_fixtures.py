"""Find Objects' training set as the Python app writes and reads it
(app/detection/trainingset.py), for the C++ port (raster/training_set.h).

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_training_set_fixtures.py

It writes tests/fixtures/training_set/. The files are committed, so a C++
test run needs no Python; run this again only when the module changes.

  python_written.h5  a training set the Python app wrote (24 m at 16 px):
                     three classes, rows of every kind, two images (one
                     read with two display marks), looks (one row looked at
                     twice), removed rows, splits set again - and then an
                     update cut short: rows of some columns, a look and a
                     source past the committed counts, which opening drops
  seeds/*.h5         files that are not training sets of that size, written
                     by h5py: an HDF5 export (images, no mark), an HDF5 file
                     of other data, and a training set from a newer format
  cases.json         everything below

cases.json holds:

  constants      FORMAT, MARK, the kinds and splits, FEATURES, VIEWS, the
                 chunks and the network the rows name
  default_path   str(default_path(...)) for projects, squares and sizes
  python_file    the file above: describe_file of it as committed (bytes
                 too); after opening a copy, its length, square, classes,
                 table, rows read back (features and images by SHA-256, in
                 the order asked, again and again), looks, split_counts,
                 object_splits, and what h5py says the file holds then
                 (h5_describe as tests/h5_describe.cpp says it, the float16
                 datasets' values by the SHA-256 of their float32 bytes)
  cpp_append     operations the C++ test applies to a copy of that file,
                 and what the Python app's own TrainingSet gave doing the
                 same: each one's result, the table, the reads, the file
  cpp_new        operations on a new file (7.5 m at 8 px), likewise; the
                 ``created`` attribute's value is "<created>" (the time)
  refusals       what opening says of each file it will not open
                 (NotATrainingSet, OtherSize with the size it holds,
                 FileNotFoundError, OSError for a file that is not HDF5,
                 ValueError for a new file without its size; damaged
                 files: classes not ending with hard_negative once, an
                 attribute or dataset missing, a dataset short of its
                 count) and describe_file of each
  append_refusals  rows append refuses before writing anything, in
                 Python's words, and the file unchanged after
  splits         assign_splits from numpy's default_rng(seed): the splits
                 and the generator's next raw 64 bits after them, for rows
                 alone and for linked objects of several views (their
                 views counted together since python 43e98a8)

Snippets, descriptions and looks are made by formulas the C++ test repeats
(make_images, make_features, make_looks). The ``created`` attribute of the
files written here is fixed, so the committed bytes come out the same each
time.

tests/oracle/check_training_set_from_cpp.py goes the other way: the files
the C++ test wrote, read and appended to by the Python app, and MIC's
validator run on them.
"""
import hashlib
import json
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app beside it - beside the main checkout when this runs in a
# helper worktree (.worktrees/<name>).
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import h5py                                                 # noqa: E402
import numpy as np                                          # noqa: E402

from app.detection import features as detection_features   # noqa: E402
from app.detection import trainingset as ts                 # noqa: E402
import make_h5_export_fixtures as h5_oracle                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "training_set"
SEEDS = OUT / "seeds"
CREATED = time.struct_time((2026, 12, 9, 0, 0, 0, 2, 343, 0))
HN = ts.HARD_NEGATIVE
FLOAT16_SETS = ("features", "look_features")


# --- inputs, as the C++ test makes them ------------------------------------------

def make_images(k, seed, pixels):
    """(k, pixels, pixels, 3) uint8."""
    i = np.arange(k, dtype=np.int64).reshape(-1, 1, 1, 1)
    y = np.arange(pixels, dtype=np.int64).reshape(1, -1, 1, 1)
    x = np.arange(pixels, dtype=np.int64).reshape(1, 1, -1, 1)
    c = np.arange(3, dtype=np.int64).reshape(1, 1, 1, -1)
    return ((seed * 31 + i * 7 + y * 3 + x * 5 + c * 11) % 256).astype(
        np.uint8)


def make_features(k, seed):
    """(k, 512) float32: sevenths, most of them no float16."""
    i = np.arange(k, dtype=np.int64).reshape(-1, 1)
    j = np.arange(ts.FEATURES, dtype=np.int64).reshape(1, -1)
    v = (seed * 104729 + i * 7919 + j * 31 + (i * j) % 1009) % 2003 - 1001
    return (v / 7.0).astype(np.float32)


def make_looks(k, seed):
    """(k, VIEWS, 512) float32: thirds."""
    i = np.arange(k, dtype=np.int64).reshape(-1, 1, 1)
    v = np.arange(ts.VIEWS, dtype=np.int64).reshape(1, -1, 1)
    j = np.arange(ts.FEATURES, dtype=np.int64).reshape(1, 1, -1)
    w = ((seed * 104729 + i * 7919 + v * 613 + j * 31 + (i * j + v) % 1009)
         % 2003 - 1001)
    return (w / 3.0).astype(np.float32)


def row(path, x, y, name, kind, split, label_id=-1, object_id=""):
    return [path, x, y, name, kind, split, label_id, object_id]


def run_ops(tset, ops) -> list:
    """Each operation on ``tset``; what each returned (None for none)."""
    results = []
    for op in ops:
        kind = op["op"]
        if kind == "append":
            rows = [ts.NewRow(*r) for r in op["rows"]]
            got = tset.append(rows,
                              make_images(len(rows), op["pixels_seed"],
                                          tset.pixels),
                              make_features(len(rows), op["features_seed"]),
                              op["marks"])
            results.append([got.start, got.stop])
        elif kind == "add_looks":
            tset.add_looks(op["rows"], make_looks(len(op["rows"]), op["seed"]))
            results.append(None)
        elif kind == "set_removed":
            tset.set_removed(op["rows"])
            results.append(None)
        elif kind == "set_splits":
            tset.set_splits(op["rows"], op["values"])
            results.append(None)
        elif kind == "ensure_classes":
            results.append(list(tset.ensure_classes(op["names"])))
        elif kind == "source_index":
            results.append(int(tset.source_index(op["path"], op["mark"])))
        else:
            raise ValueError(kind)
    return results


# --- what is read back --------------------------------------------------------------

def sha(array) -> str:
    array = np.ascontiguousarray(array)
    return hashlib.sha256(
        array.astype(array.dtype.newbyteorder("<")).tobytes()).hexdigest()


def table_json(table) -> dict:
    return {"len": len(table),
            "classes": list(table.classes),
            "labels": [int(v) for v in table.labels],
            "gt": [bool(v) for v in table.gt],
            "split": [int(v) for v in table.split],
            "removed": [bool(v) for v in table.removed],
            "label_ids": [int(v) for v in table.label_ids],
            "kinds": [int(v) for v in table.kinds],
            "sources": [int(v) for v in table.sources],
            "xs": [float(v) for v in table.xs],
            "ys": [float(v) for v in table.ys],
            "object_ids": list(table.object_ids),
            "source_paths": list(table.source_paths),
            "source_marks": list(table.source_marks),
            "looked": [int(v) for v in table.looked],
            "class_names": table.class_names(),
            "active": [bool(v) for v in table.active()]}


def info_json(info, with_bytes=True):
    if info is None:
        return None
    out = dict(info)
    if not with_bytes:
        out.pop("bytes")
    return out


def reads_json(tset, wanted) -> list:
    out = []
    for rows in wanted:
        features = tset.features(rows)
        images = tset.images(rows)
        out.append({"rows": rows,
                    "features_shape": list(features.shape),
                    "features": sha(features.astype(np.float32)),
                    "images_shape": list(images.shape),
                    "images": sha(images)})
    return out


def looks_json(tset, rows) -> dict:
    """{"row": SHA-256 of its look's float32 bytes} for those found."""
    found = tset.looks(rows)
    return {str(r): sha(np.asarray(v, np.float32)) for r, v in found.items()}


def splits_json(table) -> dict:
    return {"split_counts": {k: list(v) for k, v in
                             sorted(ts.split_counts(table).items())},
            "object_splits": dict(sorted(ts.object_splits(table).items()))}


def describe(path, mask_created=False) -> dict:
    """h5_describe, the float16 datasets' values by the SHA-256 of their
    float32 bytes (the C++ test does the same to its description)."""
    out = h5_oracle.h5_describe(path)
    for name in FLOAT16_SETS:
        info = out["datasets"].get(name)
        if info is not None and "values" in info:
            values = info.pop("values")
            info["values_sha256"] = sha(np.asarray(values, np.float32))
    if mask_created and "created" in out["attrs"]:
        out["attrs"]["created"]["value"] = "<created>"
    return out


def state_json(tset, path, reads, looks, mask_created=False) -> dict:
    """What a training set holds once the work is done."""
    table = tset.table()
    return {"len": len(tset), "metres": tset.metres, "pixels": tset.pixels,
            "classes": list(tset.classes), "table": table_json(table),
            "reads": reads_json(tset, reads),
            "looks": {"rows": looks, "found": looks_json(tset, looks)},
            "splits": splits_json(table),
            "file_after_close": None,
            "_path": str(path), "_mask": mask_created}


def finish(state) -> dict:
    """The description of the file once closed (the TrainingSet closed)."""
    path, mask = state.pop("_path"), state.pop("_mask")
    state["file_after_close"] = describe(path, mask_created=mask)
    state["described"] = info_json(ts.describe_file(path), with_bytes=False)
    return state


def fixed_time():
    """TrainingSet's ``created`` attribute, the same every run."""
    return mock.patch.object(ts.time, "gmtime", lambda *a: CREATED)


# --- the file the Python app wrote ------------------------------------------------

A, B, C = "C:/survey/a.tif", "C:/survey/b.tif", "C:/survey/c.tif"

PYTHON_OPS = [
    {"op": "append", "pixels_seed": 1, "features_seed": 2,
     "marks": {A: "m1", B: "mb"},
     "rows": [row(A, 10.5, 20.25, "boat", ts.LABEL, ts.TRAIN, 11, "obj-1"),
              row(A, 100.0, 7.0, "buoy", ts.LABEL, ts.VALIDATE, 12),
              row(A, 300.125, 400.5, HN, ts.BACKGROUND, ts.TEST),
              row(B, 0.0, 0.0, "boat", ts.LABEL, ts.TEST, 13, "obj-1"),
              row(B, 55.5, 66.6, HN, ts.IGNORED, ts.TRAIN),
              row(B, 1234567.875, 0.001, HN, ts.MISTAKE, ts.VALIDATE)]},
    {"op": "add_looks", "rows": [0, 1, 3], "seed": 1},
    # The same image read with other display settings: a new source.
    {"op": "append", "pixels_seed": 3, "features_seed": 4,
     "marks": {A: "m2"},
     "rows": [row(A, 12.0, 13.0, "rock", ts.LABEL, ts.TRAIN, 14, "obj-3"),
              row(A, 14.0, 15.0, HN, ts.BACKGROUND, ts.TRAIN),
              row(A, -3.5, 1e-9, "boat", ts.LABEL, ts.VALIDATE, 15)]},
    {"op": "add_looks", "rows": [6], "seed": 2},
    {"op": "add_looks", "rows": [1], "seed": 3},           # looked at again
    {"op": "set_removed", "rows": [2, 4, 4]},
    {"op": "set_splits", "rows": [5, 0], "values": [2, 1]},
]

# Rows of some columns, a look and a source written past the counts, the
# counts not: an update cut short.
UNCOMMITTED_ROWS = ("images", "labels", "gt", "kinds", "features",
                    "object_ids", "xs")


def cut_short(path):
    with h5py.File(path, "a") as f:
        rows = int(f.attrs["rows"])
        for name in UNCOMMITTED_ROWS:
            d = f[name]
            d.resize(rows + 2, axis=0)
            if name == "object_ids":
                d[rows:] = ["junk-1", "junk-2"]
            elif d.dtype == np.bool_:
                d[rows:] = True
            else:
                d[rows:] = np.full((2,) + d.shape[1:], 7, d.dtype)
        looks = int(f.attrs["looks"])
        for name in ("look_rows", "look_features"):
            d = f[name]
            d.resize(looks + 1, axis=0)
            d[looks:] = np.full((1,) + d.shape[1:], 3, d.dtype)
        sources = int(f.attrs["sources_count"])
        for name, value in (("source_paths", "C:/junk.tif"),
                            ("source_marks", "junk")):
            d = f[name]
            d.resize(sources + 1, axis=0)
            d[sources] = value


PYTHON_READS = [[8, 0, 3, 3, 1, 7], [], [5, 4, 3, 2, 1, 0], [6]]
PYTHON_LOOKS = [1, 2, 6, 0, 9999, 1]

# What the C++ test does to a copy of python_written.h5.
APPEND_OPS = [
    {"op": "append", "pixels_seed": 4, "features_seed": 5,
     "marks": {A: "m2", "D:/\u00efmages/d.tif": "md"},
     "rows": [row(A, 5.0, 6.0, "bou\u00e9e", ts.LABEL, ts.TRAIN, 21, "obj-2"),
              row(C, 7.0, 8.0, HN, ts.BACKGROUND, ts.VALIDATE),
              row(A, 9.0, 10.0, "boat", ts.LABEL, ts.TEST, 22, "obj-1"),
              row("D:/\u00efmages/d.tif", 11.0, 12.0, HN, ts.MISTAKE,
                  ts.TRAIN)]},
    {"op": "ensure_classes",
     "names": ["boat", "", HN, "zebra", "zebra"]},
    {"op": "source_index", "path": B, "mark": "mb"},
    {"op": "add_looks", "rows": [9, 11], "seed": 6},
    {"op": "set_removed", "rows": [0, 10]},
    {"op": "set_splits", "rows": [9, 12, 9], "values": [2, 0, 1]},
    {"op": "append", "pixels_seed": 9, "features_seed": 9, "marks": {},
     "rows": []},
]
APPEND_READS = [[12, 9, 0, 11, 10, 9], [3]]
APPEND_LOOKS = [11, 9, 1, 6, 3]

# What the C++ test writes to a new file of its own.
NEW_METRES, NEW_PIXELS = 7.5, 8
IA, IB, IX = "C:/imgs/a.tif", "C:/imgs/\u00eele.tif", "C:/imgs/x.tif"
NEW_OPS = [
    {"op": "append", "pixels_seed": 7, "features_seed": 8,
     "marks": {IA: "m1", IB: "m2"},
     "rows": [row(IA, 1.5, 2.5, "kelp", ts.LABEL, ts.TRAIN, 1, "k-1"),
              row(IB, 3.0, 4.0, "rock", ts.LABEL, ts.VALIDATE, 2),
              row(IA, 5.0, 6.0, HN, ts.BACKGROUND, ts.TEST),
              row(IB, 7.0, 8.0, "kelp", ts.LABEL, ts.TRAIN, 3, "k-1"),
              row(IX, 9.0, 10.0, HN, ts.IGNORED, ts.VALIDATE)]},
    {"op": "source_index", "path": IA, "mark": "m1"},
    {"op": "source_index", "path": IA, "mark": "m9"},
    {"op": "ensure_classes", "names": ["zebra", HN, "", "kelp"]},
    {"op": "append", "pixels_seed": 10, "features_seed": 11,
     "marks": {IA: "m9"},
     "rows": [row(IA, 11.0, 12.0, "alga", ts.LABEL, ts.TEST, 4, "a-1"),
              row(IA, 13.0, 14.0, HN, ts.MISTAKE, ts.TRAIN),
              row(IA, 15.0, 16.0, HN, ts.BACKGROUND, ts.VALIDATE)]},
    {"op": "add_looks", "rows": [0, 3], "seed": 7},
    {"op": "add_looks", "rows": [3], "seed": 8},
    {"op": "set_removed", "rows": [1, 1, 4]},
    {"op": "set_splits", "rows": [2, 0, 2], "values": [1, 2, 0]},
    {"op": "append", "pixels_seed": 0, "features_seed": 0, "marks": {},
     "rows": []},
]
NEW_READS = [[5, 0, 5, 2, 7], [7, 6]]
NEW_LOOKS = [3, 1, 0]


def python_file(work) -> dict:
    path = OUT / "python_written.h5"
    path.unlink(missing_ok=True)
    with fixed_time(), ts.TrainingSet(path, 24.0, 16) as tset:
        results = run_ops(tset, PYTHON_OPS)
    cut_short(path)
    described = info_json(ts.describe_file(path))
    copy = work / "python_written_open.h5"
    shutil.copyfile(path, copy)
    with ts.TrainingSet(copy, 24.0, 16) as tset:
        state = state_json(tset, copy, PYTHON_READS, PYTHON_LOOKS)
    state = finish(state)
    state.update({"file": path.name, "ops": PYTHON_OPS, "results": results,
                  "described_as_committed": described,
                  "uncommitted": list(UNCOMMITTED_ROWS)})
    return state


def cpp_append(work) -> dict:
    copy = work / "python_written_append.h5"
    shutil.copyfile(OUT / "python_written.h5", copy)
    with ts.TrainingSet(copy, 24.0, 16) as tset:
        results = run_ops(tset, APPEND_OPS)
        state = state_json(tset, copy, APPEND_READS, APPEND_LOOKS)
    state = finish(state)
    state.update({"ops": APPEND_OPS, "results": results})
    return state


def cpp_new(work) -> dict:
    path = work / "new.h5"
    with fixed_time(), ts.TrainingSet(path, NEW_METRES, NEW_PIXELS) as tset:
        results = run_ops(tset, NEW_OPS)
        state = state_json(tset, path, NEW_READS, NEW_LOOKS,
                           mask_created=True)
    state = finish(state)
    state.update({"metres": NEW_METRES, "pixels": NEW_PIXELS,
                  "ops": NEW_OPS, "results": results})
    return state


# --- refusals --------------------------------------------------------------------

def write_seeds():
    if SEEDS.exists():
        shutil.rmtree(SEEDS)
    SEEDS.mkdir(parents=True)
    with h5py.File(SEEDS / "export.h5", "w") as f:
        f.create_dataset("images", data=np.zeros((1, 4, 4, 3), np.uint8))
        f.create_dataset("labels", data=np.zeros(1, np.uint16))
        f.create_dataset("classes", data=np.array([HN], dtype=ts._TEXT))
    with h5py.File(SEEDS / "other.h5", "w") as f:
        f.create_dataset("readings", data=np.arange(5, dtype=np.float32))
    with fixed_time(), ts.TrainingSet(SEEDS / "newer.h5", 24.0, 16) as tset:
        pass
    with h5py.File(SEEDS / "newer.h5", "a") as f:
        f.attrs[ts.MARK] = ts.FORMAT + 1
    # Damaged ones (2026-12-09, found porting): refused, and described as
    # None, by both apps.
    for name, change in DAMAGED:
        with fixed_time(), ts.TrainingSet(SEEDS / name, 24.0, 16):
            pass
        with h5py.File(SEEDS / name, "a") as f:
            change(f)


def _classes(f, names):
    del f["classes"]
    f.create_dataset("classes", data=np.array(names, dtype=ts._TEXT))


DAMAGED = (
    ("no_hn.h5", lambda f: _classes(f, ["boat"])),
    ("hn_first.h5", lambda f: _classes(f, [HN, "boat"])),
    ("two_hn.h5", lambda f: _classes(f, [HN, "boat", HN])),
    ("no_metres.h5", lambda f: f.attrs.__delitem__("metres")),
    ("no_features.h5", lambda f: f.__delitem__("features")),
    ("short.h5", lambda f: f.attrs.__setitem__("rows", 2)),
    ("short_looks.h5", lambda f: f.attrs.__setitem__("looks", 1)),
)


NOT_HDF5 = b"\x00\x01GeoLabeller: not an HDF5 file\x00\xff"


def outcome(path, metres, pixels, create=True) -> dict:
    try:
        with ts.TrainingSet(path, metres, pixels, create=create) as tset:
            return {"opened": True, "len": len(tset), "metres": tset.metres,
                    "pixels": tset.pixels}
    except ts.OtherSize as exc:
        return {"error": "OtherSize", "text": str(exc),
                "metres": exc.metres, "pixels": exc.pixels}
    except ts.NotATrainingSet as exc:
        return {"error": "NotATrainingSet", "text": str(exc)}
    except ValueError as exc:
        return {"error": "ValueError", "text": str(exc)}
    except FileNotFoundError as exc:
        return {"error": "FileNotFoundError", "text": str(exc)}
    except OSError as exc:
        return {"error": "OSError", "text": str(exc)}


def refusals(work) -> dict:
    """Each case opens a fresh copy, so nothing a case does reaches the
    next. Paths below ``work`` are written with {DIR}."""
    folder = str(Path(work))

    def opened(name, source=None, data=None, metres=24.0, pixels=16,
               create=True):
        target = work / "refusals" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        if target.is_dir():
            shutil.rmtree(target)
        elif target.exists():
            target.unlink()
        if source is not None:
            shutil.copyfile(source, target)
        if data is not None:
            target.write_bytes(data)
        result = outcome(target, metres, pixels, create)
        if "text" in result:
            result["text"] = result["text"].replace(folder, "{DIR}")
        return result

    cases = []

    def case(name, file, **kw):
        source = kw.pop("source", None)
        data = kw.pop("data", None)
        out = {"name": name, "file": file, "source": source,
               "data": list(data) if data is not None else None,
               "metres": kw.get("metres", 24.0),
               "pixels": kw.get("pixels", 16),
               "create": kw.get("create", True)}
        src = (OUT / source) if source else None
        out["outcome"] = opened(file, src, data, **kw)
        cases.append(out)

    case("another square", "size.h5", source="python_written.h5", metres=30.0)
    case("another snippet size", "size.h5", source="python_written.h5",
         pixels=32)
    case("a square a hair away", "size.h5", source="python_written.h5",
         metres=24.0000005)
    case("any size", "size.h5", source="python_written.h5", metres=None,
         pixels=99)
    case("an export", "export.h5", source="seeds/export.h5")
    case("other data", "other.h5", source="seeds/other.h5")
    case("a newer format", "newer.h5", source="seeds/newer.h5")
    case("not HDF5", "junk.h5", data=NOT_HDF5)
    case("missing, not made", "sub/absent.h5", create=False)
    case("empty, not made", "empty.h5", data=b"", create=False)
    case("new, without its size", "sizeless.h5", metres=None)
    for name, _change in DAMAGED:
        case(f"damaged: {name}", name, source=f"seeds/{name}")
    # A folder: whatever ``create`` says.
    (work / "refusals" / "folder.h5").mkdir(parents=True, exist_ok=True)
    for create in (True, False):
        out = outcome(work / "refusals" / "folder.h5", 24.0, 16, create)
        cases.append({"name": f"a folder (create {create})",
                      "file": "folder.h5", "folder": True, "metres": 24.0,
                      "pixels": 16, "create": create, "outcome": out})

    described = {}
    for name, path in (("export", SEEDS / "export.h5"),
                       ("other", SEEDS / "other.h5"),
                       ("newer", SEEDS / "newer.h5"),
                       ("folder", work / "refusals" / "folder.h5"),
                       ("missing", work / "refusals" / "nothing.h5")):
        described[name] = info_json(ts.describe_file(path))
    for name, _change in DAMAGED:
        described[f"damaged: {name}"] = info_json(
            ts.describe_file(SEEDS / name))
    junk = work / "refusals" / "junk2.h5"
    junk.write_bytes(NOT_HDF5)
    described["not HDF5"] = info_json(ts.describe_file(junk))
    empty = work / "refusals" / "empty2.h5"
    empty.write_bytes(b"")
    described["empty"] = info_json(ts.describe_file(empty))
    return {"cases": cases, "described": described,
            "not_hdf5_bytes": list(NOT_HDF5)}


# --- splitting ---------------------------------------------------------------------

def split_case(classes, objects, existing, object_splits, shares, seed):
    rng = np.random.default_rng(seed)
    splits = ts.assign_splits(classes, objects, existing, object_splits,
                              shares, rng)
    return {"classes": classes, "objects": objects, "existing": existing,
            "object_splits": object_splits, "shares": list(shares),
            "seed": seed, "splits": [int(s) for s in splits],
            "next_raw": int(rng.bit_generator.random_raw())}


def splits() -> list:
    mixed = (["boat"] * 13 + ["buoy"] * 4 + [HN] * 40 + ["rock"] * 2
             + ["boat"] * 5)
    mixed_objects = [f"o{i % 7}" if i % 3 == 0 and mixed[i] != HN else ""
                     for i in range(len(mixed))]
    three_views = [f"obj{i // 3}" for i in range(60)]
    # Objects whose views are of different classes, some placed already,
    # among unlinked rows.
    crossed = ["boat", "buoy", "boat", "rock", "buoy", "boat", "rock"] * 6
    crossed_objects = [f"x{(i * 5) % 9}" if i % 4 != 3 else ""
                       for i in range(len(crossed))]
    multi_view = [
        split_case(["boat"] * 60, three_views, {}, {}, (0.7, 0.15, 0.15),
                   seed) for seed in (0, 6, 7, 19)]
    return multi_view + [
        split_case(["boat"] * 30 + ["buoy"] * 30,
                   [f"obj{i // 3}" for i in range(30)] + [""] * 30, {}, {},
                   (0.7, 0.15, 0.15), 4),
        split_case(crossed, crossed_objects, {"boat": [2, 1, 0]},
                   {"x2": 1, "x7": 2}, (0.6, 0.2, 0.2), 8),
        split_case(["boat"] * 7 + ["buoy"] * 3, [""] * 10, {}, {},
                   (0.7, 0.15, 0.15), 0),
        split_case(["boat"] * 10, [""] * 10, {"boat": [10, 0, 0]}, {},
                   (0.5, 0.25, 0.25), 0),
        split_case(["boat"] * 60, [f"obj{i // 3}" for i in range(60)], {},
                   {"obj0": 2}, (0.7, 0.15, 0.15), 3),
        split_case(["boat"] * 1000 + ["buoy"] * 20, [""] * 1020, {}, {},
                   (0.7, 0.15, 0.15), 0),
        split_case(mixed, mixed_objects,
                   {"boat": [9, 1, 0], "kelp": [3, 3, 3], HN: [100, 2, 30]},
                   {"o1": 1, "o4": 0}, (3, 1, 1), 42),
        split_case([], [], {"boat": [1, 2, 3]}, {}, (0.7, 0.15, 0.15), 5),
        split_case(["a"], [""], {}, {}, (0.7, 0.15, 0.15), 9),
        split_case(["a"] * 30 + ["b"] * 30, [""] * 60, {}, {}, (1, 1, 1), 11),
        split_case(["a"] * 25, [""] * 25, {"a": [0, 4, 4]}, {},
                   (0.8, 0.1, 0.1), 12),
        split_case(["a"] * 40, [""] * 40, {}, {}, (0.6, 0.2, 0.2), 2 ** 40),
    ]


def default_paths() -> list:
    out = []
    for project, metres, pixels in (
            ("C:/p/survey.geolabel", 24, 100),
            ("C:/p/survey.geolabel", 7.5, 64),
            ("D:\\work\\a.b.geolabel", 0.1, 32),
            ("C:/p/survey.geolabel", 1e-7, 16),
            ("C:/p/survey.geolabel", 123456789.0, 16),
            ("C:/donn\u00e9es/projet \u00e9t\u00e9.geolabel", 12.25, 224),
            ("survey.geolabel", 24, 100)):
        out.append({"project": project, "metres": metres, "pixels": pixels,
                    "path": str(ts.default_path(project, metres, pixels))})
    return out


def constants() -> dict:
    return {"format": ts.FORMAT, "mark": ts.MARK,
            "hard_negative": ts.HARD_NEGATIVE,
            "kinds": {str(k): v for k, v in ts.KIND_NAMES.items()},
            "label": ts.LABEL, "background": ts.BACKGROUND,
            "ignored": ts.IGNORED, "mistake": ts.MISTAKE,
            "splits": list(ts.SPLIT_NAMES), "train": ts.TRAIN,
            "validate": ts.VALIDATE, "test": ts.TEST,
            "features": ts.FEATURES, "views": ts.VIEWS,
            "meta_chunk": ts.META_CHUNK, "feature_chunk": ts.FEATURE_CHUNK,
            "network": detection_features.NETWORK}


def append_refusals(work) -> list:
    """Rows append refuses before writing anything (2026-12-09): each case
    one row of (class, kind, split), and Python's words."""
    out = []
    path = work / "append_refusals.h5"
    for name, kind, split in (("", ts.LABEL, ts.TRAIN),
                              (HN, ts.LABEL, ts.TRAIN),
                              ("seal", ts.BACKGROUND, ts.TRAIN),
                              ("seal", ts.MISTAKE, ts.VALIDATE),
                              ("café 'x'", ts.IGNORED, ts.TEST),
                              (HN, 7, ts.TRAIN),
                              ("seal", ts.LABEL, 3)):
        path.unlink(missing_ok=True)
        with ts.TrainingSet(path, 24.0, 16) as tset:
            row = ts.NewRow("new.tif", 1.0, 2.0, name, kind, split=split)
            images = np.zeros((1, 16, 16, 3), np.uint8)
            features = np.zeros((1, ts.FEATURES), np.float32)
            try:
                tset.append([row], images, features, {})
                text = None
            except ValueError as exc:
                text = str(exc)
            out.append({"class": name, "kind": kind, "split": split,
                        "text": text, "rows": len(tset),
                        "classes": tset.classes,
                        "sources": tset.table().source_paths})
    return out


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="geolabeller_training_set_oracle_"))
    try:
        file_case = python_file(work)
        write_seeds()
        cases = {"constants": constants(),
                 "default_path": default_paths(),
                 "python_file": file_case,
                 "cpp_append": cpp_append(work),
                 "cpp_new": cpp_new(work),
                 "refusals": refusals(work),
                 "append_refusals": append_refusals(work),
                 "splits": splits()}
    finally:
        shutil.rmtree(work, ignore_errors=True)
    (OUT / "cases.json").write_text(json.dumps(cases, indent=1,
                                               ensure_ascii=False),
                                    encoding="utf-8", newline="\n")
    sizes = {p.name: p.stat().st_size for p in sorted(OUT.rglob("*"))
             if p.is_file()}
    print(json.dumps(sizes, indent=1))


if __name__ == "__main__":
    main()
