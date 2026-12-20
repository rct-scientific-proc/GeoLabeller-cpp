"""Expected results for the C++ Combine Projects (core/combine.h), written
by the Python app: labels.combine_projects and the menu action around it,
MainWindow._combine_projects, run for real on a stand-in window.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_combine_fixtures.py

It writes tests/fixtures/combine/. The files are committed, so a C++
test run needs no Python; run this again only when combine_projects or the
action changes.

What it writes:
  cases.json    pairs of projects made by hand, one a line: the two as
                their files hold them, what combine_projects makes of
                them, and for each choice of Import Options what the
                action removed as duplicates, the labels left on each
                image, and what it said; for the first choice also the
                file it saved
  pool.json     two larger projects, and generated combinations of parts
                of them, each as above
  texts.json    the captions, the name the output is saved under, and
                what is said of a file that cannot be combined

The derived fields (corners, geodesic sizes and distances) are left out of
every project here: nothing reads them back, and the project fixtures
cover them.
"""
import json
import os
import random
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

from app import duplicates                                  # noqa: E402
from app import labels as L                                 # noqa: E402
from app import main_window as mw                           # noqa: E402
from app.display_settings import DisplaySettings            # noqa: E402

OUT = CPP / "tests" / "fixtures" / "combine"
OUT.mkdir(parents=True, exist_ok=True)
TMP = Path(tempfile.mkdtemp(prefix="geolabeller-combine-"))

# Short fixed identifiers, so a regenerated fixture differs only when the
# answers do.
_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"u{_uuid_count[0]}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids

rng = random.Random(20261209)

UTM = CRS.from_epsg(32618)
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


def plain_data(data: dict) -> dict:
    """Project data without the derived fields."""
    out = dict(data)
    out["images"] = [
        {**{key: value for key, value in entry.items()
            if key not in DERIVED},
         "labels": [{key: value for key, value in label.items()
                     if key != "geodesic_distance"}
                    for label in entry["labels"]]}
        for entry in data["images"]]
    return out


def plain(project) -> dict:
    return plain_data(project.to_dict())


def image(project, path, w=512, h=512, pixel=1.0, crs=UTM, x0=500000.0,
          y0=4650000.0, group="survey"):
    affine = None
    if crs is not None:
        affine = Affine(pixel, 0.0, x0, 0.0, -pixel, y0)
    return project.add_image(path, Path(path).stem, group, w, h,
                             affine=affine, crs=crs)


def label(project, path, x, y, cls="vehicle", lon=-75.0, lat=40.0,
          **fields):
    entry = project.images[path]
    made = project.add_label(cls, float(x), float(y), lon, lat, entry.name,
                             entry.group, entry.path)
    for name, value in fields.items():
        setattr(made, name, value)
    return made


def labels_by_image(project) -> list:
    return [[path, [made.id for made in entry.labels]]
            for path, entry in project.images.items()]


# -- one combination, through the menu action -----------------------------------

def run_combine(first_data, second_data, first_name="first.geolabel",
                second_name="second.geolabel", output="combined.geolabel",
                policy=duplicates.KEEP_OLD, distance=10.0, answers=None,
                keep_file=False):
    """MainWindow._combine_projects, the user picking files that hold the
    two projects and a name to save under."""
    folder = Path(tempfile.mkdtemp(dir=TMP))
    first_file, second_file = folder / first_name, folder / second_name
    first_file.write_text(json.dumps(first_data), encoding="utf-8")
    second_file.write_text(json.dumps(second_data), encoding="utf-8")
    duplicates.set_policy(policy)
    duplicates.set_distance_px(distance)

    seen = {"asked": None}
    window = mock.MagicMock()

    def review(overlaps, old_name, new_name):
        seen["asked"] = [old_name, new_name,
                         [[o.image_path, o.old.id, o.new.id]
                          for o in overlaps]]
        if answers is False:
            return False
        for i, overlap in enumerate(overlaps):
            overlap.keep = answers[i % len(answers)]
        return True

    def settle(new_ids, old_name, new_name, project=None):
        seen["second_ids"] = sorted(new_ids)
        seen["names"] = [old_name, new_name]
        removed_old, removed_new, clause = mw.MainWindow._settle_duplicates(
            window, new_ids, old_name, new_name, project=project)
        seen["removed"] = [list(removed_old), list(removed_new)]
        seen["clause"] = clause
        seen["labels"] = labels_by_image(project)
        return removed_old, removed_new, clause

    window._review_duplicates = review
    window._settle_duplicates = settle
    with mock.patch.object(mw.QFileDialog, "getOpenFileName",
                           side_effect=[(str(first_file), ""),
                                        (str(second_file), "")]) as opened, \
            mock.patch.object(mw.QFileDialog, "getSaveFileName",
                              return_value=(str(folder / output),
                                            "")) as saved, \
            mock.patch.object(mw.QMessageBox, "information") as told, \
            mock.patch.object(mw.QMessageBox, "critical") as failed, \
            mock.patch.object(mw.recent, "last_dir", return_value=""), \
            mock.patch.object(mw.recent, "remember_dir"), \
            mock.patch.object(mw.traceback, "print_exc"):
        mw.MainWindow._combine_projects(window)
    captions = [opened.call_args_list[0][0][1], opened.call_args_list[1][0][1],
                saved.call_args[0][1]]
    filters = [opened.call_args_list[0][0][3], saved.call_args[0][3]]
    if failed.called:
        assert not told.called
        return {"failed": list(failed.call_args[0][1:3]),
                "captions": captions, "filters": filters}
    written = [file.name for file in folder.iterdir()
               if file.name not in (first_name, second_name)]
    assert len(written) == 1, written
    run = {"policy": policy, "distance": distance, "answers": answers,
           "output": output, "saved_as": written[0],
           "second_ids": seen["second_ids"], "names": seen["names"],
           "removed": seen["removed"], "clause": seen["clause"],
           "asked": seen["asked"], "labels": seen["labels"],
           "title": told.call_args[0][1], "summary": told.call_args[0][2],
           "status": window.statusBar.showMessage.call_args[0][0],
           "captions": captions, "filters": filters}
    if keep_file:
        with open(folder / written[0], encoding="utf-8") as file:
            run["saved"] = plain_data(json.load(file))
    return run


STATIC = {}


def combination(name, first_data, second_data, runs=({},), keep_file=True,
                **names):
    """A case: what combine_projects makes of the two, and each run of
    the action."""
    first = L.LabelProject.load(_file(first_data))
    second = L.LabelProject.load(_file(second_data))
    before = plain(first), plain(second)
    merged = L.combine_projects(first, second)
    assert (plain(first), plain(second)) == before
    entry = {"name": name, "first": first_data, "second": second_data,
             **names, "merged": plain(merged), "runs": []}
    for i, options in enumerate(runs):
        run = run_combine(first_data, second_data,
                          keep_file=keep_file and i == 0, **names, **options)
        for key in ("captions", "filters", "title"):
            STATIC.setdefault(key, run[key])
            assert STATIC[key] == run.pop(key)
        entry["runs"].append(run)
    return entry


def _file(data: dict) -> Path:
    file = TMP / "loaded.geolabel"
    file.write_text(json.dumps(data), encoding="utf-8")
    return file


# -- by hand -----------------------------------------------------------------------

def annotator(name):
    """One annotator's project, as tests/test_combine_projects.py has it."""
    project = L.LabelProject()
    project.classes = ["vehicle", name]
    image(project, f"C:/{name}.tif")
    label(project, f"C:/{name}.tif", 100, 100)
    project.add_waypoint(40.1, -75.1, f"{name} start")
    project.descriptions = [f"{name} note", "shared note"]
    return project


MASK = {"name": "hull", "x0": 0, "y0": 0, "width": 512, "height": 512,
        "rle": str(512 * 512)}

alpha, beta = annotator("alpha"), annotator("beta")
# An image both annotators worked on.
for project, flag, place in ((alpha, False, ""), (beta, True, "Harbour")):
    image(project, "C:/shared.tif")
    project.images["C:/shared.tif"].hard_negative_source = flag
    project.images["C:/shared.tif"].location = place
label(alpha, "C:/shared.tif", 10, 10, lon=-75.2, lat=40.2)
label(beta, "C:/shared.tif", 13, 14, lon=-75.2, lat=40.2)
label(beta, "C:/shared.tif", 200.3, 300.7, cls="beta", description="wake",
      length_m=12.5, width_m=3.25, orientation_px_rad=0.5,
      orientation_deg=80.0, orientation_derived=True, group_id="Convoy",
      confidence=3, review="recheck", masks=[dict(MASK)],
      attribution={"reviewed": {"by": "bo", "at": "2026-11-02"},
                   "created": {"by": "ana", "at": "2026-11-01"}})
linked = label(beta, "C:/beta.tif", 31.4, 15.9)
beta.link_labels(beta.images["C:/shared.tif"].labels[1].id, linked.id)
# Images of a width that does not divide evenly, a site grid, and a plain
# picture: positions go through the file form on the way.
image(alpha, "C:/thirds.tif", w=333, h=777)
for x, y in ((100.1, 200.2), (0.3, 0.7), (332.9, 776.9)):
    label(alpha, "C:/thirds.tif", x, y)
image(beta, "C:/site.tif", crs=SITE)
label(beta, "C:/site.tif", 5, 6)
image(beta, "C:/plain.png", crs=None)
label(beta, "C:/plain.png", 7.7, 8.8)
alpha.mask_names = ["hull", "wake"]
beta.mask_names = ["shadow", "hull"]
alpha.add_waypoint(41.0, -74.0, "")
beta.add_waypoint(42.0, -73.0, "  ")
beta.add_waypoint(43.0, -72.0, "beta end")
alpha.display_settings = {"survey": DisplaySettings(bands=(3, 2, 1))}
beta.display_settings = {"survey": DisplaySettings(bands=(1, 2, 3)),
                         "survey/north": DisplaySettings(bands=(2, 2, 2))}
alpha_data, beta_data = plain(alpha), plain(beta)
# Labels whose files gave them no place on the ground: one where the
# image can say, one on the site grid and one on the plain picture.
for entry in beta_data["images"]:
    if entry["name"] in ("beta", "site", "plain"):
        entry["labels"][0]["lat"] = entry["labels"][0]["lon"] = None
# An image whose file names no reader.
del beta_data["images"][0]["reader"]

ASKED = [duplicates.KEEP_NEW, duplicates.KEEP_OLD]
cases = [
    combination("everything from both projects, the shared image's "
                "settings from either", alpha_data, beta_data,
                first_name="alpha survey.geolabel",
                second_name="beta.geolabel", runs=(
                    {},
                    {"policy": duplicates.KEEP_NEW},
                    {"policy": duplicates.KEEP_BOTH},
                    {"policy": duplicates.KEEP_OLD, "distance": 2.0},
                    {"policy": duplicates.ASK, "answers": ASKED},
                    {"policy": duplicates.ASK, "answers": False},
                    {"output": "no ending"},
                    {"output": "upper.GEOLABEL"})),
    combination("the other way round, the other project's record wins",
                beta_data, alpha_data),
    combination("a project with itself: every label twice", alpha_data,
                alpha_data, runs=({}, {"policy": duplicates.KEEP_NEW},
                                  {"policy": duplicates.ASK,
                                   "answers": ASKED})),
    combination("with an empty project nothing is lost", alpha_data,
                plain(L.LabelProject())),
    combination("an empty project first", plain(L.LabelProject()),
                beta_data),
    combination("two empty projects", plain(L.LabelProject()),
                plain(L.LabelProject())),
]

# Ids that collide, and counters that ran ahead.
one, two = L.LabelProject(), L.LabelProject()
image(one, "C:/a.tif")
image(two, "C:/a.tif")
image(two, "C:/b.tif")
for x in (10, 60, 110):
    label(one, "C:/a.tif", x, 10)
for x in (12, 300):
    label(two, "C:/a.tif", x, 11)
label(two, "C:/b.tif", 1, 1)
one_data, two_data = plain(one), plain(two)
for data, ids in ((one_data, (5, 9, 2)), (two_data, (9, 1))):
    for made, label_id in zip(data["images"][0]["labels"], ids):
        made["id"] = label_id
one_data["_next_id"] = 40
two_data["images"][1]["labels"][0]["id"] = 7
cases.append(combination(
    "label ids of the second are shifted clear of the first's", one_data,
    two_data, runs=({}, {"policy": duplicates.KEEP_NEW})))

write("cases.json", {"cases": cases})

# -- generated: parts of two larger projects -------------------------------------

CLASSES = ["vehicle", "vessel", "tank", "buoy"]


def survey(owner, count):
    project = L.LabelProject()
    project.classes = rng.sample(CLASSES, 3)
    project.descriptions = rng.sample(["wake", "moored", "under way"], 2)
    project.mask_names = rng.sample(["hull", "shadow", "wake"], 2)
    for n in range(count):
        # Half the images are in both projects.
        path = (f"D:/shared/s{n}.tif" if n % 2 == 0
                else f"D:/{owner}/s{n}.tif")
        # An image in both is the same file to both.
        size = (random.Random(n) if n % 2 == 0 else rng).choice(
            [(512, 512), (333, 777), (1000, 600)])
        image(project, path, w=size[0], h=size[1], x0=500000.0 + 2000.0 * n,
              crs=None if n % 5 == 4 else UTM,
              group=rng.choice(["survey", "survey/north", ""]))
        if n % 3 == 0:
            project.images[path].location = f"{owner}'s"
        if rng.random() < 0.3:
            project.images[path].hard_negative_source = True
    for _ in range(rng.randint(0, 3)):
        project.add_waypoint(rng.uniform(40.0, 41.0), rng.uniform(-75.0, -74.0),
                             rng.choice(["", "dock", f"{owner} mark"]))
    return project


pool_first, pool_second = survey("ana", 12), survey("bo", 12)
# Objects both labelled, each a few pixels from where the other put it;
# and labels only one of them made.
for n in range(12):
    for project in (pool_first, pool_second):
        paths = [path for path in project.images if path.endswith(f"s{n}.tif")]
        entry = project.images[paths[0]]
        seed = random.Random(n)
        for _ in range(seed.randint(1, 3)):
            x = seed.uniform(10.0, entry.original_width - 10.0)
            y = seed.uniform(10.0, entry.original_height - 10.0)
            label(project, entry.path, x + rng.uniform(-5, 5),
                  y + rng.uniform(-5, 5), cls=rng.choice(project.classes))
        if rng.random() < 0.4:
            label(project, entry.path,
                  rng.uniform(0.0, entry.original_width - 1.0),
                  rng.uniform(0.0, entry.original_height - 1.0),
                  cls=rng.choice(project.classes))
POOL_FIRST, POOL_SECOND = plain(pool_first), plain(pool_second)


def part(data: dict, picked: list) -> dict:
    return {**data, "images": [data["images"][i] for i in picked]}


POLICIES = [duplicates.KEEP_OLD, duplicates.KEEP_NEW, duplicates.KEEP_BOTH,
            duplicates.ASK]
generated = []
for n in range(8):
    # Some images both worked on, and some of each one's own.
    common = rng.sample(range(0, 12, 2), rng.randint(1, 3))
    picks = [sorted(set(common + rng.sample(range(12), rng.randint(0, 2))))
             for _ in range(2)]
    if n % 4 == 0:
        rng.shuffle(picks[1])
    options = {"policy": POLICIES[n % 4],
               "distance": rng.choice([4.0, 10.0, 25.0])}
    if options["policy"] == duplicates.ASK:
        options["answers"] = [ASKED, [duplicates.KEEP_BOTH,
                                      duplicates.KEEP_NEW]][n // 4 % 2]
    entry = combination(f"generated {n}", part(POOL_FIRST, picks[0]),
                        part(POOL_SECOND, picks[1]), runs=(options,),
                        keep_file=False)
    del entry["first"], entry["second"]
    generated.append({"name": entry.pop("name"), "pick": picks, **entry})

write("pool.json", {"first": POOL_FIRST, "second": POOL_SECOND,
                    "cases": generated})

# -- sentences ---------------------------------------------------------------------

refused = []
bad = json.loads(json.dumps(one_data))
bad["images"][0]["labels"][1]["lat"] = "north"
for which, first_data, second_data in (
        ("first", [1, 2], one_data), ("second", one_data, bad),
        ("second", one_data, {"version": "5.4", "classes": [],
                              "images": [{"name": "a"}]})):
    run = run_combine(first_data, second_data)
    assert run["failed"][1].startswith("Failed to combine projects: ")
    refused.append({"refused": which, "first": first_data,
                    "second": second_data, "title": run["failed"][0],
                    "text": run["failed"][1]})

write("texts.json", {
    "captions": STATIC["captions"], "filters": STATIC["filters"],
    "title": STATIC["title"], "refused": refused})

print(f"wrote {len(cases)} cases by hand and {len(generated)} generated to "
      f"{OUT}")
for file in sorted(OUT.iterdir()):
    print(f"  {file.name}: {file.stat().st_size} bytes")
