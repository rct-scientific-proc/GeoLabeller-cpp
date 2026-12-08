"""Expected results for the C++ ground truth export (core/gt_export.h),
written by the Python app's two menu actions, MainWindow.
_export_ground_truth and _export_ground_truth_labeled_only, run for real
on a stand-in window.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_gt_export_fixtures.py

It writes tests/fixtures/gt_export/. The files are committed, so a C++
test run needs no Python; run this again only when the actions or the
project file format change.

What it writes:
  <name>.geolabel         a project, as the window has it open
  <name>.all.json         Export > Ground Truth of it, byte for byte
  <name>.labelled.json    Export > Ground Truth (Labeled Only) of it
  texts.json              for each export the file chosen, the file
                          written and the status line; and the captions,
                          the refusals and the error box

The projects:
  survey      georeferenced images with and without labels, every field
              a label can carry, a label without a ground position
  plain       no georeferencing anywhere: nothing in its exports comes
              from PROJ, so the C++ must write the very same bytes
  labelled    every image labelled: the two exports hold the same images
  unlabelled  images and no label: nothing to export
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
# The main window's module makes its recovery folder under APPDATA when it
# is imported: not the user's own.
os.environ["APPDATA"] = tempfile.mkdtemp()
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402
from PyQt5.QtWidgets import QApplication                    # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv[:1])

from app import labels as L                                 # noqa: E402
from app import main_window as mw                           # noqa: E402
from app.display_settings import DisplaySettings            # noqa: E402

OUT = CPP / "tests" / "fixtures" / "gt_export"
OUT.mkdir(parents=True, exist_ok=True)
# The exports are written under a relative path, so that the status line,
# which names the file as chosen, names no folder of this machine.
WORK = Path(tempfile.mkdtemp(prefix="geolabeller-gt-export-"))
os.chdir(WORK)

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids

UTM = CRS.from_epsg(32618)
# No EPSG code: the record keeps its WKT.
CUSTOM = CRS.from_proj4(
    "+proj=tmerc +lat_0=41 +lon_0=-74 +k=0.9999 +x_0=1000 +y_0=2000 "
    "+ellps=GRS80 +units=m +no_defs")


def image(project, path, w=400, h=300, pixel=1.0, crs=UTM, x0=500000.0,
          y0=4650000.0, group="survey"):
    affine = None
    if crs is not None:
        affine = Affine(pixel, 0.0, x0, 0.0, -pixel, y0)
    return project.add_image(path, Path(path).stem, group, w, h,
                             affine=affine, crs=crs)


def label(project, path, x, y, cls="vessel", **fields):
    entry = project.images[path]
    ground = entry.pixel_to_latlon(x, y) or (40.25, -75.5)
    made = project.add_label(cls, float(x), float(y), ground[1], ground[0],
                             entry.name, entry.group, entry.path)
    for name, value in fields.items():
        setattr(made, name, value)
    return made


def stored(name: str, project, edit=None):
    """Write the project as a fixture and hand back the project the app
    makes of that file."""
    data = project.to_dict()
    if edit is not None:
        edit(data)
    file = OUT / f"{name}.geolabel"
    file.write_text(json.dumps(data, indent=1), encoding="utf-8",
                    newline="\n")
    return L.LabelProject.load(file)


# -- the projects ------------------------------------------------------------------

survey = L.LabelProject()
survey.classes = ["vessel", "buoy", "\u00e9pave"]
survey.descriptions = ["moored", "under way"]
survey.mask_names = ["hull", "wake"]
image(survey, "D:/survey/north/a.tif")
image(survey, "D:/survey/north/empty.tif", x0=500400.0)
image(survey, "D:/survey/south/b.tif", w=1600, h=1200, pixel=0.25,
      x0=501000.0, group="survey/south")
image(survey, "D:/survey/custom/c.tif", crs=CUSTOM, x0=1000.0, y0=5000.0,
      group="")
image(survey, "D:/survey/plain/d.png", crs=None, group="plain")
image(survey, "D:/survey/plain/also empty.png", crs=None, group="plain")
first = label(survey, "D:/survey/north/a.tif", 123.75, 45.5,
              description="bow wave \u2192 north", length_m=12.5,
              width_m=3.0, orientation_px_rad=0.5, orientation_deg=80.0,
              group_id="Convoy", confidence=4, review="accepted",
              masks=[{"name": "hull", "x0": 0, "y0": 0, "width": 400,
                      "height": 300, "rle": "12000,5,395,5,107595"}],
              attribution={"created": {"by": "ana", "at": "2026-11-30"}})
second = label(survey, "D:/survey/south/b.tif", 800.125, 600.5, cls="buoy",
               orientation_px_rad=-2.5, orientation_derived=True)
survey.link_labels(first.id, second.id)
label(survey, "D:/survey/north/a.tif", 0.0, 0.0, cls="\u00e9pave")
label(survey, "D:/survey/north/a.tif", 399.999, 299.999, review="rejected")
label(survey, "D:/survey/south/b.tif", 1.0 / 3.0, 2.0 / 3.0)
label(survey, "D:/survey/custom/c.tif", 200.5, 150.25)
label(survey, "D:/survey/plain/d.png", 7.7, 8.8, confidence=1)
label(survey, "D:/survey/plain/d.png", 100.0, 200.0, cls="buoy")
survey.images["D:/survey/north/a.tif"].location = "New York Area"
survey.images["D:/survey/south/b.tif"].hard_negative_source = True
survey.add_waypoint(40.7, -74.0, "Harbour mouth")
survey.add_waypoint(40.71, -74.01, "")
survey.display_settings = {"survey/south": DisplaySettings(bands=(3, 2, 1))}


def no_ground(data):
    """Labels whose file gave them no place on the ground: one where the
    image can say where its pixel is, and one where it cannot."""
    for entry in data["images"]:
        if entry["name"] in ("b", "d"):
            entry["labels"][-1]["lat"] = entry["labels"][-1]["lon"] = None


plain = L.LabelProject()
plain.classes = ["vessel", "buoy"]
plain.descriptions = ["moored"]
image(plain, "C:/pictures/one.png", w=640, h=480, crs=None, group="")
image(plain, "C:/pictures/two.jpg", w=333, h=777, crs=None, group="pics")
image(plain, "C:/pictures/none.png", w=10, h=10, crs=None, group="pics")
label(plain, "C:/pictures/one.png", 100.1, 200.2, description="moored",
      length_m=0.1, width_m=1e-7, confidence=5)
label(plain, "C:/pictures/one.png", 639.9, 0.3, cls="buoy",
      orientation_px_rad=3.141592653589793, orientation_deg=1e-5)
label(plain, "C:/pictures/two.jpg", 1.0 / 3.0, 776.0 + 2.0 / 3.0)
label(plain, "C:/pictures/two.jpg", 123456.789e-3, 0.1 + 0.2)
plain.add_waypoint(1e-7, 123456789.125, "far")
plain.add_waypoint(-33.3, 151.2, "")

labelled = L.LabelProject()
labelled.classes = ["vessel"]
image(labelled, "D:/survey/one.tif")
image(labelled, "D:/survey/two.tif", crs=None)
label(labelled, "D:/survey/one.tif", 10.0, 20.0)
label(labelled, "D:/survey/two.tif", 30.0, 40.0)

unlabelled = L.LabelProject()
unlabelled.classes = ["vessel"]
image(unlabelled, "D:/survey/one.tif")
image(unlabelled, "D:/survey/two.tif", crs=None)

PROJECTS = {
    "survey": stored("survey", survey, no_ground),
    "plain": stored("plain", plain),
    "labelled": stored("labelled", labelled),
    "unlabelled": stored("unlabelled", unlabelled),
}

# -- the two actions ---------------------------------------------------------------

ACTIONS = {False: mw.MainWindow._export_ground_truth,
           True: mw.MainWindow._export_ground_truth_labeled_only}
STATIC = {"captions": {}, "filters": set()}


def export(project, labelled_only: bool, chosen: str):
    """Run the action, the user choosing ``chosen`` to save under. What
    was said, and how."""
    window = mock.MagicMock()
    window.project = project
    with mock.patch.object(mw.QFileDialog, "getSaveFileName",
                           return_value=(chosen, "")) as asked, \
            mock.patch.object(mw.QMessageBox, "information") as told, \
            mock.patch.object(mw.QMessageBox, "critical") as failed, \
            mock.patch.object(mw.recent, "last_dir", return_value=""), \
            mock.patch.object(mw.recent, "remember_dir"):
        ACTIONS[labelled_only](window)
    if asked.called:
        STATIC["captions"][labelled_only] = asked.call_args[0][1]
        STATIC["filters"].add(asked.call_args[0][3])
    if told.called:
        assert not window.statusBar.showMessage.called
        return {"told": list(told.call_args[0][1:3]),
                "asked_for_a_file": asked.called}
    if failed.called:
        return {"failed": list(failed.call_args[0][1:3])}
    return {"status": window.statusBar.showMessage.call_args[0][0]}


cases = []
(WORK / "exports").mkdir()
for name, chosen in (("survey", "exports/survey gt"),
                     ("plain", "exports/plain.json"),
                     ("labelled", "exports/labelled.JSON")):
    for labelled_only in (False, True):
        project = PROJECTS[name]
        before = project.to_dict()
        said = export(project, labelled_only, chosen)
        assert project.to_dict() == before
        written = sorted(file.name for file in (WORK / "exports").iterdir())
        assert len(written) == 1, written
        kept = f"{name}.{'labelled' if labelled_only else 'all'}.json"
        shutil.move(WORK / "exports" / written[0], OUT / kept)
        with open(OUT / kept, encoding="utf-8") as file:
            data = json.load(file)
        cases.append({
            "project": name, "labelled_only": labelled_only,
            "chosen": chosen, "file": "exports/" + written[0],
            "expected": kept, "status": said["status"],
            "labels": sum(len(entry["labels"]) for entry in data["images"]),
            "images": len(data["images"])})

refusals = []
for labelled_only in (False, True):
    said = export(PROJECTS["unlabelled"], labelled_only, "exports/never")
    assert not said["asked_for_a_file"]
    refusals.append({"project": "unlabelled", "labelled_only": labelled_only,
                     "title": said["told"][0], "text": said["told"][1]})
assert not list((WORK / "exports").iterdir())

# A folder that is not there: the write fails, and the box says why. The
# reason itself is each program's own.
failures = []
for labelled_only in (False, True):
    said = export(PROJECTS["plain"], labelled_only, "nowhere/out.json")
    title, text = said["failed"]
    start = "Failed to export ground truth: "
    assert text.startswith(start)
    failures.append({"labelled_only": labelled_only, "title": title,
                     "why": text[len(start):], "text": text})

(OUT / "texts.json").write_text(json.dumps({
    "captions": [STATIC["captions"][False], STATIC["captions"][True]],
    "filters": sorted(STATIC["filters"]),
    "cases": cases, "refusals": refusals, "failures": failures,
}, indent=1) + "\n", encoding="utf-8", newline="\n")

print(f"wrote {len(cases)} exports to {OUT}")
for file in sorted(OUT.iterdir()):
    print(f"  {file.name}: {file.stat().st_size} bytes")
