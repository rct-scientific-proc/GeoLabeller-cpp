"""Export > Sub-images as the Python app does it, for the C++ port.

    ../python/.venv/Scripts/python.exe tests/oracle/make_subimage_export_fixtures.py

Writes tests/fixtures/subimage_export/cases.json:

  images  the recipes of the test images (raster_recipes.py) and what each
          holds once written
  texts   what the main window asks and says around the export
  runs    MainWindow._export_subimages over a project: the labels, the size
          asked for, where Cancel was pressed, the message at the end and
          what every sub-image written holds (raster_recipes.describe)

No image is committed (the repository ignores *.tif). Paths are written with
{SRC} for the folder of the test images and {OUT} for the folder the
sub-images go to.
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

from affine import Affine                                   # noqa: E402
from PyQt5.QtWidgets import QApplication                    # noqa: E402

from app import labels as labels_module                     # noqa: E402
from app import main_window as mw                           # noqa: E402
import raster_recipes as rr                                 # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv)

OUT = CPP / "tests" / "fixtures" / "subimage_export"
OUT.mkdir(parents=True, exist_ok=True)
WORK = Path(tempfile.mkdtemp(prefix="geolabeller_subimage_oracle_"))
SRC = WORK / "src"
DST = WORK / "out"
SRC.mkdir()
DST.mkdir()


def tokens(text: str) -> str:
    """``text`` with the two work folders named by their tokens, however
    the folder is written: with "/", with "\\", or as repr() writes it."""
    for folder, token in ((SRC, "{SRC}"), (DST, "{OUT}")):
        text = text.replace(str(folder).replace("\\", "\\\\"), token)
        text = text.replace(str(folder), token)
        text = text.replace(folder.as_posix(), token)
    return text


def utm(pixel_x, pixel_y, east):
    return [pixel_x, 0.0, east, 0.0, -pixel_y, 4650000.0]


def survey(name, pixel_x, pixel_y, east):
    """A 400 x 400 image whose every pixel holds its own place."""
    return {"name": name, "width": 400, "height": 400, "bands": 1,
            "dtype": "uint32", "crs": "EPSG:32618",
            "transform": utm(pixel_x, pixel_y, east),
            "pattern": {"kind": "index"}}


NOISE = {"kind": "noise", "seed": 21, "mod": 170, "offset": 30}
TURNED = list((Affine.translation(431200.0, 4582100.0) * Affine.rotation(30.0)
               * Affine.scale(0.5, -0.5)))[:6]

RECIPES = [
    survey("p030.tif", 0.3, 0.3, 520000.0),
    survey("p100.tif", 1.0, 1.0, 520000.0),
    survey("p100_far.tif", 1.0, 1.0, 790000.0),
    survey("p300.tif", 3.0, 3.0, 520000.0),
    survey("p1000.tif", 10.0, 10.0, 520000.0),
    survey("p3000.tif", 30.0, 30.0, 520000.0),
    survey("wide.tif", 0.25, 1.0, 520000.0),
    {"name": "rgb.tif", "width": 120, "height": 100, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618",
     "transform": utm(0.5, 0.5, 500000.0),
     "options": {"compress": "deflate", "tiled": True, "blockxsize": 64,
                 "blockysize": 64},
     "nodata": 0, "pattern": NOISE},
    {"name": "rgba.tif", "width": 90, "height": 80, "bands": 4,
     "dtype": "uint8", "crs": "EPSG:32618",
     "transform": utm(1.0, 1.0, 500000.0),
     "options": {"photometric": "RGB", "alpha": "YES"}, "pattern": NOISE,
     "patches": [{"bands": [4], "rows": [0, 80], "cols": [0, 90],
                  "value": 255},
                 {"bands": [4], "rows": [0, 80], "cols": [0, 30],
                  "value": 0}]},
    {"name": "u16.tif", "width": 100, "height": 90, "bands": 3,
     "dtype": "uint16", "crs": "EPSG:32633",
     "transform": [2.0, 0.0, 500000.0, 0.0, -2.0, 4649776.0],
     "nodata": 65535,
     "pattern": {"kind": "noise", "seed": 4, "mod": 3000, "offset": 500}},
    # Degrees: a pixel is not as wide on the ground as it is tall.
    {"name": "f32_degrees.tif", "width": 160, "height": 140, "bands": 1,
     "dtype": "float32", "crs": "EPSG:4326",
     "transform": [0.0001, 0.0, -74.02, 0.0, -0.0001, 40.71],
     "options": {"compress": "lzw"}, "nodata": "nan",
     "pattern": {"kind": "noise", "seed": 9, "mod": 4001, "offset": -2000,
                 "scale": [1, 64]},
     "patches": [{"rows": [60, 80], "cols": [70, 90], "value": "nan"}]},
    # Web Mercator far north: a 2 m pixel is about 1 m of ground.
    {"name": "mercator.tif", "width": 150, "height": 150, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:3857",
     "transform": [2.0, 0.0, 1113000.0, 0.0, -2.0, 8400000.0],
     "pattern": NOISE},
    {"name": "turned.tif", "width": 140, "height": 120, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32633", "transform": TURNED,
     "pattern": NOISE},
    {"name": "palette.tif", "width": 80, "height": 70, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618",
     "transform": utm(1.0, 1.0, 500000.0), "nodata": 255,
     "pattern": {"kind": "noise", "seed": 5, "mod": 3, "offset": 0},
     "colormap": [[20, 20, 60, 255], [220, 40, 40, 255],
                  [40, 60, 220, 255]]},
    {"name": "mask.tif", "width": 80, "height": 80, "bands": 3,
     "dtype": "uint8", "crs": "EPSG:32618",
     "transform": utm(1.0, 1.0, 500000.0), "pattern": NOISE,
     "mask": {"internal": True,
              "patches": [{"rows": [0, 40], "cols": [0, 80], "value": 0}]}},
    {"name": "five.tif", "width": 60, "height": 50, "bands": 5,
     "dtype": "int16", "crs": "EPSG:32633",
     "transform": [1.5, 0.0, 431200.0, 0.0, -1.5, 4582100.0],
     "options": {"compress": "lzw", "interleave": "band"},
     "nodata": -32768,
     "pattern": {"kind": "ramp", "kx": 30, "ky": -12, "kb": 211, "kd": 5,
                 "mod": 9000, "offset": -4500},
     "tags": {"SURVEY": "north pass"},
     "descriptions": ["blue", None, "red", "", "edge"]},
    {"name": "small.tif", "width": 20, "height": 15, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618",
     "transform": utm(1.0, 1.0, 500000.0), "pattern": NOISE},
    # Colour said band by band, where a new file would not say it itself.
    {"name": "rgb16.tif", "width": 50, "height": 40, "bands": 3,
     "dtype": "uint16", "crs": "EPSG:32618",
     "transform": utm(1.0, 1.0, 500000.0),
     "options": {"photometric": "RGB"},
     "pattern": {"kind": "noise", "seed": 12, "mod": 4000, "offset": 100}},
    {"name": "greya.tif", "width": 50, "height": 40, "bands": 2,
     "dtype": "uint8", "crs": "EPSG:32618",
     "transform": utm(1.0, 1.0, 500000.0),
     "options": {"alpha": "YES"}, "pattern": NOISE},
    # A coordinate system and no transform: a pixel is a metre at the
    # system's origin.
    {"name": "untransformed.tif", "width": 60, "height": 50, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:32618", "pattern": NOISE},
    {"name": "nocrs.tif", "width": 70, "height": 50, "bands": 3,
     "dtype": "uint8", "transform": utm(1.0, 1.0, 500000.0),
     "pattern": NOISE},
    # Latitudes no place on earth has: the ground size of a pixel cannot
    # be worked out.
    {"name": "beyond.tif", "width": 40, "height": 40, "bands": 1,
     "dtype": "uint8", "crs": "EPSG:4326",
     "transform": [0.001, 0.0, 10.0, 0.0, -0.001, 95.0], "pattern": NOISE},
]


def label(image, x, y, class_name="ship", object_id=None, review="",
          label_id=None):
    return {"image": image, "pixel_x": float(x), "pixel_y": float(y),
            "class_name": class_name, "object_id": object_id,
            "review": review, "id": label_id}


M2 = [label(name, 200.5, 200.5) for name in
      ("p030.tif", "p100.tif", "p100_far.tif", "p300.tif", "p1000.tif",
       "p3000.tif", "wide.tif")]

EDGES = [label("p100.tif", x, y, "edge") for x, y in
         ((399.7, 200.5), (200.5, 399.9), (0.2, 0.2), (399.99, 399.99),
          (0.0, 0.0), (10.5, 11.5), (11.5, 10.5), (3.49, 396.51))]

OUTSIDE = [label("p100.tif", x, y) for x, y in
           ((400.0, 200.0), (200.0, 400.2), (-0.3, 200.0), (200.0, -0.01))]

KINDS = [
    label("rgb.tif", 60.2, 50.7, "fishing boat", "obj-a"),
    label("rgb.tif", 3.0, 97.0, "fishing boat", "obj-a"),
    label("rgba.tif", 28.4, 40.0, "Ünïcode 船"),
    label("u16.tif", 50.0, 45.0, "nested/class"),
    label("f32_degrees.tif", 80.3, 70.6, "degrees"),
    label("mercator.tif", 75.0, 75.0, "north"),
    label("turned.tif", 70.0, 60.0, "turned"),
    label("palette.tif", 40.0, 35.0, "classes"),
    label("mask.tif", 40.0, 40.0, "masked"),
    label("five.tif", 30.0, 25.0, ""),
    label("untransformed.tif", 30.0, 25.0, "origin"),
    label("rgb16.tif", 25.0, 20.0, "deep colour"),
    label("greya.tif", 25.0, 20.0, "grey and alpha"),
]

RUNS = [
    {"name": "sizes", "size": 10.0, "labels": M2},
    {"name": "edges", "size": 10.0, "labels": EDGES},
    {"name": "outside", "size": 10.0,
     "labels": OUTSIDE + [label("p100.tif", 200.5, 200.5)]},
    {"name": "kinds", "size": 20.0, "labels": KINDS},
    {"name": "fractions", "size": 2.5,
     "labels": M2 + [label("f32_degrees.tif", 80.3, 70.6),
                     label("mercator.tif", 75.0, 75.0)]},
    {"name": "smallest", "size": 0.1, "labels": M2[:3]},
    {"name": "largest", "size": 10000.0,
     "labels": [label("p100.tif", 200.5, 200.5),
                label("p3000.tif", 200.5, 200.5),
                label("small.tif", 10.0, 7.0)]},
    {"name": "clipped", "size": 30.0,
     "labels": [label("small.tif", 10.0, 7.0),
                label("small.tif", 0.0, 14.9),
                label("small.tif", 19.9, 0.0)]},
    {"name": "troubles", "size": 10.0,
     "labels": [label("missing.tif", 5.0, 5.0),
                label("p100.tif", 100.0, 100.0, review="rejected"),
                label("junk.tif", 5.0, 5.0),
                label("nocrs.tif", 30.0, 20.0),
                label("beyond.tif", 20.0, 20.0),
                label("p100.tif", 100.0, 100.0, "bad?name"),
                label("p100.tif", 120.0, 100.0, review="accepted"),
                label("p100.tif", 140.0, 100.0, review="recheck",
                      label_id=1234567),
                label("nocrs.tif", 31.0, 20.0, review="rejected"),
                label("missing.tif", 6.0, 5.0),
                label("p100.tif", 400.0, 0.0),
                label("small.tif", 10.0, 7.0)]},
    # Each kind of trouble where the message shows it (it lists the first
    # five).
    {"name": "few_errors", "size": 10.0,
     "labels": [label("missing.tif", 5.0, 5.0),
                label("p100.tif", 200.0, 200.0),
                label("nocrs.tif", 30.0, 20.0),
                label("beyond.tif", 20.0, 20.0),
                label("junk.tif", 5.0, 5.0),
                label("p100.tif", 100.0, 100.0, "bad?name")]},
    {"name": "more_errors", "size": 10.0,
     "labels": [label("beyond.tif", 20.0, 39.0),
                label("p100.tif", 100.0, 100.0, "dot./inner"),
                label("small.tif", 10.0, 7.0, "voilier à quai"),
                label("p100.tif", 100.0, 100.0, "ok",
                      object_id="with/slash"),
                label("p100.tif", -0.0, 399.999, "ok")]},
    {"name": "five_errors", "size": 10.0,
     "labels": [label("missing.tif", float(i), 5.0) for i in range(5)]},
    {"name": "six_errors", "size": 10.0,
     "labels": [label("missing.tif", float(i), 5.0) for i in range(6)]},
    {"name": "only_rejected", "size": 10.0,
     "labels": [label("p100.tif", 100.0, 100.0, review="rejected")] * 2},
    {"name": "cancel_at_once", "size": 10.0, "cancel_at": 0, "labels": M2},
    {"name": "cancel_midway", "size": 10.0, "cancel_at": 3, "labels": M2},
    {"name": "cancel_at_the_last", "size": 10.0, "cancel_at": 6,
     "labels": M2},
    # An image half as tall as the square asked for still gives one; one
    # smaller than half does not.
    {"name": "half", "size": 31.0,
     "labels": [label("small.tif", 10.0, 7.0)]},
    {"name": "past_half", "size": 32.0,
     "labels": [label("small.tif", 10.0, 7.0)]},
    # A cancelled export says "N of M", M the labels not rejected in
    # review (2.11.7).
    {"name": "cancel_with_rejected", "size": 10.0, "cancel_at": 4,
     "labels": M2[:3] + [label("p100.tif", 100.0, 100.0, review="rejected"),
                         label("p100.tif", 120.0, 100.0,
                               review="rejected")] + M2[3:]},
]


class Captured:
    def __init__(self):
        self.shown = []

    def box(self, kind):
        def show(_parent, title, text):
            self.shown.append({"kind": kind, "title": title, "text": text})
        return show


class FakeProgress:
    """The progress window: says Cancel was pressed from the ``cancel_at``-th
    label on."""
    cancel_at = None
    last = None

    def __init__(self, text, cancel, low, high, _parent):
        FakeProgress.last = self
        self.made = [text, cancel, low, high]
        self.values = []
        self.checks = 0

    def setWindowModality(self, *_):
        pass

    def setMinimumDuration(self, *_):
        pass

    def wasCanceled(self):
        self.checks += 1
        return (FakeProgress.cancel_at is not None
                and self.checks > FakeProgress.cancel_at)

    def setValue(self, value):
        self.values.append(value)

    def close(self):
        """A cancelled export closes the window (2.11.7)."""
        self.closed = True


def export(project, size, output_dir):
    """MainWindow._export_subimages on ``project``; what it asked and said."""
    captured = Captured()
    notes = []
    asked = {}
    window = mock.Mock()
    window.project = project
    window._ground_res_per_pixel = mw.MainWindow._ground_res_per_pixel
    window.statusBar.showMessage = lambda text, _ms: notes.append(text)

    def get_double(_parent, title, text, **kwargs):
        asked["size"] = {"title": title, "label": text, **kwargs}
        return size, True

    def get_folder(_parent, title, _start, _options):
        asked["folder_title"] = title
        return output_dir

    with mock.patch.object(mw.QInputDialog, "getDouble", get_double), \
            mock.patch.object(mw.QFileDialog, "getExistingDirectory",
                              get_folder), \
            mock.patch.object(mw, "QProgressDialog", FakeProgress), \
            mock.patch.object(mw.recent, "last_dir", lambda _kind: ""), \
            mock.patch.object(mw.recent, "remember_dir",
                              lambda _kind, _path: None), \
            mock.patch.object(mw.QMessageBox, "information",
                              captured.box("information")), \
            mock.patch.object(mw.QMessageBox, "warning",
                              captured.box("warning")):
        mw.MainWindow._export_subimages(window)
    return captured.shown, notes, asked


def listing(folder: Path) -> list:
    return sorted(p.relative_to(folder).as_posix()
                  for p in folder.rglob("*") if p.is_file())


def run(index, spec):
    folder = DST / f"r{index:02d}"
    folder.mkdir()
    project = labels_module.LabelProject()
    entries = []
    for number, item in enumerate(spec["labels"]):
        path = labels_module.canonical_path(str(SRC / item["image"]))
        if item["id"] is not None:
            project._next_id = item["id"]
        made = project.add_label(
            item["class_name"], item["pixel_x"], item["pixel_y"], None, None,
            Path(item["image"]).stem, "", path)
        made.object_id = item["object_id"] or f"object-{index}-{number}"
        made.review = item["review"]
        entries.append({"image": tokens(path), "id": made.id,
                        "class_name": made.class_name,
                        "pixel_x": made.pixel_x, "pixel_y": made.pixel_y,
                        "object_id": made.object_id, "review": made.review})
    FakeProgress.cancel_at = spec.get("cancel_at")
    shown, notes, asked = export(project, spec["size"], folder.as_posix())
    (box,) = shown
    progress = FakeProgress.last
    files = {name: rr.describe(folder / name) for name in listing(folder)
             if name.endswith(".tif")}
    return {
        "name": spec["name"], "folder": folder.name, "size": spec["size"],
        "cancel_at": spec.get("cancel_at"), "labels": entries,
        "message": tokens(box["text"]), "kind": box["kind"],
        "title": box["title"],
        "note": tokens(notes[0]) if notes else None,
        "progress": progress.values, "progress_made": progress.made,
        "left": listing(folder), "files": files,
    }, asked


def main():
    images = []
    for recipe in RECIPES:
        path = rr.write_image(recipe, SRC)
        images.append({"recipe": recipe, "describe": rr.describe(path)})
    (SRC / "junk.tif").write_text("not a TIFF at all")

    shown, _notes, _asked = export(labels_module.LabelProject(), 10.0, "")
    runs = []
    asked = {}
    for index, spec in enumerate(RUNS):
        entry, asked = run(index, spec)
        runs.append(entry)
    cases = {
        "images": images,
        "texts": {"no_labels": shown[0], "size": asked["size"],
                  "folder_title": asked["folder_title"],
                  "progress": runs[0]["progress_made"]},
        "runs": runs,
    }
    text = json.dumps(cases, indent=1, ensure_ascii=True)
    (OUT / "cases.json").write_text(text, encoding="utf-8", newline="\n")
    written = sum(len(r["files"]) for r in runs)
    print(f"{len(images)} images, {len(runs)} runs, {written} sub-images, "
          f"{len(text) / 1e3:.0f} kB")
    for r in runs:
        print(r["name"], "|", r["message"].replace("\n", " / ")[:900])
    shutil.rmtree(WORK, ignore_errors=True)


main()
