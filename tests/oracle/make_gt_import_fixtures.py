"""Expected results for the C++ Import Ground Truth (core/gt_import.h),
written by the Python app: app/gt_import.py and the menu action around it,
MainWindow._import_ground_truth, run for real on a stand-in window.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_gt_import_fixtures.py

It writes tests/fixtures/gt_import/. The files are committed, so a C++
test run needs no Python; run this again only when app/gt_import.py or the
action changes.

What it writes:
  cases.json    imports made by hand, one a line: the two projects as
                their files hold them, the headers of the files the import
                may read, then the plan, what the preview says, and for
                each choice of Import Options what the undo step was
                given, the result, where each label was put, what settling
                duplicates removed, the status message, and the images and
                lists as the import left them
  pool.json     two larger projects, and generated imports of parts of
                them, each as above
  texts.json    sentences that depend on nothing but their arguments:
                previews of made-up plans, status messages of made-up
                results, the refusals, and files the reader refuses

The derived fields (corners, geodesic sizes and distances) are left out of
every project here: nothing reads them back, and the project fixtures
cover them.
"""
import json
import math
import os
import random
import sys
import tempfile
import types
from contextlib import contextmanager
from pathlib import Path
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
# The main window's module makes its recovery folder under APPDATA when it
# is imported: not the user's own.
os.environ["APPDATA"] = tempfile.mkdtemp()
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

import rasterio                                             # noqa: E402
from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402
from PyQt5.QtWidgets import QApplication, QDialogButtonBox  # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv[:1])

from app import duplicates, gt_import                       # noqa: E402
from app import labels as L                                 # noqa: E402
from app import main_window as mw                           # noqa: E402

OUT = CPP / "tests" / "fixtures" / "gt_import"
OUT.mkdir(parents=True, exist_ok=True)
TMP = Path(tempfile.mkdtemp(prefix="geolabeller-gt-import-"))

# Short fixed identifiers, so a regenerated fixture differs only when the
# answers do.
_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"u{_uuid_count[0]}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids

rng = random.Random(20261207)

UTM = CRS.from_epsg(32618)
OTHER = CRS.from_epsg(32617)
DEGREES = CRS.from_epsg(4326)
# No EPSG code: the record keeps its WKT.
CUSTOM = CRS.from_proj4(
    "+proj=tmerc +lat_0=41 +lon_0=-74 +k=0.9999 +x_0=1000 +y_0=2000 "
    "+ellps=GRS80 +units=m +no_defs")
# A site grid: no path to latitude and longitude.
SITE = CRS.from_wkt('LOCAL_CS["site grid",UNIT["metre",1]]')

DERIVED = ("corners_wgs84", "geodesic_width_m", "geodesic_height_m")


def write(name: str, data: dict):
    """One case a line: a change shows as the lines that changed."""
    lines = ["{"]
    keys = list(data)
    for k, key in enumerate(keys):
        value = data[key]
        comma = "," if k + 1 < len(keys) else ""
        if isinstance(value, list) and value:
            lines.append(f" {json.dumps(key)}: [")
            for i, item in enumerate(value):
                lines.append("  " + json.dumps(item, allow_nan=False,
                                               separators=(",", ":"))
                             + ("," if i + 1 < len(value) else ""))
            lines.append(" ]" + comma)
        else:
            lines.append(f" {json.dumps(key)}: "
                         + json.dumps(value, allow_nan=False,
                                      separators=(",", ":")) + comma)
    lines.append("}")
    (OUT / name).write_text("\n".join(lines) + "\n", encoding="utf-8",
                            newline="\n")


# -- projects --------------------------------------------------------------------

def plain_image(data: dict) -> dict:
    out = {key: value for key, value in data.items() if key not in DERIVED}
    out["labels"] = [{key: value for key, value in label.items()
                      if key != "geodesic_distance"}
                     for label in data["labels"]]
    return out


def plain(project) -> dict:
    """The project as its file holds it, without the derived fields."""
    data = project.to_dict()
    data["images"] = [plain_image(image) for image in data["images"]]
    return data


def loaded(data: dict, name: str):
    """The project the app makes of a file holding ``data``."""
    file = TMP / name
    file.write_text(json.dumps(data), encoding="utf-8")
    return L.LabelProject.load(file)


def image(project, path, w=400, h=300, pixel=1.0, crs=UTM, x0=500000.0,
          y0=4650000.0, pixel_y=None, group=""):
    """An image entry as Add Directory records it. ``pixel`` is its ground
    size in the CRS's units; None, or no CRS, leaves it without
    georeferencing."""
    affine = None
    if crs is not None and pixel is not None:
        affine = Affine(pixel, 0.0, x0, 0.0, -(pixel_y or pixel), y0)
    stem = Path(path.replace("\\", "/")).stem
    return project.add_image(path, stem, group, w, h, affine=affine,
                             crs=crs if affine is not None else None)


def label(project, path, x=10.5, y=20.25, cls="car", **fields):
    entry = project.images[path]
    ground = entry.pixel_to_latlon(x, y)
    if ground is None or not all(map(math.isfinite, ground)):
        ground = (40.0, -75.0)
    made = project.add_label(cls, float(x), float(y), ground[1], ground[0],
                             entry.name, entry.group, entry.path)
    for name, value in fields.items():
        setattr(made, name, value)
    return made


def mask(width, height, name="hull"):
    """A whole-image mask with nothing painted."""
    return {"name": name, "x0": 0, "y0": 0, "width": width, "height": height,
            "rle": str(width * height)}


# -- the files an import may read ----------------------------------------------

def header(width, height, affine=None, crs=None):
    """What a file holds: its size and, with a CRS, its transform."""
    return {"width": width, "height": height, "affine": affine, "crs": crs}


def header_json(raw):
    if raw is None:
        return None
    crs = raw["crs"]
    crs_json = None
    if crs is not None:
        epsg = crs.to_epsg()
        crs_json = {"epsg": epsg} if epsg is not None else {
            "wkt": crs.to_wkt()}
    affine = raw["affine"]
    return {"width": raw["width"], "height": raw["height"],
            "affine": None if affine is None else list(affine[:6]),
            "crs": crs_json}


class OpenFile:
    """The file as rasterio shows it open: no transform is the identity."""

    def __init__(self, raw):
        self.width, self.height = raw["width"], raw["height"]
        self.transform = (raw["affine"] if raw["affine"] is not None
                          else Affine.identity())
        self.crs = raw["crs"]

    def __enter__(self):
        return self

    def __exit__(self, *_exc):
        return False


class Files:
    """Stands in for rasterio.open: the files of a table, and no other."""

    def __init__(self, table):
        self.table = table or {}

    def __call__(self, path, *_args, **_kwargs):
        raw = self.table.get(L.canonical_path(str(path)))
        if raw is None:
            raise rasterio.errors.RasterioIOError(f"{path}: no such file")
        return OpenFile(raw)


# -- one import, through the menu action ----------------------------------------

def match_json(match):
    return [match.gt_path, match.labels, match.status, match.local_path,
            match.note, match.new_labels,
            None if match.gt_size is None else list(match.gt_size),
            None if match.local_size is None else list(match.local_size),
            match.masks_left_out, match.name, match.scale]


def preview_of(plan, source, current):
    """What the preview window says of a plan."""
    dialog = gt_import.ImportGroundTruthDialog(plan, source, current)
    tree = dialog.tree
    rows = []
    for i in range(tree.topLevelItemCount()):
        item = tree.topLevelItem(i)
        assert item.toolTip(3) == item.text(3)
        rows.append([item.text(0), item.text(1), item.text(2), item.text(3),
                     item.toolTip(0)])
    ok = dialog.buttons.button(QDialogButtonBox.Ok)
    out = {"summary": dialog.summary.text(), "rows": rows,
           "can_import": ok.isEnabled(), "button": ok.text(),
           "title": dialog.windowTitle(),
           "columns": [tree.headerItem().text(c) for c in range(4)]}
    dialog.deleteLater()
    return out


def run_import(current_data, gt_data, source="gt.json", headers=None,
               headers_at_apply=None, policy=duplicates.KEEP_OLD,
               distance=10.0, answers=None, next_id=None):
    """MainWindow._import_ground_truth on a project loaded from
    ``current_data``, the user picking a file that holds ``gt_data`` and
    pressing Import. (what the preview showed, what the run did)."""
    project = loaded(current_data, "current.geolabel")
    if next_id is not None:
        project._next_id = next_id
    gt_file = TMP / source
    gt_file.write_text(json.dumps(gt_data), encoding="utf-8")
    duplicates.set_policy(policy)
    duplicates.set_distance_px(distance)
    before = {path: plain_image(entry.to_dict())
              for path, entry in project.images.items()}

    files = Files(headers)
    seen = {"asked": None}
    window = mock.MagicMock()
    window.project = project

    def confirm(plan, source_name):
        seen["source"] = source_name
        seen["plan"] = {
            "matches": [match_json(match) for match in plan.matches],
            "counts": [plan.new_labels, plan.duplicate_labels,
                       plan.left_out_labels, len(plan.rescaled),
                       plan.masks_left_out, plan.image_updates(project)]}
        seen["preview"] = preview_of(plan, source_name, project)
        if headers_at_apply is not None:
            files.table = headers_at_apply
        return True

    @contextmanager
    def recorded(name, labels=(), images=(), lists=(), all_labels=False,
                 coalesce=False):
        assert not labels and not coalesce
        seen["recorded"] = {"name": name, "all_labels": all_labels,
                            "images": list(images), "lists": list(lists)}
        yield

    def review(overlaps, old_name, new_name):
        seen["asked"] = [old_name, new_name,
                         [[o.image_path, o.old.id, o.new.id]
                          for o in overlaps]]
        if answers is False:
            return False
        for i, overlap in enumerate(overlaps):
            overlap.keep = answers[i % len(answers)]
        return True

    def settle(*args, **kwargs):
        removed_old, removed_new, clause = mw.MainWindow._settle_duplicates(
            window, *args, **kwargs)
        seen["removed"] = [list(removed_old), list(removed_new)]
        seen["clause"] = clause
        return removed_old, removed_new, clause

    fitted = {}
    real_fit = gt_import._fit_label

    def fit(placed, gt_image, local):
        ground = None
        if gt_import._georeferenced(local) and gt_import._georeferenced(
                gt_image):
            ground = gt_image.pixel_to_latlon(placed.pixel_x, placed.pixel_y)
            if ground is not None:
                ground = local.latlon_to_pixel(*ground)
        # 2: put by ground position; 1: by fraction of the image.
        fitted[id(placed)] = 2 if ground is not None else 1
        real_fit(placed, gt_image, local)

    def apply(current, plan):
        result = gt_import.apply_import(current, plan)
        seen["result"] = [result.images, result.labels_added,
                          result.duplicates, result.left_out,
                          list(result.classes_added), result.rescaled_images,
                          result.masks_left_out, list(result.label_ids)]
        placed = []
        for label_id in result.label_ids:
            _path, made = current.get_label_by_id(label_id)
            placed.append([label_id, made.pixel_x, made.pixel_y, made.lat,
                           made.lon, made.orientation_px_rad,
                           fitted.get(id(made), 0)])
        seen["placed"] = placed
        return result

    window._confirm_gt_import = confirm
    window._recorded = recorded
    window._review_duplicates = review
    window._settle_duplicates = settle
    with mock.patch.object(mw.QFileDialog, "getOpenFileName",
                           return_value=(str(gt_file), "")), \
            mock.patch.object(mw.QMessageBox, "information") as told, \
            mock.patch.object(mw.QMessageBox, "warning") as warned, \
            mock.patch.object(mw.recent, "last_dir", return_value=""), \
            mock.patch.object(mw.recent, "remember_dir"), \
            mock.patch.object(mw, "apply_import", apply), \
            mock.patch.object(gt_import, "_fit_label", fit), \
            mock.patch.object(rasterio, "open", files):
        mw.MainWindow._import_ground_truth(window)
    assert not told.called and not warned.called, (told.call_args,
                                                   warned.call_args)
    assert seen["source"] == source

    touched = seen["recorded"]["images"]
    for path, entry in project.images.items():
        if path not in touched:
            assert plain_image(entry.to_dict()) == before[path], path
    run = {
        "policy": policy, "distance": distance, "answers": answers,
        "recorded": seen["recorded"], "result": seen["result"],
        "placed": seen["placed"], "removed": seen["removed"],
        "clause": seen["clause"], "asked": seen["asked"],
        "message": window.statusBar.showMessage.call_args[0][0],
        "after": {
            "images": [plain_image(project.images[path].to_dict())
                       for path in dict.fromkeys(touched)],
            "classes": list(project.classes),
            "descriptions": list(project.descriptions),
            "mask_names": list(project.mask_names),
            "next_id": project._next_id}}
    return {"plan": seen["plan"], **seen["preview"]}, run, project


CASES = []
STATIC = {}


def case(name, current, gt, runs=({},), **settings):
    """One line of cases.json. ``current`` and ``gt`` are projects, or the
    data of their files; each of ``runs`` is the Import Options of one
    import."""
    current_data = current if isinstance(current, dict) else plain(current)
    gt_data = gt if isinstance(gt, dict) else plain(gt)
    entry = {"name": name, "current": current_data, "gt": gt_data}
    if "source" in settings:
        entry["source"] = settings["source"]
    if "next_id" in settings:
        entry["next_id"] = settings["next_id"]
    for key in ("headers", "headers_at_apply"):
        if settings.get(key) is not None:
            entry[key] = {path: header_json(raw)
                          for path, raw in settings[key].items()}
    preview, done, last = None, [], None
    for options in runs:
        shown, run, last = run_import(current_data, gt_data,
                                      **settings, **options)
        for key in ("button", "title", "columns"):
            STATIC.setdefault(key, shown[key])
            assert STATIC[key] == shown.pop(key)
        assert preview is None or preview == shown
        preview = shown
        done.append(run)
    entry.update(preview)
    entry["runs"] = done
    CASES.append(entry)
    return last


MASKS = [mask(400, 300)]

# Matched by file name: every rule of the matching, an image each.
here, gt = L.LabelProject(), L.LabelProject()
gt.classes = ["car"]
for path in ("D:/data/survey/a.tif", "D:/data/A_Scene.TIF",
             "D:/data/lin/b.tif", "D:/data/north/r1/c.tif",
             "D:/data/south/r1/c.tif", "D:/one/d.tif", "D:/two/d.tif",
             "D:/data/e.tif", "D:/data/h.tif", "D:/data/\u00c9T\u00c9.TIF"):
    image(here, path)
image(here, "D:/data/f.tif", crs=OTHER)
image(here, "D:/data/g.tif", w=512)
for path in ("C:/Users/alice/survey/a.tif", "C:/alice/a_scene.tif",
             "/home/alice/lin/b.tif", "C:/alice/survey/south/r1/c.tif",
             "C:/alice/d.tif", "C:/alice/one/e.tif", "C:/alice/two/e.tif",
             "C:/alice/f.tif", "C:/alice/g.tif", "C:/alice/zzz.tif",
             "/home/alice/\u00e9t\u00e9.tif"):
    image(gt, path)
    label(gt, path)
image(gt, "C:/alice/h.tif", w=0, h=0, crs=None)
label(gt, "C:/alice/h.tif")
label(gt, "C:/alice/h.tif", x=3.0, y=4.0)
label(gt, "C:/alice/zzz.tif", x=1.0, y=2.0)
case("images are matched by file name, checked, and never guessed", here, gt)

# Merging: what comes along, what is skipped, what only fills a gap.
here, gt = L.LabelProject(), L.LabelProject()
here.classes = ["tree"]
here.descriptions = ["wake"]
here.mask_names = ["hull"]
image(here, "D:/data/a.tif")
image(here, "D:/data/b.tif", x0=500400.0)
image(here, "D:/data/c.tif", x0=500800.0)
label(here, "D:/data/a.tif", cls="tree", x=1, y=1)
here.images["D:/data/a.tif"].location = "Mine"
here.images["D:/data/c.tif"].hard_negative_source = True
gt.classes = ["car", "boat", "unused"]
gt.descriptions = ["wake", "moored"]
gt.mask_names = ["hull", "shadow"]
image(gt, "C:/alice/a.tif")
image(gt, "C:/alice/b.tif", x0=500400.0)
image(gt, "C:/alice/c.tif", x0=500800.0)
image(gt, "C:/alice/gone.tif", x0=501000.0)
first = label(gt, "C:/alice/a.tif", cls="boat", x=123.75, y=45.5,
              description="bow wave", length_m=12.5, width_m=3.0,
              orientation_px_rad=0.5, orientation_deg=80.0, group_id="g7",
              masks=[dict(m) for m in MASKS], confidence=4,
              review="accepted", orientation_derived=True,
              attribution={"created": {"by": "ana", "at": "2026-10-01"}})
second = label(gt, "C:/alice/b.tif", x=30.0, y=12.0)
gt.link_labels(first.id, second.id)
label(gt, "C:/alice/a.tif", cls="car", x=200.0, y=100.0)
label(gt, "C:/alice/a.tif", cls="kayak", x=250.0, y=150.0)
label(gt, "C:/alice/gone.tif")
label(gt, "C:/alice/gone.tif", x=5.0, y=6.0)
twin = label(gt, "C:/alice/a.tif", cls="car", x=300.0, y=200.0)
# The same label already here, under another image.
label(here, "D:/data/b.tif", cls="tree", x=9.0, y=9.0,
      unique_id=twin.unique_id)
gt.images["C:/alice/a.tif"].location = "Theirs"
gt.images["C:/alice/a.tif"].hard_negative_source = True
gt.images["C:/alice/b.tif"].location = "Harbour"
gt.add_waypoint(42.0, -75.0, "Their dock")
gt_data = plain(gt)
# One label twice in the GT: the plan counts both, the import takes one.
again = dict(gt_data["images"][1]["labels"][0])
again["id"] = 99
gt_data["images"][1]["labels"].append(again)
merged = case("labels arrive with all they carry; flags and presets only "
              "fill gaps", here, gt_data)
case("the same ground truth again adds nothing", plain(merged), gt_data)

# A label's own counter and the project's: ids clash with nothing.
here, gt = L.LabelProject(), L.LabelProject()
image(here, "D:/data/a.tif")
for i in range(3):
    label(here, "D:/data/a.tif", x=10.0 * i, y=5.0)
image(gt, "C:/alice/a.tif")
for i in range(2):
    label(gt, "C:/alice/a.tif", x=100.0 + i, y=200.0)
case("a counter left behind does not hand out an id twice", here, gt,
     next_id=1)
case("a counter far ahead is carried on from", here, gt, next_id=50)

# Nothing new, but a location to take: still something to import.
here, gt = L.LabelProject(), L.LabelProject()
image(here, "D:/data/a.tif")
image(gt, "C:/alice/a.tif")
shared = label(gt, "C:/alice/a.tif")
label(here, "D:/data/a.tif", unique_id=shared.unique_id)
gt.images["C:/alice/a.tif"].location = "Harbour"
case("a location tag alone is worth importing", here, gt)

# Presets that repeat themselves are tidied on the way.
here, gt = L.LabelProject(), L.LabelProject()
image(here, "D:/data/a.tif")
image(gt, "C:/alice/a.tif")
label(gt, "C:/alice/a.tif")
here_data = plain(here)
here_data["descriptions"] = ["wake", "wake", "moored"]
here_data["mask_names"] = ["hull", "hull"]
case("presets listed twice here come out once", here_data, gt)

# The same imagery at another resolution: by ground position.
LOW, HIGH = "C:/alice/low/", "D:/full/"
here, gt = L.LabelProject(), L.LabelProject()
gt.classes = ["car", "boat"]
for name in ("a.tif", "b.tif"):
    x0 = 500000.0 if name == "a.tif" else 501000.0
    image(gt, LOW + name, x0=x0)
    image(here, HIGH + name, w=1600, h=1200, pixel=0.25, x0=x0)
one = label(gt, LOW + "a.tif", masks=[dict(m) for m in MASKS],
            orientation_px_rad=0.7, description="spring", group_id="Convoy",
            length_m=12.5, width_m=4.0, confidence=4, review="accepted",
            orientation_deg=45.0, orientation_derived=True, cls="boat",
            attribution={"created": {"by": "ana"}})
two = label(gt, LOW + "b.tif", masks=[dict(m) for m in MASKS] * 2)
gt.link_labels(one.id, two.id)
# A stale place on the ground is not trusted: the pixel decides.
label(gt, LOW + "a.tif", x=399.5, y=0.25, lon=0.0, lat=0.0)
# Half a metre east here; ground this image does not cover; an image a
# pixel of the GT's narrower; and downsampled the other way.
image(gt, LOW + "c.tif")
image(here, HIGH + "c.tif", w=1603, h=1198, pixel=0.25, x0=500000.5)
label(gt, LOW + "c.tif")
image(gt, LOW + "d.tif")
image(here, HIGH + "d.tif", w=1600, h=1200, pixel=0.25, x0=500900.0)
label(gt, LOW + "d.tif")
label(gt, LOW + "d.tif", x=399.0, y=299.0)
image(gt, LOW + "e.tif")
image(here, HIGH + "e.tif", w=1596, h=1200, pixel=0.25)
label(gt, LOW + "e.tif", x=399.9, y=10.0)
label(gt, LOW + "e.tif", x=120.0, y=299.99)
image(gt, LOW + "f.tif", w=1600, h=1200, pixel=0.25)
image(here, HIGH + "f.tif")
label(gt, LOW + "f.tif", x=42.0, y=81.0,
      masks=[mask(1600, 1200), mask(1600, 1200, "shadow")])
# Four times as wide, twice as tall: a drawn heading flattens.
image(gt, LOW + "g.tif")
image(here, HIGH + "g.tif", w=1600, h=600, pixel=0.25, pixel_y=0.5)
for angle in (math.pi / 4, 0.0, math.pi / 2, math.pi, -math.pi / 2, 3.0,
              -3.0, 1e-9, -2.2):
    label(gt, LOW + "g.tif", x=50.0, y=60.0, orientation_px_rad=angle)
# A CRS without an EPSG code; degrees; and a site grid, which has no
# ground to go by.
image(gt, LOW + "m.tif", crs=CUSTOM, x0=1000.0, y0=5000.0)
image(here, HIGH + "m.tif", w=800, h=600, pixel=0.5, crs=CUSTOM, x0=1000.0,
      y0=5000.0)
label(gt, LOW + "m.tif", x=333.25, y=123.5)
image(gt, LOW + "n.tif", crs=DEGREES, pixel=0.001, x0=-75.0, y0=42.0)
image(here, HIGH + "n.tif", w=1600, h=1200, crs=DEGREES, pixel=0.00025,
      x0=-75.0, y0=42.0)
label(gt, LOW + "n.tif", x=200.5, y=150.25)
image(gt, LOW + "l.tif", crs=SITE)
image(here, HIGH + "l.tif", w=1600, h=1200, pixel=0.25, crs=SITE)
label(gt, LOW + "l.tif", x=100.0, y=75.0)
case("labels for imagery at another resolution go by ground position",
     here, gt)

# Another resolution, without georeferencing to go by: by fraction.
here, gt = L.LabelProject(), L.LabelProject()
image(gt, LOW + "h.tif", crs=None)
image(here, HIGH + "h.tif", w=1600, h=1200, crs=None)
label(gt, LOW + "h.tif", masks=[dict(m) for m in MASKS])
image(gt, LOW + "i.tif", crs=None)
image(here, HIGH + "i.tif", w=1600, h=1200, pixel=0.25)
label(gt, LOW + "i.tif")
image(gt, LOW + "j.tif")
image(here, HIGH + "j.tif", w=1600, h=1000, crs=None)
label(gt, LOW + "j.tif", orientation_px_rad=1.0)
label(gt, LOW + "j.tif", x=399.999999, y=299.999999)
image(gt, LOW + "k.tif", crs=None)
image(here, HIGH + "k.tif", w=1600, h=600, crs=None)
for angle in (math.pi / 4, 0.0, math.pi, -3.0, 2.5):
    label(gt, LOW + "k.tif", x=7.0, y=8.0, orientation_px_rad=angle)
# Scales a thousandth apart are the same scale; a little more is not.
image(gt, LOW + "o.tif", w=1000, h=1000, crs=None)
image(here, HIGH + "o.tif", w=2000, h=2002, crs=None)
label(gt, LOW + "o.tif", orientation_px_rad=0.7)
image(gt, LOW + "p.tif", w=1000, h=1000, crs=None)
image(here, HIGH + "p.tif", w=2000, h=2003, crs=None)
label(gt, LOW + "p.tif", orientation_px_rad=0.7)
by_fraction_gt = plain(gt)
# A label without a place on the ground of its own stays without one.
for entry in by_fraction_gt["images"][:2]:
    entry["labels"][0]["lat"] = entry["labels"][0]["lon"] = None
case("without georeferencing on both sides they go by fraction", here,
     by_fraction_gt)

# Which image, when more than one would do.
here, gt = L.LabelProject(), L.LabelProject()
image(gt, LOW + "a.tif")
image(here, "D:/full/low/a.tif", w=1600, h=1200, pixel=0.25)
image(here, "D:/copies/a.tif")
label(gt, LOW + "a.tif")
image(gt, "C:/alice/pass_a/b.tif")
image(here, "D:/full/pass_a/b.tif", w=1600, h=1200, pixel=0.25)
image(here, "D:/full/pass_b/b.tif", w=1600, h=1200, pixel=0.25)
label(gt, "C:/alice/pass_a/b.tif", masks=[dict(m) for m in MASKS])
image(gt, LOW + "c.tif")
image(here, HIGH + "c.tif", w=1600, h=1200, pixel=0.25, crs=OTHER)
label(gt, LOW + "c.tif")
image(gt, "C:/alice/x/d.tif")
image(here, "D:/one/d.tif", w=800, h=600, pixel=0.5)
image(here, "D:/two/d.tif", w=1600, h=1200, pixel=0.25)
label(gt, "C:/alice/x/d.tif")
# Two of the GT's images at two sizes claim the one image here.
image(gt, "C:/alice/one/e.tif")
image(gt, "C:/alice/two/e.tif", w=800, h=600, pixel=0.5)
image(here, "D:/data/e.tif", w=1600, h=1200, pixel=0.25)
label(gt, "C:/alice/one/e.tif")
label(gt, "C:/alice/two/e.tif", masks=[mask(800, 600)])
# Three here of one name: the tail leaves two, and two is a tie.
image(gt, "C:/alice/r1/f.tif")
image(here, "D:/north/r1/f.tif")
image(here, "D:/south/r1/f.tif")
image(here, "D:/south/r2/f.tif")
label(gt, "C:/alice/r1/f.tif")
case("the GT's own files before their mirror, then the folder, then "
     "nothing", here, gt)

# Images here that recorded nothing are checked against their files.
GRID = Affine(1.0, 0.0, 500000.0, 0.0, -1.0, 4650000.0)
FINE = Affine(0.25, 0.0, 500000.0, 0.0, -0.25, 4650000.0)
here, gt = L.LabelProject(), L.LabelProject()
names = "qrstuvwxyz"
for letter in names:
    image(here, f"D:/bare/{letter}.tif", w=0, h=0, crs=None)
    image(gt, f"C:/alice/{letter}.tif")
    label(gt, f"C:/alice/{letter}.tif", x=100.0, y=50.0,
          masks=[dict(m) for m in MASKS])
image(here, "D:/bare/id.tif", w=0, h=0, crs=None)
image(gt, "C:/alice/id.tif")
label(gt, "C:/alice/id.tif")
# The GT recorded nothing either: the name is all there is.
image(here, "D:/bare/none.tif", w=0, h=0, crs=None)
image(gt, "C:/alice/none.tif", w=0, h=0, crs=None)
label(gt, "C:/alice/none.tif")
table = {
    # The GT's file itself.
    "D:/bare/q.tif": header(400, 300, GRID, UTM),
    # The same picture at four times the resolution.
    "D:/bare/r.tif": header(1600, 1200, FINE, UTM),
    # s: not a file that can be read.
    # Another size and another CRS: a different file.
    "D:/bare/t.tif": header(1600, 1200, FINE, OTHER),
    # A crop of the GT's image: 20 columns and 10 rows off the top left.
    "D:/bare/u.tif": header(300, 200, Affine(1.0, 0.0, 500020.0, 0.0, -1.0,
                                             4649990.0), UTM),
    # A site grid at another size: held as a plain picture.
    "D:/bare/v.tif": header(1600, 1200, FINE, SITE),
    # No CRS at all, another size.
    "D:/bare/w.tif": header(800, 600),
    # Read for the plan, gone when the import runs.
    "D:/bare/x.tif": header(1600, 1200, FINE, UTM),
    # The same size, in another CRS: a different file.
    "D:/bare/y.tif": header(400, 300, GRID, OTHER),
    # The same size, no CRS in the file: nothing against it.
    "D:/bare/z.tif": header(400, 300),
    # A CRS and no transform of its own.
    "D:/bare/id.tif": header(800, 600, None, UTM),
}
later = {path: raw for path, raw in table.items() if "x.tif" not in path}
case("an image here with nothing on record is matched on what its file "
     "says", here, gt, headers=table, headers_at_apply=later)

# Labels that land on labels already here: Import Options decides.
here, gt = L.LabelProject(), L.LabelProject()
image(here, "D:/data/a.tif")
image(here, "D:/data/b.tif", w=1600, h=1200, pixel=0.25, x0=500400.0)
image(gt, "C:/alice/a.tif")
image(gt, "C:/alice/b.tif", x0=500400.0)
for i, (x, y) in enumerate(((50.0, 50.0), (120.0, 80.0), (300.0, 200.0))):
    label(here, "D:/data/a.tif", x=x, y=y, cls="tree")
    label(gt, "C:/alice/a.tif", x=x + 3.0 * i, y=y + 4.0 * i)
label(gt, "C:/alice/a.tif", x=350.0, y=20.0)
label(here, "D:/data/b.tif", x=402.0, y=402.0, cls="tree")
label(gt, "C:/alice/b.tif", x=100.0, y=100.0)
case("labels landing on labels already here are settled by Import Options",
     here, gt, source="alice survey.json", runs=(
         {},
         {"policy": duplicates.KEEP_NEW},
         {"policy": duplicates.KEEP_BOTH},
         {"policy": duplicates.KEEP_NEW, "distance": 4.0},
         {"policy": duplicates.KEEP_OLD, "distance": 0.0},
         {"policy": duplicates.ASK,
          "answers": [duplicates.KEEP_NEW, duplicates.KEEP_OLD,
                      duplicates.KEEP_BOTH]},
         {"policy": duplicates.ASK, "answers": False},
         {"policy": duplicates.ASK, "distance": 2000.0,
          "answers": [duplicates.KEEP_OLD]}))

write("cases.json", {"cases": CASES})

# -- generated: parts of two larger projects -------------------------------------

CLASSES = ["car", "boat", "tree", "buoy"]
pool_here, pool_gt = L.LabelProject(), L.LabelProject()
pool_here.classes = ["tree"]
pool_gt.classes = ["boat", "car", "buoy"]
pool_gt.descriptions = ["moored"]
pool_headers = {}
NAMES = [f"s{i}.tif" for i in range(6)]
for n, name in enumerate(NAMES):
    x0 = 500000.0 + 1000.0 * n
    # Here: the GT's own file in two folders, its mirror at four times
    # the resolution, a plain picture, another zone, and one with nothing
    # on record.
    image(pool_here, f"D:/data/north/{name}", x0=x0)
    image(pool_here, f"D:/data/south/{name.upper()}", x0=x0)
    image(pool_here, f"D:/full/north/{name}", w=1600, h=1200, pixel=0.25,
          x0=x0)
    image(pool_here, f"D:/plain/{name}", w=800, h=600, crs=None)
    image(pool_here, f"D:/zone/{name}", crs=OTHER, x0=x0)
    image(pool_here, f"D:/bare/{name}", w=0, h=0, crs=None)
    pool_headers[f"D:/bare/{name}"] = (
        header(400, 300, Affine(1.0, 0.0, x0, 0.0, -1.0, 4650000.0), UTM),
        header(1200, 900, Affine(1 / 3, 0.0, x0, 0.0, -1 / 3, 4650000.0),
               UTM),
        header(640, 480), None)[n % 4]
    # In the GT: the file, a second of the name from another pass, and
    # one that recorded no georeferencing.
    image(pool_gt, f"C:/alice/north/{name}", x0=x0)
    image(pool_gt, f"/home/bo/south/{name}", x0=x0)
    image(pool_gt, f"C:/carol/{name}", crs=None)
pool_headers = {path: raw for path, raw in pool_headers.items()
                if raw is not None}
for entry in list(pool_gt.images.values()):
    for _ in range(rng.randint(1, 4)):
        fields = {}
        if rng.random() < 0.3:
            fields["masks"] = [mask(400, 300)] * rng.randint(1, 2)
        if rng.random() < 0.3:
            fields["orientation_px_rad"] = rng.uniform(-3.1, 3.1)
        if rng.random() < 0.2:
            fields["description"] = rng.choice(["moored", "under way"])
        label(pool_gt, entry.path, x=rng.uniform(0.0, 400.0),
              y=rng.uniform(0.0, 300.0), cls=rng.choice(CLASSES[:3]),
              **fields)
gt_images = {}
for entry in pool_gt.images.values():
    gt_images.setdefault(Path(entry.path).name.lower(), []).append(entry)
for entry in list(pool_here.images.values()):
    if not entry.original_width:
        continue
    sx = entry.original_width / 400.0
    sy = entry.original_height / 300.0
    # Each of the GT's images of this name may be the one that lands here.
    for gt_entry in gt_images[Path(entry.path).name.lower()]:
        model = rng.choice(gt_entry.labels)
        kind = rng.random()
        if kind < 0.2:
            # Already imported once: the same label, here.
            label(pool_here, entry.path, x=model.pixel_x * sx,
                  y=model.pixel_y * sy, cls=model.class_name,
                  unique_id=model.unique_id)
        elif kind < 0.75:
            # Somebody's own label of the same object, a few pixels off.
            label(pool_here, entry.path, cls="tree",
                  x=min(max(model.pixel_x * sx + rng.uniform(-6, 6), 0.0),
                        entry.original_width - 1.0),
                  y=min(max(model.pixel_y * sy + rng.uniform(-6, 6), 0.0),
                        entry.original_height - 1.0))
    if rng.random() < 0.3:
        label(pool_here, entry.path, cls="tree",
              x=rng.uniform(0.0, entry.original_width - 1.0),
              y=rng.uniform(0.0, entry.original_height - 1.0))
for n, name in enumerate(NAMES):
    if n % 2:
        pool_gt.images[f"C:/alice/north/{name}"].location = "Harbour"
    if n % 3 == 0:
        pool_gt.images[f"/home/bo/south/{name}"].hard_negative_source = True
    if n % 3 == 1:
        pool_here.images[f"D:/data/north/{name}"].location = "Mine"

POOL_HERE, POOL_GT = plain(pool_here), plain(pool_gt)


def part(data: dict, picked: list) -> dict:
    return {**data, "images": [data["images"][i] for i in picked]}


generated = []
POLICIES = [duplicates.KEEP_OLD, duplicates.KEEP_NEW, duplicates.KEEP_BOTH,
            duplicates.ASK]
for n in range(40):
    # A few file names, so that the two sides meet: of each, one or two of
    # the GT's images and up to three of those here.
    here_picked, gt_picked = [], []
    for name in rng.sample(range(len(NAMES)), rng.randint(1, 3)):
        gt_picked += rng.sample(range(3 * name, 3 * name + 3),
                                1 if rng.random() < 0.75 else 2)
        here_picked += rng.sample(range(6 * name, 6 * name + 6),
                                  rng.choice([0, 1, 1, 1, 2, 2, 3]))
    if not here_picked:
        here_picked = [rng.randrange(len(POOL_HERE["images"]))]
    here_picked.sort()
    gt_picked.sort()
    if n % 9 == 0:
        rng.shuffle(here_picked)
        rng.shuffle(gt_picked)
    options = {"policy": rng.choice(POLICIES),
               "distance": rng.choice([0.0, 5.0, 10.0, 10.0, 40.0])}
    if options["policy"] == duplicates.ASK:
        options["answers"] = rng.choice([
            False, [duplicates.KEEP_NEW], [duplicates.KEEP_OLD,
                                           duplicates.KEEP_NEW],
            [duplicates.KEEP_BOTH, duplicates.KEEP_NEW,
             duplicates.KEEP_OLD]])
    shown, run, _project = run_import(
        part(POOL_HERE, here_picked), part(POOL_GT, gt_picked),
        headers=pool_headers, **options)
    for key in ("button", "title", "columns"):
        assert STATIC[key] == shown.pop(key)
    generated.append({"name": f"generated {n}",
                      "pick": [here_picked, gt_picked], **shown,
                      "runs": [run]})

write("pool.json", {
    "current": POOL_HERE, "gt": POOL_GT,
    "headers": {path: header_json(raw)
                for path, raw in pool_headers.items()},
    "cases": generated})

# -- sentences ---------------------------------------------------------------------

M = gt_import.ImageMatch


def made_up(matches):
    plan = gt_import.ImportPlan(gt=None, matches=matches)
    source = rng.choice(["gt.json", "alice survey.geolabel", "\u00e9t\u00e9.json"])
    shown = preview_of(plan, source, None)
    return {"source": source,
            "matches": [match_json(match)[:9] for match in matches],
            "summary": shown["summary"], "rows": shown["rows"]}


def found(path, labels, new, here_path="D:/data/a.tif", sizes=None,
          masks=0):
    match = M(gt_key=path, gt_path=path, labels=labels,
              status=gt_import.MATCHED, local_path=here_path, new_labels=new)
    if sizes is not None:
        match.gt_size, match.local_size = sizes
        match.masks_left_out = masks
    return match


def not_found(path, labels, status, note):
    return M(gt_key=path, gt_path=path, labels=labels, status=status,
             note=note)


NOTE = "no image of this name is loaded here"
plans = [
    [],
    [found("C:/alice/a.tif", 1, 1)],
    [found("C:/alice/a.tif", 2, 2)],
    [found("C:/alice/a.tif", 3, 2)],
    [found("C:/alice/a.tif", 3, 1), found("C:\\alice\\b.tif", 2, 0)],
    [found("C:/alice/a.tif", 0, 0)],
    [not_found("/home/alice/a.tif", 1, gt_import.NOT_LOADED, NOTE)],
    [not_found("C:/alice/a.tif", 4, gt_import.MISMATCH,
               "a file of this name is loaded here, but it does not match"),
     not_found("C:/alice/b.tif", 0, gt_import.AMBIGUOUS,
               "2 images loaded here fit equally well")],
    [found("C:/alice/a.tif", 2, 2),
     not_found("C:/alice/b.tif", 1, gt_import.AMBIGUOUS,
               "another image in the GT fits the same file here")],
    [found("C:/alice/a.tif", 2, 2, sizes=((400, 300), (1600, 1200)))],
    [found("C:/alice/a.tif", 2, 1, sizes=((400, 300), (1600, 1200)),
           masks=1)],
    [found("C:/alice/a.tif", 5, 5, sizes=((400, 300), (1603, 1198)),
           masks=3),
     found("C:/alice/b.tif", 1, 1, "D:/data/b.tif",
           sizes=((1600, 1200), (400, 300))),
     not_found("C:/alice/c.tif", 2, gt_import.NOT_LOADED, NOTE)],
]
for sizes in (((3, 3), (1, 7)), ((3, 3), (100000, 5)), ((7, 1), (3, 1)),
              ((1000, 10), (1001, 10)), ((0, 5), (9, 9)),
              ((1, 1), (123456, 1)), ((2, 2), (25, 2)),
              ((1234567, 1), (1, 1)), ((8, 8), (9999, 8)),
              ((3, 1), (2, 1)), ((1000, 1), (999500, 1))):
    plans.append([found("C:/alice/a.tif", 1, 1, sizes=sizes)])

messages = []
R = gt_import.ImportResult
CLAUSES = ["", "; 1 duplicate dropped, keeping the labels already here",
           "; 2 labels already here replaced by the new; 1 possible "
           "duplicate kept"]
window = mock.MagicMock()
window.project.images = {"a": 1}
window._confirm_gt_import = lambda *_a: True


@contextmanager
def no_step(*_a, **_k):
    yield


window._recorded = no_step
gt_file = TMP / "made up.json"
gt_file.write_text(json.dumps(by_fraction_gt), encoding="utf-8")
grid = [(added, images, already, left_out, rescaled, masks, clause)
        for added in (0, 1, 2) for images in (0, 1, 3)
        for already in (0, 4) for left_out in (0, 5) for rescaled in (0, 1)
        for masks in (0, 1, 2) for clause in CLAUSES]
for added, images, already, left_out, rescaled, masks, clause in (
        rng.sample(grid, 60)):
    result = R(images=images, labels_added=added, duplicates=already,
               left_out=left_out, rescaled_images=rescaled,
               masks_left_out=masks)
    window._settle_duplicates = lambda *_a, _c=clause, **_k: ([], [], _c)
    with mock.patch.object(mw.QFileDialog, "getOpenFileName",
                           return_value=(str(gt_file), "")), \
            mock.patch.object(mw.recent, "last_dir", return_value=""), \
            mock.patch.object(mw.recent, "remember_dir"), \
            mock.patch.object(mw, "plan_import"), \
            mock.patch.object(mw, "apply_import", return_value=result):
        mw.MainWindow._import_ground_truth(window)
    messages.append([added, images, already, left_out, rescaled, masks,
                     clause, "made up.json",
                     window.statusBar.showMessage.call_args[0][0]])

# What the action says instead of importing.
empty = mock.MagicMock()
empty.project = L.LabelProject()
with mock.patch.object(mw.QMessageBox, "information") as told, \
        mock.patch.object(mw.QFileDialog, "getOpenFileName") as picked:
    mw.MainWindow._import_ground_truth(empty)
assert not picked.called
no_images = list(told.call_args[0][1:3])


def refusal(name, text):
    """(the box's title and text, how it was shown) for a picked file
    holding ``text``."""
    file = TMP / name
    file.write_text(text, encoding="utf-8")
    window = mock.MagicMock()
    window.project.images = {"a": 1}
    with mock.patch.object(mw.QFileDialog, "getOpenFileName",
                           return_value=(str(file), "")) as picked, \
            mock.patch.object(mw.QMessageBox, "information") as told, \
            mock.patch.object(mw.QMessageBox, "warning") as warned, \
            mock.patch.object(mw.recent, "last_dir", return_value=""), \
            mock.patch.object(mw.recent, "remember_dir"), \
            mock.patch.object(mw, "debug"):
        mw.MainWindow._import_ground_truth(window)
    STATIC.setdefault("file_filter", picked.call_args[0][3])
    STATIC.setdefault("file_caption", picked.call_args[0][1])
    assert told.called != warned.called
    shown = told if told.called else warned
    return list(shown.call_args[0][1:3]), told.called


no_labels_data = plain(pool_here)
no_labels_data["images"] = [{**entry, "labels": []}
                            for entry in no_labels_data["images"][:2]]
no_labels, told_plainly = refusal("nothing yet.json",
                                  json.dumps(no_labels_data))
assert told_plainly

refused = []
bad_label = plain(here)
bad_label["images"] = bad_label["images"][:1]
bad_label["images"][0]["labels"][0]["pixel_x"] = "left"
for name, data in (
        ("a list.json", [1, 2, 3]),
        ("bad label.geolabel", bad_label),
        ("no classes.json", {"version": "5.3", "classes": 7, "images": []}),
        ("bad image.json", {"version": "5.3", "classes": [],
                            "images": [{"path": 5, "name": "a"}]})):
    box, told_plainly = refusal(name, json.dumps(data))
    assert not told_plainly
    assert box[1].startswith(f"Could not read {name} as a ground truth or "
                             "project file.\n\n")
    refused.append({"name": name, "file": data, "title": box[0],
                    "text": box[1]})
# Not JSON at all: the reader's own words differ between the two
# programs, so only how the sentence is put together is compared.
box, told_plainly = refusal("junk.json", "{ not json")
assert not told_plainly
why = box[1].split("\n\n", 1)[1]
unreadable = [["junk.json", why, box[1]]]

write("texts.json", {
    "title": STATIC["title"], "button": STATIC["button"],
    "columns": STATIC["columns"], "file_filter": STATIC["file_filter"],
    "file_caption": STATIC["file_caption"],
    "statuses": [gt_import.MATCHED, gt_import.NOT_LOADED,
                 gt_import.MISMATCH, gt_import.AMBIGUOUS],
    "rescaled": gt_import.RESCALED,
    "no_images": no_images, "no_labels": ["nothing yet.json"] + no_labels,
    "unreadable": unreadable,
    "refused": refused,
    "plans": [made_up(matches) for matches in plans],
    "messages": messages,
})

print(f"wrote {len(CASES)} cases by hand, {len(generated)} generated, "
      f"{len(plans)} previews, {len(messages)} messages to {OUT}")
for file in sorted(OUT.iterdir()):
    print(f"  {file.name}: {file.stat().st_size} bytes")
