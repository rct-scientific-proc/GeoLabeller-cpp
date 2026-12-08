"""Export > Optimized GeoTIFFs as the Python app does it, for the C++ port.

    ../python/.venv/Scripts/python.exe tests/oracle/make_optimize_export_fixtures.py

Writes tests/fixtures/optimize_export/cases.json:

  images       the recipes of the test images (raster_recipes.py) and what
               each holds once written - the C++ tests write the same
               images from the same recipes and check them against this
  paths        _sanitize, plan_output_path and plan_output_paths
  overviews    the dialog's reading of its "Pyramid levels" box
  dialog       the dialog's sentences, choices and preview trees
  conversions  optimize_geotiff: a source, the options, and what the copy
               holds (raster_recipes.describe), or how it ended
  workers      OptimizeWorker.process over a list of tasks, and the main
               window's summary of it

No image is committed (the repository ignores *.tif). Paths in sentences are
written with {SRC} for the folder of the test images and {OUT} for the
folder the copies go to.
"""
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import rasterio                                             # noqa: E402
from rasterio.enums import Resampling                       # noqa: E402
from PyQt5.QtWidgets import (QApplication, QCheckBox,       # noqa: E402
                             QComboBox, QDialogButtonBox, QGroupBox, QLabel,
                             QPushButton)

from app import main_window as mw                           # noqa: E402
from app import optimize_export as oe                       # noqa: E402
import raster_recipes as rr                                 # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv)

OUT = CPP / "tests" / "fixtures" / "optimize_export"
OUT.mkdir(parents=True, exist_ok=True)
WORK = Path(tempfile.mkdtemp(prefix="geolabeller_optimize_oracle_"))
SRC = WORK / "src"
DST = WORK / "out"
SRC.mkdir()
DST.mkdir()

UTM = [1.0, 0.0, 500000.0, 0.0, -1.0, 4650000.0]
NOISE = {"kind": "noise", "seed": 7, "mod": 170, "offset": 30}


def tokens(text: str) -> str:
    """``text`` with the two work folders named by their tokens, however
    the folder is written: with "/", with "\\", or as repr() writes it."""
    for folder, token in ((SRC, "{SRC}"), (DST, "{OUT}")):
        text = text.replace(str(folder).replace("\\", "\\\\"), token)
        text = text.replace(str(folder), token)
        text = text.replace(folder.as_posix(), token)
    return text


RECIPES = [
    # The ordinary file: uncompressed strips, as a camera or a script
    # writes it.
    {"name": "plain.tif", "width": 300, "height": 280, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": UTM,
     "pattern": NOISE},
    # The standard aerial delivery: JPEG in YCbCr, tiled.
    {"name": "jpeg.tif", "width": 300, "height": 280, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": UTM,
     "options": {"compress": "jpeg", "photometric": "YCbCr", "tiled": True,
                 "blockxsize": 256, "blockysize": 256},
     "pattern": {"kind": "ramp", "kx": 3, "ky": 2, "kb": 40, "kd": 7,
                 "mod": 200, "offset": 20}},
    {"name": "u16.tif", "width": 260, "height": 200, "bands": 3,
     "dtype": "uint16", "crs": "EPSG:32633",
     "transform": [0.5, 0.0, 500000.0, 0.0, -0.5, 4649776.0],
     "options": {"compress": "deflate", "predictor": 2, "tiled": True,
                 "blockxsize": 128, "blockysize": 128},
     "nodata": 0,
     "pattern": {"kind": "noise", "seed": 11, "mod": 3000, "offset": 500},
     "patches": [{"rows": [0, 200], "cols": [0, 20], "value": 0},
                 {"bands": [1], "rows": [50, 80], "cols": [100, 160],
                  "value": 0}],
     "overviews": {"factors": [2], "resampling": "average"}},
    {"name": "f32.tif", "width": 190, "height": 150, "bands": 1,
     "dtype": "float32", "crs": "EPSG:4326",
     "transform": [0.001, 0.0, -100.0, 0.0, -0.001, 40.0],
     "options": {"compress": "lzw"}, "nodata": "nan",
     "pattern": {"kind": "noise", "seed": 3, "mod": 4001, "offset": -2000,
                 "scale": [1, 64]},
     "patches": [{"rows": [10, 40], "cols": [20, 70], "value": "nan"},
                 {"rows": [60, 61], "cols": [70, 71], "value": "inf"},
                 {"rows": [61, 62], "cols": [71, 72], "value": "-inf"}]},
    {"name": "f64.tif", "width": 96, "height": 80, "bands": 1,
     "dtype": "float64", "crs": "EPSG:3857",
     "transform": [2.0, 0.0, 1113000.0, 0.0, -2.0, 8400000.0],
     "options": {"compress": "zstd"}, "nodata": -9999.0,
     "pattern": {"kind": "ramp", "kx": 1000, "ky": 15, "kb": 0, "kd": 5,
                 "mod": 1000000, "offset": 0, "scale": [1, 8]},
     "patches": [{"rows": [0, 80], "cols": [80, 96], "value": -9999.0}]},
    # A classified raster: its values are classes, never to be blended.
    {"name": "palette.tif", "width": 200, "height": 170, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": UTM,
     "options": {"compress": "deflate"}, "nodata": 255,
     "pattern": {"kind": "noise", "seed": 5, "mod": 7, "offset": 0},
     "patches": [{"rows": [0, 9], "cols": [0, 200], "value": 255}],
     "colormap": [[0, 0, 0, 255], [220, 30, 30, 255], [30, 200, 60, 255],
                  [40, 80, 230, 255], [240, 220, 40, 255],
                  [160, 60, 200, 255], [250, 250, 250, 255]]},
    # An orthomosaic whose collar is said by a mask band inside the file...
    {"name": "mask.tif", "width": 160, "height": 160, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": UTM,
     "options": {"compress": "deflate"}, "pattern": NOISE,
     "patches": [{"rows": [0, 32], "cols": [0, 160], "value": 0}],
     "mask": {"internal": True,
              "patches": [{"rows": [0, 32], "cols": [0, 160], "value": 0}]}},
    # ...and by a .msk beside it.
    {"name": "msk/ortho.tif", "width": 160, "height": 160, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": UTM,
     "pattern": NOISE,
     "patches": [{"rows": [0, 32], "cols": [0, 160], "value": 0}],
     "mask": {"internal": False,
              "patches": [{"rows": [0, 32], "cols": [0, 160], "value": 0}]}},
    {"name": "rgba.tif", "width": 120, "height": 100, "bands": 4,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": UTM,
     "options": {"photometric": "RGB", "alpha": "YES"},
     "pattern": NOISE,
     "patches": [{"bands": [4], "rows": [0, 100], "cols": [0, 120],
                  "value": 255},
                 {"bands": [4], "rows": [80, 100], "cols": [0, 120],
                  "value": 0}]},
    {"name": "tagged.tif", "width": 100, "height": 90, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": UTM,
     "pattern": NOISE,
     "patches": [{"rows": [0, 12], "cols": [0, 100], "value": 0}],
     "late_tags": {"NODATA_VALUES": "0 0 0"}},
    # Everything a band can carry besides its pixels.
    {"name": "five.tif", "width": 110, "height": 80, "bands": 5,
     "dtype": "int16", "crs": "EPSG:32633",
     "transform": [0.4, 0.3, 431200.0, 0.3, -0.4, 4582100.0],
     "options": {"compress": "lzw", "interleave": "band"},
     "nodata": -32768,
     "pattern": {"kind": "ramp", "kx": 30, "ky": -12, "kb": 211, "kd": 5,
                 "mod": 9000, "offset": -4500},
     "tags": {"SURVEY": "north pass", "OPERATOR": "A. \u00d8stby"},
     "band_tags": [{"WAVELENGTH": "450"}, {}, {"WAVELENGTH": "650",
                                                "NOTE": "red"}, {}, {}],
     "descriptions": ["blue", None, "red", "", "edge"],
     "scales": [0.01, 1.0, 0.01, 1.0, 2.5],
     "offsets": [0.0, 0.0, 100.0, 0.0, -3.0],
     "units": ["W/m2", "", "W/m2", "", "dB"]},
    {"name": "tiny.tif", "width": 20, "height": 15, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": UTM,
     "pattern": NOISE},
    {"name": "speck.tif", "width": 10, "height": 10, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618", "transform": UTM,
     "pattern": NOISE},
    {"name": "nogeo.tif", "width": 70, "height": 50, "bands": 3,
     "dtype": "uint8", "pattern": NOISE},
]

RESAMPLING = {"average": Resampling.average, "nearest": Resampling.nearest,
              "gauss": Resampling.gauss, "cubic": Resampling.cubic,
              "mode": Resampling.mode}


def options(compress="DEFLATE", blocksize=512, overviews=None,
            resampling="average", overwrite=False):
    return {"compress": compress, "blocksize": blocksize,
            "overviews": list(oe.DEFAULT_OVERVIEWS if overviews is None
                              else overviews),
            "resampling": resampling, "overwrite": overwrite}


# (source, options): every compression, both block sizes, every resampling,
# and each kind of file through the ones that matter to it.
CONVERSIONS = [
    ("plain.tif", options()),
    ("plain.tif", options("LZW", 256, [2, 4, 8])),
    ("plain.tif", options("ZSTD", 256, [2, 4], "cubic")),
    ("plain.tif", options("NONE", 512, [2], "gauss")),
    ("plain.tif", options("KEEP", 256, [3, 5], "mode")),
    ("plain.tif", options("DEFLATE", 256, [4, 2, 8], "nearest")),
    ("jpeg.tif", options("DEFLATE", 256, [2, 4])),
    ("jpeg.tif", options("KEEP", 256, [2])),
    ("jpeg.tif", options("NONE", 512, [2, 4])),
    ("u16.tif", options("DEFLATE", 256, [2, 4, 8])),
    ("u16.tif", options("KEEP", 512, [2, 4], "nearest")),
    ("u16.tif", options("LZW", 256, [2, 4], "gauss")),
    ("u16.tif", options("ZSTD", 256, [2, 4], "cubic")),
    ("u16.tif", options("NONE", 256, [2, 4], "mode")),
    ("f32.tif", options()),
    ("f32.tif", options("LZW", 256, [2, 4], "cubic")),
    ("f32.tif", options("NONE", 256, [2, 4], "mode")),
    ("f32.tif", options("KEEP", 256, [2, 4], "gauss")),
    ("f64.tif", options("ZSTD", 256, [2, 4])),
    ("f64.tif", options("KEEP", 512, [2])),
    ("palette.tif", options()),
    ("palette.tif", options("KEEP", 256, [2, 4], "cubic")),
    ("mask.tif", options("DEFLATE", 256, [2, 4])),
    ("mask.tif", options("KEEP", 512, [2, 4])),
    ("msk/ortho.tif", options("DEFLATE", 256, [2, 4])),
    ("msk/ortho.tif", options("KEEP", 512, [2, 4])),
    ("rgba.tif", options("DEFLATE", 256, [2, 4])),
    ("tagged.tif", options("DEFLATE", 256, [2, 4])),
    ("five.tif", options("DEFLATE", 256, [2, 4])),
    ("five.tif", options("KEEP", 256, [2], "gauss")),
    ("tiny.tif", options()),
    ("speck.tif", options()),
    ("speck.tif", options("DEFLATE", 256, [2, 4, 8])),
    ("nogeo.tif", options("LZW", 256, [2, 4])),
    ("missing.tif", options()),
    ("junk.tif", options()),
    # What the dialog cannot ask for but the function takes.
    ("plain.tif", options("packbits", 256, [2])),
    ("u16.tif", options("", 256, [2])),
    ("plain.tif", options("deflate", 256, [2])),
    ("tiny.tif", options("DEFLATE", 256, [])),
    ("tiny.tif", options("DEFLATE", 256, [2, 99999999999])),
    ("tiny.tif", options("DEFLATE", 256, [2, 1])),
]


class CancelAt:
    """True from the n-th check on; counts the checks made."""

    def __init__(self, n):
        self.n, self.calls = n, 0

    def __call__(self):
        self.calls += 1
        return self.calls >= self.n


def listing(folder: Path) -> list:
    return sorted(p.relative_to(folder).as_posix()
                  for p in folder.rglob("*") if p.is_file())


def convert(index, source, opts, cancel_at=None, setup=None, dest=None):
    """One optimize_geotiff call into its own folder; the case's entry.
    ``setup`` is what is in the way beforehand: "old_copy" (a file where
    the copy goes), "parent_is_file" (a file where its folder would be) or
    "dest_is_folder" (a folder where the copy goes)."""
    folder = DST / f"c{index:03d}"
    folder.mkdir()
    dst = folder / (dest or Path(source).stem + ".tif")
    if setup == "old_copy":
        shutil.copyfile(SRC / "tiny.tif", dst)
    elif setup == "parent_is_file":
        (folder / Path(dest).parts[0]).write_text("in the way")
    elif setup == "dest_is_folder":
        dst.mkdir()
    check = CancelAt(cancel_at) if cancel_at else None
    entry = {"source": source, "options": opts, "folder": folder.name,
             "dest": dst.relative_to(folder).as_posix(),
             "cancel_at": cancel_at, "setup": setup}
    try:
        entry["result"] = oe.optimize_geotiff(
            SRC / source, dst, overviews=opts["overviews"],
            resampling=RESAMPLING[opts["resampling"]],
            compress=opts["compress"], blocksize=opts["blocksize"],
            overwrite=opts["overwrite"], cancel_check=check)
    except Exception as exc:  # noqa: BLE001 - the worker reports str(exc)
        entry["result"] = "error"
        entry["error"] = tokens(str(exc))
    entry["checks"] = check.calls if check else None
    entry["left"] = listing(folder)
    entry["describe"] = rr.describe(dst) if dst.is_file() else None
    # Classic TIFF or BigTIFF: the file's first four bytes.
    entry["magic"] = list(dst.read_bytes()[:4]) if dst.is_file() else None
    if source == "f32.tif" and opts["resampling"] == "cubic":
        # The one place the two programs' GDAL differ (3.12.2 here, 3.12.4
        # in the C++ build): cubic overviews beside NaN no-data. The
        # overviews' values are kept whole, for the test to say exactly
        # where and by how much.
        name = f"{folder.name}_overviews.bin"
        sizes = []
        with open(OUT / name, "wb") as out:
            for level in range(len(opts["overviews"])):
                with rasterio.open(dst, overview_level=level) as ovr:
                    values = ovr.read(1)
                sizes.append([values.shape[1], values.shape[0]])
                out.write(values.astype("<f4").tobytes())
        entry["overview_values"] = {"file": name, "sizes": sizes}
    return entry


def blocks_of(source) -> int:
    with rasterio.open(SRC / source) as src:
        return sum(1 for _ in src.block_windows(1))


def conversions():
    out = []
    for source, opts in CONVERSIONS:
        out.append(convert(len(out), source, opts))

    # A copy that is already there: left alone, or replaced when asked.
    out.append(convert(len(out), "plain.tif", options(), setup="old_copy"))
    out.append(convert(len(out), "plain.tif", options(overwrite=True),
                       setup="old_copy"))
    # A copy into folders that are not there yet, and what the system
    # says when the copy's folder or the copy itself cannot be made.
    out.append(convert(len(out), "tiny.tif", options("DEFLATE", 256, [2]),
                       dest="a/b \u8239/tiny.tif"))
    out.append(convert(len(out), "tiny.tif", options("DEFLATE", 256, [2]),
                       setup="parent_is_file", dest="blocker/deep/tiny.tif"))
    out.append(convert(len(out), "tiny.tif",
                       options("DEFLATE", 256, [2], overwrite=True),
                       setup="dest_is_folder"))

    # Cancel: before the first block, part-way, after the last block (the
    # overviews are not built), before the commit, and never.
    for source in ("plain.tif", "u16.tif", "mask.tif"):
        blocks = blocks_of(source)
        for at in (1, 2, blocks, blocks + 1, blocks + 2, blocks + 3):
            out.append(convert(len(out), source,
                               options("DEFLATE", 256, [2, 4]),
                               cancel_at=at))
    return out


class Captured:
    """What a mocked message box was asked to show."""

    def __init__(self):
        self.shown = []

    def box(self, kind):
        def show(_parent, title, text):
            self.shown.append({"kind": kind, "title": title, "text": text})
        return show


def summary_of(done, skipped, errors, cancelled):
    """The main window's message and status note for a finished run."""
    captured = Captured()
    notes = []
    worker = mock.Mock()
    worker._cancelled = cancelled
    window = mock.Mock()
    window._optimize_dialog = None
    window._optimize_thread = None
    window._optimize_worker = worker
    window.statusBar.showMessage = lambda text, _ms: notes.append(text)
    with mock.patch.object(mw.QMessageBox, "information",
                           captured.box("information")), \
            mock.patch.object(mw.QMessageBox, "warning",
                              captured.box("warning")):
        mw.MainWindow._on_optimize_finished(window, done, skipped, errors)
    (box,) = captured.shown
    return {"message": tokens(box["text"]), "kind": box["kind"],
            "title": box["title"], "note": notes[0]}


def run_worker(index, sources, opts, cancel_before=None, existing=()):
    """OptimizeWorker.process over ``sources``; ``cancel_before`` is the
    position of the task whose progress report presses Cancel."""
    folder = DST / f"w{index:03d}"
    folder.mkdir()
    tasks = []
    for position, source in enumerate(sources):
        dst = folder / f"{position}_{Path(source).stem}.tif"
        tasks.append((str(SRC / source), str(dst)))
    for position in existing:
        shutil.copyfile(SRC / "tiny.tif", tasks[position][1])
    worker = oe.OptimizeWorker(
        tasks, {"overviews": opts["overviews"],
                "resampling": RESAMPLING[opts["resampling"]],
                "compress": opts["compress"],
                "blocksize": opts["blocksize"],
                "overwrite": opts["overwrite"]})
    progress, finished = [], []

    def on_progress(i, total, name):
        progress.append([i, total, name])
        if cancel_before is not None and i == cancel_before:
            worker.cancel()

    worker.progress.connect(on_progress)
    worker.finished.connect(lambda d, s, e: finished.append((d, s, e)))
    worker.process()
    (done, skipped, errors), = finished
    labels = []
    window = mock.Mock()
    window._optimize_dialog.setLabelText = labels.append
    for i, total, name in progress:
        mw.MainWindow._on_optimize_progress(window, i, total, name)
    entry = {
        "folder": folder.name,
        "tasks": [[tokens(Path(s).as_posix()), tokens(Path(d).as_posix())]
                  for s, d in tasks],
        "options": opts, "cancel_before": cancel_before,
        "existing": list(existing),
        "progress": progress, "labels": labels,
        "done": done, "skipped": skipped,
        "errors": [[tokens(Path(s).as_posix()), tokens(e)]
                   for s, e in errors],
        "cancelled": bool(worker._cancelled),
        "left": listing(folder)}
    entry.update(summary_of(done, skipped, errors, worker._cancelled))
    return entry


def workers():
    quick = options("DEFLATE", 256, [2])
    return [
        run_worker(0, ["tiny.tif", "nogeo.tif", "palette.tif"], quick),
        run_worker(1, ["tiny.tif", "junk.tif", "nogeo.tif", "missing.tif",
                       "tiny.tif"], quick, existing=(2,)),
        run_worker(2, ["tiny.tif", "nogeo.tif", "palette.tif", "tiny.tif"],
                   quick, cancel_before=2),
        run_worker(3, ["tiny.tif", "nogeo.tif"], quick, cancel_before=0),
        run_worker(4, ["junk.tif", "missing.tif", "speck.tif", "junk.tif",
                       "missing.tif", "junk.tif", "tiny.tif", "speck.tif"],
                   options(), existing=(6,)),
        run_worker(5, ["missing.tif"] * 5, quick),
        run_worker(6, ["missing.tif"] * 6, quick),
        run_worker(7, ["tiny.tif"] * 3, quick, existing=(0, 1, 2)),
        run_worker(8, [], quick),
    ]


# -- paths --------------------------------------------------------------------

PARTS = ["tile", " tile ", 'a<b>c:d"e/f\\g|h?i*j', "", "   ", "\t\n", "<>",
         "sub.dir", "..", ".", "\u00a0nbsp\u3000", "\u8239", "a  b",
         "\x1c\x1fy\x85", "CON", "trailing.", " .lead"]

PLANS = [
    ("C:/out", "", "D:/one/tile_03.tif"),
    ("C:/out", "flightA", "D:/one/tile_03.tif"),
    ("C:/out", "folder/sub", "D:/one/tile.TIFF"),
    ("C:/out/", "folder//sub/", "D:\\one\\two\\tile.tif"),
    ("C:\\out\\deep", "/lead/trail/", "D:/a/b.tar.gz"),
    ("out", "g", ".hidden"),
    ("", "g", "D:/a/noext"),
    ("", "", "D:/a/only.tif"),
    ("C:/out", "a:b/c*d", "D:/a/we?rd<name>.tif"),
    ("C:/out", "  spaced  / inner ", "D:/a/ name .tif"),
    ("C:/out", "./x", "D:/a/trailing."),
    ("C:/out", "x/../y", "D:/a/weird..tif"),
    ("C:/out", "g", "D:/a/.tif"),
    ("C:/out/./a//b", "g", "C:rel.tif"),
    ("//server/share/out", "g", "D:/a/b.tif"),
    ("C:/out", "\u00fcber/\u8239", "D:/a/Schiff \u00fcber.tif"),
    ("C:/out", "g", "D:/a/dir/"),
    ("C:/out", "g", "D:/a/<>.tif"),
    ("C:/out", "g", "D:/a/   .tif"),
]

PLAN_SETS = [
    ("C:/out", [("flightA", "D:/one/tile_03.tif"),
                ("flightA", "D:/two/tile_03.png"),
                ("flightA", "D:/three/tile_03.jpg")]),
    ("C:/out", [("flightA", "D:/one/tile.tif"),
                ("flightB", "D:/two/tile.tif")]),
    ("C:/out", [("g", "D:/one/Tile.tif"), ("g", "D:/two/tile.tif")]),
    ("C:/out", [("g", "D:/a/only.tif")]),
    ("C:/out", [("g", "D:/1/t.tif"), ("g", "D:/2/t_2.tif"),
                ("g", "D:/3/t.tif"), ("g", "D:/4/T.TIF"),
                ("G", "D:/5/t.tif"), ("g", "D:/6/t_3.tif")]),
    ("C:/out", [("g", "D:/1/Stra\u00dfe.tif"), ("g", "D:/2/STRASSE.tif"),
                ("g", "D:/3/stra\u1e9ee.tif")]),
    ("C:/out", [("g", "D:/1/\u03a3\u0391\u03a3.tif"),
                ("g", "D:/2/\u03c3\u03b1\u03c2.tif"),
                ("g", "D:/3/\u0130stanbul.tif"),
                ("g", "D:/4/i\u0307stanbul.tif"),
                ("g", "D:/5/\ufb01le.tif"), ("g", "D:/6/FILE.tif"),
                ("g", "D:/7/\u13a0\u13a1.tif"),
                ("g", "D:/8/\uab70\uab71.tif")]),
    ("", [("", "D:/a/x.tif"), ("", "D:/b/x.tif"), ("g", "D:/c/x.tif"),
          ("g/h", "D:/d/x.tif"), ("g", "D:/e/X.tiff")]),
    ("C:/out", [("a/b", "D:/1/x.tif"), ("a", "D:/2/b.tif"),
                ("a/b", "D:/3/x.TIF"), ("a b", "D:/4/x.tif"),
                (" a b ", "D:/5/x.tif")]),
    ("C:/out", []),
]

OVERVIEW_TEXTS = [
    "2, 4, 8, 16, 32", "", "   ", "2", "8 4 2", "2,2,4,4", "1, 0, -4", "1",
    "two, 4", "4;8", "2,\t4\n8", " , 16 ,, 2 ", "+4, 08, 3.5, 1e2",
    "4_0, _4, 4_", "2 , 3 , 5 , 7", "0x10, 16", "\u0663, 4",
    "4\u00a08\u30002", "99999999999, 2", "-2, +2"]

PREVIEWS = [
    [],
    [{"file_path": "D:/a/one.tif", "group_path": "", "name": "one"}],
    [{"file_path": "D:/a/one.tif", "group_path": "survey", "name": "one"},
     {"file_path": "D:/a/two.tif", "group_path": "survey/north",
      "name": "two"},
     {"file_path": "D:/b/one.png", "group_path": "survey", "name": "one"},
     {"file_path": "D:/a/top.tif", "group_path": "", "name": "top"},
     {"file_path": "D:/c/deep.tif", "group_path": "other/a/b",
      "name": "deep"},
     {"file_path": "D:/c/three.tif", "group_path": "survey/north",
      "name": "three"},
     {"file_path": "D:/c/four.tif", "group_path": "other", "name": "four"}],
    [{"file_path": "D:/a/x.tif", "group_path": "a/b/c", "name": "x"},
     {"file_path": "D:/a/y.tif", "group_path": "a", "name": "y"},
     {"file_path": "D:/a/z.tif", "name": "z"},
     {"file_path": "D:/a/w.tif", "group_path": None, "name": "w"}],
]


def tree_rows(item, depth=0):
    rows = [{"depth": depth, "text": item.text(0),
             "tooltip": item.toolTip(0), "folder": item.childCount() > 0
             or not item.toolTip(0)}]
    for i in range(item.childCount()):
        rows += tree_rows(item.child(i), depth + 1)
    return rows


def dialog_facts():
    dialog = oe.OptimizeExportDialog(PREVIEWS[2])
    labels = [w.text() for w in dialog.findChildren(QLabel)]
    combos = dialog.findChildren(QComboBox)
    facts = {
        "title": dialog.windowTitle(),
        "labels": labels,
        "placeholder": dialog.out_edit.placeholderText(),
        "buttons": [b.text() for b in dialog.findChildren(QPushButton)],
        "group": [g.title() for g in dialog.findChildren(QGroupBox)],
        "check": [c.text() for c in dialog.findChildren(QCheckBox)],
        "overview_text": dialog.overview_edit.text(),
        "resampling": [dialog.resampling_combo.itemText(i)
                       for i in range(dialog.resampling_combo.count())],
        "resampling_values": [v.name for v in oe.RESAMPLING_CHOICES.values()],
        "compression": list(oe.COMPRESSION_CHOICES.keys()),
        "compression_values": list(oe.COMPRESSION_CHOICES.values()),
        "blocks": [dialog.block_combo.itemText(i)
                   for i in range(dialog.block_combo.count())],
        "block_default": dialog.block_combo.currentText(),
        "resampling_default": dialog.resampling_combo.currentText(),
        "compression_default": dialog.compress_combo.currentText(),
        "overwrite_default": dialog.overwrite_check.isChecked(),
        "ok_enabled_empty": dialog.buttons.button(
            QDialogButtonBox.Ok).isEnabled(),
        "default_overviews": list(oe.DEFAULT_OVERVIEWS),
    }
    assert len(combos) == 3
    dialog.out_edit.setText("  ")
    facts["ok_enabled_blank"] = dialog.buttons.button(
        QDialogButtonBox.Ok).isEnabled()
    dialog.out_edit.setText(" C:/out ")
    facts["ok_enabled_set"] = dialog.buttons.button(
        QDialogButtonBox.Ok).isEnabled()
    facts["output_dir_of"] = [" C:/out ",
                              dialog.get_options()["output_dir"].as_posix()]
    overviews = []
    for text in OVERVIEW_TEXTS:
        dialog.overview_edit.setText(text)
        overviews.append([text, dialog._parse_overviews()])
    previews = []
    for infos in PREVIEWS:
        d = oe.OptimizeExportDialog(infos)
        rows = []
        for i in range(d.tree.topLevelItemCount()):
            rows += tree_rows(d.tree.topLevelItem(i))
        heading = [w.text() for w in d.findChildren(QLabel)
                   if w.text().startswith("Structure")]
        previews.append({"infos": infos, "rows": rows,
                         "heading": heading[0]})

    # What the main window says around the dialog.
    captured = Captured()
    window = mock.Mock()
    window.canvas.get_layer_infos = lambda: []
    with mock.patch.object(mw.QMessageBox, "information",
                           captured.box("information")):
        mw.MainWindow._export_optimized(window)
    facts["no_layers"] = captured.shown[0]
    return facts, overviews, previews


def main():
    images = []
    for recipe in RECIPES:
        path = rr.write_image(recipe, SRC)
        images.append({"recipe": recipe, "describe": rr.describe(path)})
    (SRC / "junk.tif").write_text("not a TIFF at all")

    facts, overviews, previews = dialog_facts()
    cases = {
        "images": images,
        "paths": {
            "sanitize": [[part, oe._sanitize(part)] for part in PARTS],
            "plan": [{"output_dir": o, "group": g, "file": f,
                      "path": oe.plan_output_path(o, g, f).as_posix()}
                     for o, g, f in PLANS],
            "plans": [{"output_dir": o, "entries": [list(e) for e in entries],
                       "paths": [p.as_posix() for p
                                 in oe.plan_output_paths(o, entries)]}
                      for o, entries in PLAN_SETS]},
        "overviews": overviews,
        "dialog": facts,
        "previews": previews,
        "conversions": conversions(),
        "workers": workers(),
        "summaries": [
            dict(summary_of(d, s, [(f"C:/in/e{i}.tif", f"reason {i}")
                                   for i in range(e)], c),
                 done=d, skipped=s, errors=e, cancelled=c)
            for d, s, e, c in ((0, 0, 0, False), (3, 0, 0, False),
                               (3, 2, 0, False), (1, 0, 1, False),
                               (0, 4, 5, False), (2, 1, 6, False),
                               (0, 0, 9, True), (2, 0, 0, True),
                               (1, 1, 0, True))],
    }
    text = json.dumps(cases, indent=1, ensure_ascii=True)
    (OUT / "cases.json").write_text(text, encoding="utf-8", newline="\n")
    results = {}
    for entry in cases["conversions"]:
        results[entry["result"]] = results.get(entry["result"], 0) + 1
    print(f"{len(images)} images, {len(cases['conversions'])} conversions "
          f"{results}, {len(cases['workers'])} worker runs, "
          f"{len(text) / 1e3:.0f} kB")
    shutil.rmtree(WORK, ignore_errors=True)


main()
