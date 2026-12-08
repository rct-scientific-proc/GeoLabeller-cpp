"""Expected results for core/relocate and core/python_lower, written by
the Python app.

Run from the repository root with the app's own environment, on Windows
(the answers are the ones the app gives there):

    ../python/.venv/Scripts/python.exe tests/oracle/make_relocate_fixtures.py

It writes tests/fixtures/relocate/:

  lowercase.json  str.lower(): every code point that changes, which code
                  points are cased and which case-ignorable (they decide
                  where a capital sigma becomes a final one), and sample
                  texts
  paths.json      stored paths of both systems taken apart as app.relocate
                  does it (_parse, _part_key), and for pairs of them the
                  shared tail (_tail_overlap) and the change of prefix
                  (infer_prefix_rule)
  disk.json       scenarios on a real folder tree. Each lists its tree -
                  files by relative path with the header each holds, null
                  for a file that is no image - and the project's images,
                  then what app.relocate answered: verify_candidate,
                  missing_images, resolve_against_dir, the prefix rule
                  applied, the index of a walk, match_missing,
                  silently_resolve, and what the two dialogs showed.

The tree is made in a temporary folder with real GeoTIFFs. In disk.json
that folder is written {root} where it stands with backslashes and
{root/} with forward slashes, so a test can make the same tree anywhere.
"""
import atexit
import json
import os
import random
import shutil
import sys
import tempfile
import warnings
from pathlib import Path, PureWindowsPath
from types import SimpleNamespace

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

import _winapi                                              # noqa: E402
import rasterio                                             # noqa: E402
from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402
from PyQt5.QtCore import Qt                                 # noqa: E402
from PyQt5.QtWidgets import (                               # noqa: E402
    QApplication, QDialogButtonBox, QLabel)

from app import labels as L                                 # noqa: E402
from app import relocate as R                               # noqa: E402

OUT = CPP / "tests" / "fixtures" / "relocate"
OUT.mkdir(parents=True, exist_ok=True)
warnings.filterwarnings("ignore", category=rasterio.errors.
                        NotGeoreferencedWarning)
_app = QApplication.instance() or QApplication(sys.argv[:1])
rng = random.Random(20261207)


def write_lines(name, sections):
    """A fixture file: each section a list, an item to a line."""
    parts = []
    for key, items in sections.items():
        lines = ",\n".join(
            "  " + json.dumps(item, ensure_ascii=False, allow_nan=False)
            for item in items)
        parts.append(f' "{key}": [\n{lines}\n ]')
    (OUT / name).write_text("{\n" + ",\n".join(parts) + "\n}\n",
                            encoding="utf-8", newline="\n")


# -- str.lower() --------------------------------------------------------------

SIGMA, FINAL, SMALL = "\u03a3", "\u03c2", "\u03c3"


def code_points():
    for cp in range(0x110000):
        if not 0xD800 <= cp <= 0xDFFF:
            yield cp


def cased(cp):
    """Cased and not case-ignorable: a sigma straight after it ends a
    word."""
    return (chr(cp) + SIGMA).lower()[-1] == FINAL


def ignorable(cp):
    """Looked through: the sigma before it is judged by what follows."""
    return ("A" + SIGMA + chr(cp) + "A").lower()[1] == SMALL and not cased(cp)


def ranges_of(predicate):
    out = []
    for cp in code_points():
        if not predicate(cp):
            continue
        if out and out[-1][1] == cp - 1:
            out[-1][1] = cp
        else:
            out.append([cp, cp])
    return out


SAMPLES = [
    "", "a.tif", "A.TIF", "Tile_014.TIF", "\u00c9t\u00e9", "\u00c5LAND",
    "STRASSE", "stra\u00dfe", "\u1e9e", "\u0130STANBUL.TIF", "I\u0307",
    "\u0131", "\u8239.TIF", "\U0001F6A2.TIF", "\U00010400\U00010428",
    "\u01c5", "\u01c4\u01c5\u01c6", "\u2160\u2170", "\u24b6\u24d0",
    "\u039f\u0394\u039f\u03a3", "\u039f\u0394\u039f\u03a3.TIF",
    "\u03a3", "\u03a3\u03a3", "A\u03a3", "A\u03a3B", "A\u03a3 B",
    "A\u03a3.", "A\u03a3.B", "A.\u03a3", "A'\u03a3'B", "1\u03a3",
    "\u03a3\u039f\u03a6\u039f\u03a3 \u03a3\u039f\u03a6\u039f\u03a3",
    "A\u0301\u03a3", "A\u03a3\u0301", "A\u03a3\u0301B", "\u0301\u03a3",
    "A\u00ad\u03a3\u00adB", "a\u03a3\u02b0", "\u02b0\u03a3", "A\u0345\u03a3",
    "\u03a3\u0130", "\u0130\u03a3", "\u212a\u212b\u2126", "\ua7ae\ua7c0",
    "MiXeD cAsE with Spaces.TiFf", "\u0410\u0411\u0412.tif",
    "\u05d0\u05d1.TIF", "\u1e9e\u00df\ufb00", "\u10a0\u10d0\u1c90",
    "\u13a0\uab70", "x\u03a3\u200d", "\u03a3\u200dx", "A\u03a3\U0001F3FB",
]

changed = [[cp, chr(cp).lower()] for cp in code_points()
           if chr(cp).lower() != chr(cp)]
write_lines("lowercase.json", {
    "changed": changed,
    "cased": ranges_of(cased),
    "ignorable": ranges_of(ignorable),
    "samples": [[text, text.lower()] for text in SAMPLES],
})

# -- stored paths taken apart -------------------------------------------------

PATHS = [
    # Windows, as the app stores them and as people type them.
    "C:/Users/alice/imagery/survey/north/a.tif",
    "C:\\Users\\alice\\imagery\\survey\\north\\a.tif",
    "c:\\users\\ALICE\\Imagery\\Survey\\North\\A.TIF",
    "D:/Users/bob/imagery/survey/north/a.tif",
    "D:\\a.tif", "D:/a.tif", "D:a.tif", "D:", "D:\\", "D:/", "d:",
    "D:\\imagery\\a.tif\\", "D:/imagery/a.tif/", "D:\\imagery\\\\a.tif",
    "D:\\imagery\\.\\a.tif", "D:\\imagery\\..\\a.tif", "D:\\imagery/sub\\a.tif",
    "D:imagery\\a.tif", "\\imagery\\a.tif", "imagery\\a.tif", ".\\a.tif",
    "..\\a.tif", "\\", "\\\\", "a.tif\\",
    "\\\\server\\share\\imagery\\a.tif", "//server/share/imagery/a.tif\\",
    "\\\\SERVER\\Share\\Imagery\\A.tif", "\\\\server\\share",
    "\\\\server\\share\\", "\\\\server", "\\\\server\\", "\\\\\\server\\share",
    "\\\\?\\C:\\imagery\\a.tif", "\\\\?\\UNC\\server\\share\\imagery\\a.tif",
    "\\\\?\\unc\\server\\share\\a.tif", "\\\\?\\UNC\\server\\share",
    "\\\\.\\device\\a.tif", "\\\\?\\C:", "\\\\.\\C:\\a.tif",
    "C:\\\u00c9t\u00e9\\\u00c5LAND\\\u8239.TIF",
    "c:/\u00e9t\u00e9/\u00e5land/\u8239.tif",
    "C:\\Program Files\\My Imagery\\tile 014.tif",
    "C:\\imagery \\a.tif ", "C:\\imagery.\\a.tif.", "C:\\a:b\\c.tif",
    "\u00e9:\\imagery\\a.tif", "1:\\imagery\\a.tif", "CD:\\imagery\\a.tif",
    "C:\\\u0130STANBUL\\\u039f\u0394\u039f\u03a3",
    "c:\\i\u0307stanbul\\\u03bf\u03b4\u03bf\u03c2",
    # POSIX.
    "/home/alice/imagery/survey/north/a.tif",
    "/home/bob/Imagery/Survey/North/A.TIF",
    "/mnt/data/imagery/survey/north/a.tif", "/a.tif", "//a.tif", "///a.tif",
    "//server/share/imagery/a.tif", "/home/alice/imagery/a.tif/",
    "/home//alice/./imagery/../a.tif", "home/alice/a.tif", "./a.tif",
    "../a.tif", "a.tif", "A.TIF", "/", "//", "///", "", ".", "..", "~/a.tif",
    "/home/alice/my imagery/tile 014.tif",
    "/home/alice/\u00e9t\u00e9/\u00e5land/\u8239.tif",
    "/mnt/c:/imagery/a.tif", "/home/alice/a:b.tif", "\u00e9:/imagery/a.tif",
    "1:/imagery/a.tif", "/home/alice/\u0130stanbul/\u03bf\u03b4\u03bf\u03c2",
    "/srv/tiles/survey/north/a.tif ", "/srv/tiles/a.tif.",
]

STARTS = ["C:\\", "c:/", "D:", "\\\\srv\\share\\", "//SRV/Share/", "/", "//",
          "///", "", "\\", "\\\\?\\C:\\", "\\\\?\\UNC\\srv\\share\\", "./",
          "..\\"]
PIECES = ["a.tif", "A.TIF", "b.tif", "survey", "Survey", "north", "NORTH",
          "\u00e9t\u00e9", "\u00c9T\u00c9", "..", ".", "", "x y", "c:",
          "\u039f\u03a3", "\u03bf\u03c2", "\u0130", "i\u0307"]


def random_path():
    separators = rng.choice(("/", "\\", "/\\"))
    text = rng.choice(STARTS)
    for i in range(rng.randint(0, 5)):
        if i:
            text += rng.choice(separators)
        text += rng.choice(PIECES)
    return text + rng.choice(("", "", "", "/", "\\"))


HAND = len(PATHS)
for _ in range(160):
    path = random_path()
    if path not in PATHS:
        PATHS.append(path)

parsed = []
for path in PATHS:
    p = R._parse(path)
    parsed.append({"path": path, "windows": isinstance(p, PureWindowsPath),
                   "drive": p.drive, "root": p.root, "parts": list(p.parts),
                   "name": p.name})

every_part = sorted({part for one in parsed for part in one["parts"]}
                    | {"/", "\\", "//", "\\\\", "C:\\", "c:\\", "C:", "",
                       "\u03a3", "A\u03a3", "\u0130"} | set(SAMPLES))
keys = [[part, R._part_key(part)] for part in every_part]

# Every pair of the paths written by hand, and a sample of the rest: the
# pairs that share a tail are listed, with the rule; the others share none.
pairs = []
sampled = sorted({(rng.randrange(len(PATHS)), rng.randrange(len(PATHS)))
                  for _ in range(6000)})
tried = sorted({(i, j) for i in range(HAND) for j in range(HAND)}
               | set(sampled))
for i, j in tried:
    shared = R._tail_overlap(PATHS[i], PATHS[j])
    rule = R.infer_prefix_rule(PATHS[i], PATHS[j])
    if (shared == 0) != (rule is None):
        raise SystemExit("a rule without a shared tail, or the reverse")
    if shared:
        pairs.append([i, j, shared, rule[0], rule[1]])


def claim(old_a, old_b, found_a, found_b):
    """match_missing for two images of one file name, on an index written
    by hand with a verifier that goes by a table: the first image is
    ``found_a`` and no other file, the second ``found_b``. No real verifier
    tells two spellings of one file apart, and that is what this pins: one
    file under two spellings is still one file, which cannot be both
    images (os.path.normcase decides what one file is)."""
    name = R._parse(old_a).name.lower()
    index = {name: [found_a] if found_a == found_b else [found_a, found_b]}
    accepts = {old_a: found_a, old_b: found_b}
    results = R.match_missing(
        [SimpleNamespace(path=old_a), SimpleNamespace(path=old_b)], index,
        lambda candidate, image: candidate == accepts[image.path])
    return {"images": [old_a, old_b],
            "index": [[key, paths] for key, paths in index.items()],
            "accepts": [found_a, found_b],
            "results": [{"old": res.old_path, "status": res.status,
                         "new": res.new_path, "note": res.note}
                        for res in results]}


SPELLINGS = [
    ("R:\\found\\a.tif", "R:\\found\\a.tif"),
    ("R:\\found\\a.tif", "r:\\FOUND\\A.TIF"),
    ("R:\\found\\a.tif", "R:/found/a.tif"),
    ("R:\\found\\a.tif", "R:\\found\\\\a.tif"),
    ("R:\\found\\a.tif", "R:\\found\\.\\a.tif"),
    ("R:\\found\\a.tif", "R:\\found\\a.tif "),
    ("R:\\found\\a.tif", "R:\\other\\a.tif"),
    ("\\\\srv\\share\\a.tif", "//SRV/Share/A.tif"),
    ("R:\\\u00c9t\u00e9\\a.tif", "r:\\\u00e9t\u00e9\\A.TIF"),
    ("R:\\\u00c5LAND\\\u8239\\a.tif", "R:\\\u00e5land\\\u8239\\a.tif"),
    ("R:\\\u0130stanbul\\a.tif", "R:\\i\u0307stanbul\\a.tif"),
    ("R:\\\u0130stanbul\\a.tif", "R:\\istanbul\\a.tif"),
    ("R:\\ISTANBUL\\a.tif", "R:\\\u0131stanbul\\a.tif"),
    ("R:\\\u039f\u0394\u039f\u03a3\\a.tif",
     "R:\\\u03bf\u03b4\u03bf\u03c2\\a.tif"),
    ("R:\\\u039f\u0394\u039f\u03a3\\a.tif",
     "R:\\\u03bf\u03b4\u03bf\u03c3\\a.tif"),
    ("R:\\STRASSE\\a.tif", "R:\\stra\u00dfe\\a.tif"),
    ("R:\\\u1e9e\\a.tif", "R:\\\u00df\\a.tif"),
    ("R:\\\u01c4\\a.tif", "R:\\\u01c6\\a.tif"),
    ("R:\\\u01c5\\a.tif", "R:\\\u01c6\\a.tif"),
    ("R:\\\u212a\\a.tif", "R:\\k\\a.tif"),
    ("R:\\\U00010400\\a.tif", "R:\\\U00010428\\a.tif"),
    ("R:\\\u0410\u0411\\a.tif", "R:\\\u0430\u0431\\a.tif"),
    ("R:\\\u10a0\\a.tif", "R:\\\u2d00\\a.tif"),
    ("R:\\\u13a0\\a.tif", "R:\\\uab70\\a.tif"),
    ("R:\\\u24b6\\a.tif", "R:\\\u24d0\\a.tif"),
    ("R:\\\u2160\\a.tif", "R:\\\u2170\\a.tif"),
    ("R:\\\ua7ae\\a.tif", "R:\\\u026a\\a.tif"),
    ("R:\\\u1c90\\a.tif", "R:\\\u10d0\\a.tif"),
]
claims = []
for found_a, found_b in SPELLINGS:
    # Neither old path agrees better; then the first does, then the second.
    claims.append(claim("D:/x/a.tif", "E:/y/A.tif", found_a, found_b))
    if found_a != found_b:
        claims.append(claim("D:/x/found/a.tif", "E:/y/A.tif", found_a,
                            found_b))
claims.append(claim("D:/x/a.tif", "E:/y/found/a.tif", "R:\\found\\a.tif",
                    "r:\\FOUND\\A.TIF"))
claims.append(claim("D:/found/a.tif", "E:/FOUND/A.tif", "R:\\found\\a.tif",
                    "r:\\FOUND\\A.TIF"))

write_lines("paths.json", {
    "parsed": parsed, "keys": keys, "by_hand": [HAND],
    "sampled": [[i, j] for i, j in sampled], "pairs": pairs,
    "claims": claims})

# -- on a real folder tree ----------------------------------------------------

def as_a_file_gives_it(crs):
    """The CRS read back from a GeoTIFF written with it. A project records
    what a file said, and for a CRS without an EPSG code that is not
    letter for letter what was written into the file: the same CRS to
    rasterio, another WKT text - and the C++ compares the text."""
    folder = tempfile.mkdtemp(prefix="geolabeller-relocate-crs-")
    path = os.path.join(folder, "crs.tif")
    with rasterio.open(path, "w", driver="GTiff", width=2, height=2, count=1,
                       dtype="uint8", crs=crs,
                       transform=Affine(0.5, 0.0, 800.0, 0.0, -0.5, 2600.0)):
        pass
    with rasterio.open(path) as src:
        back = src.crs
    shutil.rmtree(folder, ignore_errors=True)
    return back


UTM18 = CRS.from_epsg(32618)
UTM17 = CRS.from_epsg(32617)
CUSTOM = as_a_file_gives_it(CRS.from_proj4(
    "+proj=tmerc +lat_0=41 +lon_0=-74 +k=0.9999 +x_0=1000 +y_0=2000 "
    "+ellps=GRS80 +units=m +no_defs"))
GRID = Affine(0.5, 0.0, 500000.0, 0.0, -0.5, 4650000.0)


def file_header(width, height, affine=None, crs=None):
    return {"width": width, "height": height, "affine": affine, "crs": crs}


BASE = file_header(200, 120, GRID, UTM18)
CROPPED = file_header(120, 120, Affine(0.5, 0.0, 500015.0, 0.0, -0.5,
                                       4650000.0), UTM18)
OTHER_SIZE = file_header(300, 200, GRID, UTM18)
ELSEWHERE = file_header(200, 120, Affine(0.5, 0.0, 512345.0, 0.0, -0.5,
                                         4612345.0), UTM18)
OTHER_CRS = file_header(200, 120, GRID, UTM17)
BARE = file_header(200, 120)
ODD = file_header(200, 120, Affine(0.5, 0.0, 800.0, 0.0, -0.5, 2600.0),
                  CUSTOM)
NO_IMAGE = None


def crs_json(crs):
    if crs is None:
        return None
    epsg = crs.to_epsg()
    return {"epsg": epsg} if epsg is not None else {"wkt": crs.to_wkt()}


class Scenario:
    """A folder tree, a project recorded somewhere else, and what
    app.relocate makes of the two."""

    def __init__(self, name, cwd=False):
        self.root = Path(os.path.realpath(
            tempfile.mkdtemp(prefix="geolabeller-relocate-")))
        self.native = str(self.root)
        self.posix = self.root.as_posix()
        self.data = {"name": name, "cwd": cwd, "tree": [], "junctions": [],
                     "images": []}
        self.cwd = cwd
        # Taken away however the script ends.
        atexit.register(self.remove)

    def remove(self):
        """Take the tree away, its junctions first: they are removed as
        the links they are, not followed."""
        for junction in self.data["junctions"]:
            try:
                os.rmdir(self.at(junction["path"]))
            except OSError:
                pass
        shutil.rmtree(self.root, ignore_errors=True)

    # -- the tree -------------------------------------------------------------

    def at(self, relative):
        """A path under the root, with backslashes."""
        return os.path.join(self.native, *relative.split("/"))

    def file(self, relative, header=BASE):
        path = self.root.joinpath(*relative.split("/"))
        path.parent.mkdir(parents=True, exist_ok=True)
        if header is None:
            path.write_text("not an image", encoding="utf-8")
            self.data["tree"].append({"path": relative, "header": None})
            return str(path)
        kwargs = dict(driver="GTiff", width=header["width"],
                      height=header["height"], count=1, dtype="uint8",
                      compress="deflate")
        if header["affine"] is not None:
            kwargs["transform"] = header["affine"]
        if header["crs"] is not None:
            kwargs["crs"] = header["crs"]
        with rasterio.open(path, "w", **kwargs):
            pass
        # The header as the file gives it back, which is what a reader of
        # the file has to go by.
        with rasterio.open(path) as src:
            self.data["tree"].append({"path": relative, "header": {
                "width": src.width, "height": src.height,
                "affine": (None if src.transform.is_identity
                           else list(src.transform[:6])),
                "crs": crs_json(src.crs)}})
            if header["crs"] is not None and (
                    crs_json(src.crs) != crs_json(header["crs"])):
                raise SystemExit(f"{relative}: the file gives back another "
                                 "CRS than it was written with")
        return str(path)

    def folder(self, relative):
        self.root.joinpath(*relative.split("/")).mkdir(parents=True,
                                                       exist_ok=True)
        self.data["tree"].append({"path": relative, "folder": True})

    def junction(self, relative, target):
        """A junction at ``relative`` to the folder ``target``."""
        _winapi.CreateJunction(self.at(target), self.at(relative))
        self.data["junctions"].append({"path": relative, "target": target})

    # -- the project ----------------------------------------------------------

    def image(self, path, record=BASE, labels=0):
        """An image as the project recorded it: its path as stored (it is
        canonical there), the size and georeferencing of ``record``."""
        self.data["images"].append({
            "path": L.canonical_path(path),
            "name": R._parse(path).name.rsplit(".", 1)[0],
            "width": record["width"] if record else 0,
            "height": record["height"] if record else 0,
            "affine": (list(record["affine"][:6])
                       if record and record["affine"] is not None else None),
            "crs": record["crs"] if record else None,
            "labels": labels})
        return self.data["images"][-1]["path"]

    def project(self):
        project = L.LabelProject()
        project.classes = ["vessel"]
        for one in self.data["images"]:
            image = project.add_image(one["path"], one["name"], "moved",
                                      one["width"], one["height"])
            if one["affine"] is not None and one["crs"] is not None:
                image.set_affine(Affine(*one["affine"]), one["crs"])
            elif one["affine"] is not None:
                image.affine_coeffs = list(one["affine"])
            elif one["crs"] is not None:
                image.crs_epsg = one["crs"].to_epsg()
                image.crs_wkt = (None if image.crs_epsg is not None
                                 else one["crs"].to_wkt())
            for _ in range(one["labels"]):
                project.add_label("vessel", 1.0, 1.0, None, None, image.name,
                                  image.group, image.path)
            if image.path != one["path"]:
                raise SystemExit(f"{one['path']} is not stored as written")
        return project

    # -- what app.relocate answers --------------------------------------------

    def run(self, key, make):
        """One answer, made with the working folder at the root when the
        scenario says so."""
        before = os.getcwd()
        if self.cwd:
            os.chdir(self.native)
        try:
            self.data.setdefault(key, []).append(make())
        finally:
            os.chdir(before)

    def verify_table(self):
        """verify_candidate for every image against every file, and one
        path that is not there."""
        project = self.project()
        files = [self.at(entry["path"]) for entry in self.data["tree"]
                 if not entry.get("folder")] + [self.at("nowhere/none.tif")]
        self.data["verify_files"] = files
        self.data["verify"] = [
            [R.verify_candidate(file, image) for file in files]
            for image in project.images.values()]

    def missing(self, report_every):
        def make():
            calls = []
            paths = R.missing_images(
                self.project(), lambda done, total: calls.append(
                    [done, total]), report_every)
            return {"report_every": report_every, "paths": paths,
                    "progress": calls}
        self.run("missing", make)

    def resolve(self, path, base):
        self.run("resolve", lambda: {
            "path": path, "base": base,
            "found": R.resolve_against_dir(path, base)})

    def rule(self, old, new, apply_to):
        def make():
            rule = R.infer_prefix_rule(old, new)
            return {"old": old, "new": new,
                    "rule": None if rule is None else list(rule),
                    "applied": [] if rule is None else [
                        [path, R.apply_prefix_rule(path, rule)]
                        for path in apply_to]}
        self.run("rules", make)

    def apply(self, rule, apply_to):
        """A rule written by hand, applied."""
        self.run("rules", lambda: {
            "old": None, "new": None, "rule": list(rule),
            "applied": [[path, R.apply_prefix_rule(path, tuple(rule))]
                        for path in apply_to]})

    def index(self, base, wanted=None):
        def make():
            names = (sorted({R._parse(i["path"]).name.lower()
                             for i in self.data["images"]})
                     if wanted is None else sorted(wanted))
            calls = []
            found = R.build_basename_index(
                base, set(names),
                lambda seen, matches: calls.append([seen, matches]))
            return {"base": base, "wanted": names,
                    "index": [[key, paths] for key, paths in found.items()],
                    "progress": calls}
        self.run("index", make)

    @staticmethod
    def result(res):
        return {"old": res.old_path, "status": res.status,
                "new": res.new_path, "note": res.note}

    def match(self, base):
        """The directory search: the walk, then match_missing with a
        verifier that writes down what it is asked."""
        def make():
            project = self.project()
            images = [project.images[path]
                      for path in R.missing_images(project)]
            wanted = {R._parse(image.path).name.lower() for image in images}
            index = R.build_basename_index(base, wanted)
            asked, calls = [], []

            def verify(candidate, image):
                asked.append([candidate, image.path])
                return R.verify_candidate(candidate, image)
            results = R.match_missing(
                images, index, verify,
                lambda done, total: calls.append([done, total]))
            return {"base": base,
                    "results": [self.result(res) for res in results],
                    "asked": asked, "progress": calls}
        self.run("match", make)

    def silently(self, project_dir, sample_every=100, with_sweep=True):
        def make():
            project = self.project()
            order = list(project.images)
            was = {id(image): path for path, image in project.images.items()}
            asked, calls = [], []

            def verify(candidate, image):
                asked.append([candidate, image.path])
                return R.verify_candidate(candidate, image)
            relocated = R.silently_resolve(
                project, project_dir, verify,
                lambda done, total: calls.append([done, total]),
                sample_every,
                R.missing_images(project) if with_sweep else None)
            now = {was[id(image)]: path
                   for path, image in project.images.items()}
            return {"project_dir": project_dir, "sample_every": sample_every,
                    "with_sweep": with_sweep, "relocated": relocated,
                    # Where each image is now, in the order they were
                    # added. (The Python app's own order afterwards has
                    # every relocated image at the end, and its path as
                    # os.path.abspath wrote it; neither is pinned here.)
                    "now": [[path, now[path]] for path in order],
                    "asked": asked, "progress": calls}
        self.run("silently", make)

    def dialog_rows(self, dialog):
        tree = dialog.tree
        return [[tree.topLevelItem(i).text(0), tree.topLevelItem(i).text(1),
                 tree.topLevelItem(i).text(2), tree.topLevelItem(i).toolTip(2)]
                for i in range(tree.topLevelItemCount())]

    def locate_dialog(self, base=None, old=None, new=None, sample_every=100):
        """The Locate Missing Images window: a folder searched, or one
        file located by hand."""
        def make():
            project = self.project()
            images = [project.images[path]
                      for path in R.missing_images(project)]
            dialog = R.RelocateImagesDialog(images)
            said = []
            dialog._say = said.append
            asked = []
            real = R.verify_candidate

            def verify(candidate, image):
                asked.append([candidate, image.path])
                return real(candidate, image)
            out = {"intro": dialog.findChildren(QLabel)[0].text(),
                   "before": self.dialog_rows(dialog)}
            if base is not None:
                out["base"] = base
                dialog.run_directory_search(base)
            else:
                out.update(old=old, new=new, sample_every=sample_every)
                R.verify_candidate = verify
                try:
                    dialog.run_prefix_relocation(old, new, sample_every)
                finally:
                    R.verify_candidate = real
                out["asked"] = asked
            button = dialog._buttons.button(QDialogButtonBox.Apply)
            out.update(
                said=said, rows=self.dialog_rows(dialog),
                apply_caption=button.text(), apply_enabled=button.isEnabled(),
                results=[self.result(res)
                         for res in dialog._resolutions.values()],
                found=[self.result(res)
                       for res in dialog.found_resolutions()])
            dialog.deleteLater()
            return out
        self.run("search" if base is not None else "located", make)

    def remove_dialog(self, steps):
        """The Remove Missing Images window, and what it says as rows are
        ticked and unticked."""
        def make():
            project = self.project()
            images = [project.images[path]
                      for path in R.missing_images(project)]
            dialog = R.RemoveMissingImagesDialog(images, len(project.images))

            def state(step):
                counts = dialog.chosen_counts()
                return {"step": step, "chosen": dialog.chosen_paths(),
                        "images": counts[0], "labels": counts[1],
                        "caption": dialog.remove_button.text(),
                        "enabled": dialog.remove_button.isEnabled()}
            out = {"missing": len(images), "of": len(project.images),
                   "intro": dialog.findChildren(QLabel)[0].text(),
                   "warning": dialog.warning.text(),
                   "rows": [[item.text(0), item.text(1), item.text(2)]
                            for item in dialog._items()],
                   "states": [state("as it opens")]}
            for step in steps:
                if step == "none":
                    dialog.set_all_checked(False)
                elif step == "all":
                    dialog.set_all_checked(True)
                elif step == "labelled":
                    dialog.check_only_labelled()
                else:
                    index, checked = step
                    dialog._items()[index].setCheckState(
                        0, Qt.Checked if checked else Qt.Unchecked)
                    step = f"row {index} {'ticked' if checked else 'unticked'}"
                out["states"].append(state(step))
            dialog.deleteLater()
            return out
        self.run("remove", make)

    def written(self):
        """The scenario as the fixture holds it: the root written as
        {root} and {root/}."""
        def relative(value):
            if isinstance(value, str):
                return (value.replace(self.native, "{root}")
                        .replace(self.posix, "{root/}"))
            if isinstance(value, list):
                return [relative(item) for item in value]
            if isinstance(value, dict):
                return {key: relative(item) for key, item in value.items()}
            if isinstance(value, CRS):
                return crs_json(value)
            return value
        data = relative(self.data)
        text = json.dumps(data, ensure_ascii=False).lower()
        if self.root.name.lower() in text:
            raise SystemExit(f"{self.data['name']}: the temporary folder is "
                             "still named in the answers")
        return data


scenarios = []

# The imagery copied beside the project file, the project recorded on
# another Windows machine.
s = Scenario("imagery copied beside the project")
scenarios.append(s)
s.file("imagery/survey/north/a.tif")
s.file("imagery/survey/north/b.tif")
s.file("imagery/survey/south/a.tif")
s.file("a.tif", OTHER_SIZE)
s.file("imagery/c.tif", CROPPED)
s.file("imagery/survey/north/broken.tif", NO_IMAGE)
s.file("notes/readme.txt", NO_IMAGE)
s.file("present/p.tif")
s.folder("empty/inner")
old = [s.image("D:/data/imagery/survey/north/a.tif", labels=2),
       s.image("D:\\data\\imagery\\survey\\north\\b.tif", labels=1),
       s.image("D:/data/imagery/survey/south/a.tif"),
       s.image("D:/data/imagery/c.tif", labels=3),
       s.image("D:/data/imagery/survey/north/broken.tif"),
       s.image("D:/data/imagery/gone.tif", labels=4),
       s.image("E:/elsewhere/d.tif"),
       s.image(s.posix + "/present/p.tif", labels=1)]
s.verify_table()
for every in (1, 2, 3, 200):
    s.missing(every)
for base in (s.native, s.posix, s.native + "\\", s.posix + "/",
             s.at("imagery"), s.posix + "/imagery/survey",
             s.at("imagery/survey/north"), s.at("nowhere"), s.at("a.tif"),
             s.at("IMAGERY/Survey"), ""):
    for path in old + ["D:\\data\\IMAGERY\\Survey\\NORTH\\A.TIF", "a.tif",
                       "D:/data/../imagery/survey/north/a.tif",
                       "/data/D:/zz-no-such-file.tif", "", "D:\\",
                       "D:\\data/imagery\\survey/north/a.tif",
                       "\\\\server\\share\\imagery\\survey\\north\\a.tif",
                       "//server/share/survey/north/b.tif/"]:
        s.resolve(path, base)
siblings = old + ["D:/DATA/imagery/survey/north/A.TIF", "D:/data", "D:/",
                  "C:/data/imagery/survey/north/a.tif",
                  "/data/imagery/survey/north/a.tif", "a.tif", "",
                  # As a path may be handed over before the project has
                  # stored it its own way.
                  "D:\\data\\imagery\\survey\\north\\b.tif",
                  "D:\\data/imagery\\survey/south/a.tif",
                  "d:\\DATA\\Imagery\\C.TIF",
                  "D:/data/imagery//survey/./north/a.tif",
                  "D:/data/imagery/survey/../c.tif",
                  "D:/data/imagery/c.tif/",
                  "D:data/imagery/c.tif",
                  "\\\\server\\share\\data\\imagery\\c.tif",
                  "//server/share/data/imagery/survey/north/b.tif",
                  "\\\\?\\D:\\data\\imagery\\c.tif"]
s.rule(old[0], s.at("imagery/survey/north/a.tif"), siblings)
s.rule(old[0], s.posix + "/imagery/survey/north/a.tif", siblings)
s.rule(old[0], s.at("a.tif"), siblings)
s.rule(old[2], s.at("imagery/survey/north/a.tif"), siblings)
s.rule(old[1], s.at("imagery/survey/north/a.tif"), siblings)
s.rule(old[0], old[0], siblings)
s.rule(s.at("imagery/survey/north/a.tif"), old[0], siblings)
s.apply(["", s.native], siblings)
s.apply(["D:\\data", s.native], siblings)
s.apply(["d:/DATA/", s.posix + "/"], siblings)
s.apply(["D:\\data\\imagery\\survey\\north\\a.tif",
         s.at("imagery/survey/north/a.tif")], siblings)
s.apply(["D:\\data\\imagery", s.at("imagery/survey")], siblings)
s.apply(["D:", s.native], siblings)
s.apply(["\\\\server\\share\\data", s.native], siblings)
s.apply(["//SERVER/Share/data/", s.posix], siblings)
s.apply(["\\\\server\\share", s.at("imagery") + "\\"], siblings)
s.apply(["D:\\data\\imagery", s.native + "/imagery\\survey/"], siblings)
s.apply(["D:/data", s.at("IMAGERY/..")], siblings)
s.rule("\\\\server\\share\\data\\imagery\\c.tif", s.at("imagery/c.tif"),
       siblings)
s.rule("D:\\data/imagery\\survey/south/a.tif",
       s.posix + "/imagery\\survey/south/a.tif", siblings)
for base in (s.native, s.posix, s.native + "\\", s.at("imagery"),
             s.at("nowhere"), s.at("a.tif"), ""):
    s.index(base)
s.index(s.native, ["A.TIF", "b.tif", "readme.txt"])
s.index(s.native, [])
s.match(s.native)
s.match(s.at("imagery/survey"))
s.match(s.at("nowhere"))
s.silently(s.native)
s.silently(s.posix, with_sweep=False)
s.silently(s.at("imagery"), sample_every=1)
s.silently(s.at("nowhere"))
s.locate_dialog(base=s.native)
s.locate_dialog(base=s.at("empty"))
s.locate_dialog(old=old[0], new=s.at("imagery/survey/north/a.tif"))
s.locate_dialog(old=old[0], new=s.at("a.tif"))
s.locate_dialog(old=old[5], new=s.at("imagery/c.tif"))
s.locate_dialog(old=old[3], new=s.at("imagery/c.tif"), sample_every=1)
s.remove_dialog(["none", (0, True), (3, True), "labelled", (5, False),
                 "all", (2, False)])

# The same tree, the project recorded on Linux.
s = Scenario("a project recorded on Linux")
scenarios.append(s)
s.file("imagery/survey/north/a.tif")
s.file("imagery/survey/north/b.tif")
s.file("imagery/survey/south/a.tif")
s.file("imagery/c.tif", CROPPED)
old = [s.image("/home/alice/data/imagery/survey/north/a.tif", labels=1),
       s.image("/home/alice/data/imagery/survey/north/b.tif"),
       s.image("/home/alice/data/imagery/survey/south/a.tif"),
       s.image("/home/alice/data/imagery/c.tif"),
       s.image("/home/bob/imagery/survey/north/a.tif"),
       s.image("//alice/data/imagery/survey/north/b.tif"),
       s.image("/a.tif")]
s.verify_table()
s.missing(2)
for base in (s.native, s.posix, s.at("imagery")):
    for path in old:
        s.resolve(path, base)
s.rule(old[0], s.at("imagery/survey/north/a.tif"), old)
s.rule(old[0], s.posix + "/imagery/survey/north/a.tif", old)
s.rule(old[4], s.at("imagery/survey/north/a.tif"), old)
s.rule(old[6], s.at("imagery/survey/north/a.tif"), old)
s.apply(["\\home\\alice\\data", s.native], old)
s.apply(["/home/alice/data", s.native], old)
s.apply(["/", s.native], old)
s.apply(["\\", s.native], old)
s.index(s.native)
s.match(s.native)
s.silently(s.native)
s.silently(s.at("imagery"), sample_every=2)
s.locate_dialog(base=s.posix)
s.locate_dialog(old=old[0], new=s.at("imagery/survey/north/a.tif"))
s.locate_dialog(old=old[4], new=s.at("imagery/survey/north/a.tif"))
s.remove_dialog(["labelled", "none", "all"])

# One prefix for the whole tree: the rule is verified on the first few
# and then on a sample, and a sample that fails drops it.
s = Scenario("a rule verified by sample")
scenarios.append(s)
old = []
for n in range(16):
    wrong = n in (6, 11)
    s.file(f"set/img_{n:02d}.tif", OTHER_CRS if wrong else BASE)
    old.append(s.image(f"D:/data/set/img_{n:02d}.tif", labels=n % 3))
old.append(s.image("D:/data/set/img_99.tif"))
old.append(s.image("D:/other/set/img_00.tif"))
s.missing(5)
for every in (1, 2, 3, 5, 100):
    s.silently(s.native, sample_every=every)
    s.locate_dialog(old=old[0], new=s.at("set/img_00.tif"),
                    sample_every=every)
    s.locate_dialog(old=old[8], new=s.at("set/img_08.tif"),
                    sample_every=every)
s.locate_dialog(old=old[6], new=s.at("set/img_06.tif"))
s.match(s.native)
s.locate_dialog(base=s.native)

# A tree copied folder by folder: each folder settles on its own rule.
s = Scenario("each folder from somewhere else")
scenarios.append(s)
old = []
for n in range(6):
    s.file(f"north/n{n}.tif")
    s.file(f"south/s{n}.tif", ELSEWHERE)
    s.file(f"deep/down/east/e{n}.tif")
for n in range(6):
    old.append(s.image(f"D:/data/a/north/n{n}.tif"))
    old.append(s.image(f"E:/other/south/s{n}.tif", ELSEWHERE))
    old.append(s.image(f"/mnt/x/east/e{n}.tif"))
s.silently(s.native)
s.silently(s.native, sample_every=1)
s.silently(s.at("deep/down"), sample_every=2)
s.match(s.native)
s.locate_dialog(old=old[0], new=s.at("north/n0.tif"))
s.locate_dialog(old=old[2], new=s.at("deep/down/east/e0.tif"), sample_every=2)

# Files of one name: which is the image?
s = Scenario("files of the same name")
scenarios.append(s)
s.file("found/north/a.tif")
s.file("found/south/a.tif")
s.file("found/misc/a.tif", OTHER_CRS)
s.file("elsewhere/b.tif")
s.file("one/x/c.tif")
s.file("two/y/c.tif")
s.file("d/d.tif", NO_IMAGE)
s.file("d2/d.tif", ELSEWHERE)
s.file("got/sub/f.tif")
s.file("three/g.tif")
s.file("h/H.TIF", CROPPED)
s.file("i/first/i.tif")
s.file("i/second/sub/i.tif")
s.file("i/third/SUB/I.tif", OTHER_CRS)
old = [s.image("D:/p/north/a.tif", labels=2),
       s.image("D:/p/south/a.tif", labels=1),
       s.image("D:/p/east/a.tif", OTHER_SIZE),
       s.image("D:/p/west/b.tif"),
       s.image("D:/q/north/b.tif"),
       s.image("D:/p/c.tif"),
       s.image("D:/p/d.tif"),
       s.image("D:/p/e.tif", labels=5),
       s.image("D:/p/keep/sub/f.tif"),
       s.image("E:/zzz/f.tif"),
       s.image("D:/1/g.tif"), s.image("D:/2/g.tif"), s.image("D:/3/g.tif"),
       s.image("D:/p/h.tif"),
       s.image("D:/p/sub/i.tif"),
       s.image("D:/p/a.tif", OTHER_CRS)]
s.verify_table()
s.index(s.native)
s.index(s.at("found"))
s.match(s.native)
s.match(s.at("found"))
s.match(s.at("i"))
s.silently(s.native)
s.silently(s.at("found"))
s.locate_dialog(base=s.native)
s.locate_dialog(base=s.at("found"))
s.locate_dialog(old=old[0], new=s.at("found/north/a.tif"))
s.remove_dialog([(7, False), "labelled", "none"])

# Names that are not ASCII, another case, spaces.
s = Scenario("names in other alphabets and another case")
scenarios.append(s)
s.file("\u00c9t\u00e9/\u00c5LAND/\u8239.TIF")
s.file("Mixed Case/My Image.Tif")
s.file("\u0130STANBUL.TIF")
s.file("greek/\u039f\u0394\u039f\u03a3")
s.file("stra\u00dfe/STRASSE.tif")
s.file("\U0001F6A2/ship \U0001F6A2.tif")
old = [s.image("C:\\Data\\\u00e9t\u00e9\\\u00e5land\\\u8239.tif", labels=1),
       s.image("/mnt/DATA/mixed case/MY IMAGE.TIF"),
       s.image("D:/x/i\u0307stanbul.tif"),
       s.image("D:/x/\u0130stanbul.tif"),
       s.image("D:/x/GREEK/\u03bf\u03b4\u03bf\u03c2"),
       s.image("D:/x/greek/\u03bf\u03b4\u03bf\u03c3"),
       s.image("D:/x/STRASSE/strasse.TIF"),
       s.image("D:/x/\U0001F6A2/SHIP \U0001F6A2.TIF")]
s.verify_table()
s.missing(1)
for base in (s.native, s.posix):
    for path in old:
        s.resolve(path, base)
s.rule(old[0], s.at("\u00c9t\u00e9/\u00c5LAND/\u8239.TIF"), old)
s.rule(old[4], s.at("greek/\u039f\u0394\u039f\u03a3"), old)
s.rule(old[3], s.at("\u0130STANBUL.TIF"), old)
s.index(s.native)
s.match(s.native)
s.silently(s.native)
s.locate_dialog(base=s.native)
s.locate_dialog(old=old[1], new=s.at("Mixed Case/My Image.Tif"))
s.remove_dialog(["none"])

# A junction is walked into; the files behind it are found twice.
s = Scenario("a junction in the tree")
scenarios.append(s)
s.file("real/sub/a.tif")
s.file("real/b.tif")
s.folder("links")
s.junction("links/to_sub", "real/sub")
s.junction("alias", "real")
old = [s.image("D:/p/sub/a.tif"), s.image("D:/p/b.tif"),
       s.image("D:/p/to_sub/a.tif")]
s.index(s.native)
s.index(s.at("links"))
s.match(s.native)
s.silently(s.at("links"))
s.silently(s.at("alias"))
s.locate_dialog(base=s.native)

# Folders given relative to the working folder.
s = Scenario("folders relative to the working folder", cwd=True)
scenarios.append(s)
s.file("imagery/survey/a.tif")
s.file("imagery/survey/b.tif")
s.file("c.tif")
old = [s.image("D:/data/imagery/survey/a.tif"),
       s.image("D:/data/imagery/survey/b.tif"),
       s.image("D:/data/c.tif"), s.image("D:/data/imagery/d.tif")]
for base in (".", "", "imagery", "imagery\\", "./imagery/survey",
             "imagery/survey/..", "imagery/../imagery"):
    for path in old:
        s.resolve(path, base)
    s.index(base)
    s.silently(base)
s.rule(old[0], "imagery\\survey\\a.tif", old)
s.rule(old[0], "imagery/survey/a.tif", old)
s.rule(old[2], "c.tif", old)
s.rule(old[2], ".\\c.tif", old)
s.apply(["D:\\data", ""], old)
s.apply(["D:\\data", "."], old)
s.apply(["D:\\data\\imagery", "imagery"], old)
s.match(".")
s.locate_dialog(base="imagery")
s.locate_dialog(old=old[0], new="imagery\\survey\\a.tif")

# Enough images for the progress to be reported more than twice, and for
# the default sample to come round.
s = Scenario("a large project")
scenarios.append(s)
old = []
for n in range(130):
    wrong = n in (60, 104)
    s.file(f"tiles/t_{n:03d}.tif", OTHER_SIZE if wrong else BASE)
    old.append(s.image(f"D:/big/tiles/t_{n:03d}.tif", labels=n % 2))
s.file("present/p.tif")
old.append(s.image(s.posix + "/present/p.tif"))
s.missing(50)
s.missing(200)
s.silently(s.native)
s.silently(s.native, sample_every=30)
s.match(s.native)
s.locate_dialog(base=s.native)
s.locate_dialog(old=old[0], new=s.at("tiles/t_000.tif"))
s.locate_dialog(old=old[0], new=s.at("tiles/t_000.tif"), sample_every=30)
s.remove_dialog(["none", "labelled"])

# Records from before sizes and CRSs were kept, and odd ones.
s = Scenario("records that say little")
scenarios.append(s)
s.file("a.tif", NO_IMAGE)
s.file("b.tif", BARE)
s.file("c.tif")
s.file("d.tif", OTHER_CRS)
s.file("e.tif", CROPPED)
s.file("f.tif", OTHER_SIZE)
s.file("g.tif", ELSEWHERE)
s.file("h.tif", ODD)
s.file("i.tif", file_header(120, 120, CROPPED["affine"], None))
s.file("j.tif", file_header(202, 122, Affine(0.5, 0.0, 499999.5, 0.0, -0.5,
                                             4650000.5), UTM18))
s.file("k.tif", file_header(201, 121, GRID, UTM18))
s.file("l.tif", file_header(202, 120, GRID, UTM18))
s.file("m.tif", file_header(100, 60, Affine(1.0, 0.0, 500000.0, 0.0, -1.0,
                                            4650000.0), UTM18))
old = [s.image("D:/old/a.tif", None, labels=2),
       s.image("D:/old/b.tif", BARE),
       s.image("D:/old/c.tif"),
       s.image("D:/old/d.tif", file_header(0, 0, None, UTM18)),
       s.image("D:/old/e.tif", file_header(200, 0, GRID, UTM18)),
       s.image("D:/old/f.tif", file_header(0, 120, None, None)),
       s.image("D:/old/g.tif", ELSEWHERE),
       s.image("D:/old/h.tif", ODD),
       s.image("D:/old/i.tif", OTHER_SIZE),
       s.image("D:/old/j.tif", file_header(200, 120, None, UTM18)),
       s.image("D:/old/k.tif", OTHER_CRS),
       s.image("D:/old/l.tif", CROPPED),
       s.image("D:/old/m.tif", file_header(200, 120, GRID, None))]
s.verify_table()
s.match(s.native)
s.silently(s.native)
s.locate_dialog(base=s.native)
s.remove_dialog([])

# A rule that points one image at a wrong file while the search beside the
# project still finds the right one: when the sample lands on it the rule
# is dropped, and made again from what the search found.
s = Scenario("a rule dropped and made again")
scenarios.append(s)
old = []
for n in range(6):
    s.file(f"data/set/img_{n:02d}.tif")
    old.append(s.image(f"D:/data/set/img_{n:02d}.tif", labels=n % 2))
s.file("other/moved_00.tif", OTHER_SIZE)
for n in range(5):
    s.file(f"data/moved_{n:02d}.tif")
    old.append(s.image(f"D:/other/moved_{n:02d}.tif", labels=1))
s.missing(4)
for every in (1, 2, 3, 4, 100):
    s.silently(s.at("data"), sample_every=every)
s.silently(s.native, sample_every=3)
s.match(s.native)
s.locate_dialog(base=s.native)
for every in (3, 100):
    s.locate_dialog(old=old[0], new=s.at("data/set/img_00.tif"),
                    sample_every=every)
s.remove_dialog(["labelled"])

# Every image of the project missing, and a project with none.
s = Scenario("every image missing")
scenarios.append(s)
s.folder("empty")
old = [s.image("D:/gone/a.tif", labels=2), s.image("D:/gone/b.tif")]
s.missing(1)
s.match(s.native)
s.index(s.native)
s.silently(s.native)
s.locate_dialog(base=s.native)
s.locate_dialog(old=old[0], new=s.at("empty/a.tif"))
s.remove_dialog(["none", "all"])
s = Scenario("a project without images")
scenarios.append(s)
s.file("a.tif")
s.missing(1)
s.match(s.native)
s.silently(s.native)
s.locate_dialog(base=s.native)
s.remove_dialog(["all"])

write_lines("disk.json", {"scenarios": [s.written() for s in scenarios]})

print(f"relocate: {len(changed)} code points change in lower case; "
      f"{len(parsed)} paths, {len(pairs)} of {len(tried)} pairs share a "
      f"tail; {len(scenarios)} scenarios on disk")
