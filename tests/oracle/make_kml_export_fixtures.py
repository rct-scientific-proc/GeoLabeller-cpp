"""Expected results for the C++ KML export, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_kml_export_fixtures.py

It writes tests/fixtures/kml_export/. The files are committed, so a
C++ test run needs no Python; run this again only when app/kml_export.py
changes.

What it writes:
  <project>.geolabel   projects built through the Python API and saved by
                       LabelProject.save
  <case>.kml           write_kml of the project as LabelProject.load reads
                       it back - what the C++ export of the same file must
                       be, byte for byte (the line ends are the "\r\n"
                       Python writes on Windows)
  cases.json           the moment and the version written into every file,
                       and for each case its project, the name and colours
                       it was exported with, and the report
                       colours    kml_colour of texts that are and are not
                                  colours
                       names      the file name a placemark gives for an
                                  image path
                       summaries  KmlReport.summary of made-up counts

The clock is fixed, and so are the ids, so a regenerated fixture differs
only when the export does.
"""
import json
import os
import sys
import tempfile
from collections import Counter
from datetime import datetime, timezone
from pathlib import Path, PurePath

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402

from app import kml_export as K                             # noqa: E402
from app import labels as L                                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "kml_export"
OUT.mkdir(parents=True, exist_ok=True)

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids


class FixedClock:
    """datetime, as far as write_kml uses it."""

    @staticmethod
    def now(tz=None):
        return datetime(2026, 1, 2, 3, 4, 5, tzinfo=timezone.utc)


K.datetime = FixedClock
CREATED = "2026-01-02T03:04:05Z"

UTM = dict(affine=Affine(0.31, 0.0, 583000.5, 0.0, -0.31, 4507000.25),
           crs=CRS.from_epsg(32618))
DEGREES = dict(affine=Affine(0.0001, 0.0, 12.4, 0.0, -0.0001, 41.8),
               crs=CRS.from_epsg(4326))


def placed(project, image, class_name, x, y, description="", **fields):
    """A label at a pixel with the ground the image gives that pixel, as
    one placed on the map has."""
    ground = image.pixel_to_latlon(x, y)
    label = project.add_label(class_name, x, y, ground[1], ground[0],
                              image.name, image.group, image.path,
                              description=description)
    for key, value in fields.items():
        setattr(label, key, value)
    return label


def bare(project, image, class_name, x, y, lat=None, lon=None, **fields):
    """A label with the ground position given, or none."""
    label = project.add_label(class_name, x, y, lon, lat, image.name,
                              image.group, image.path)
    for key, value in fields.items():
        setattr(label, key, value)
    return label


# -- the projects ---------------------------------------------

def survey() -> L.LabelProject:
    """Every particular a placemark can carry, and every reason a label is
    left out."""
    p = L.LabelProject()
    p.classes = ["vessel", "buoy", "rock & <reef>", "Schiff über 30 m", "船",
                 "never used"]
    north = p.add_image("D:/survey/north/tile_014.tif", "tile_014",
                        "survey/north", 4096, 3072, **UTM)
    a = placed(p, north, "vessel", 1024.5, 768.25, "white hull",
               length_m=41.5, width_m=8.0, orientation_px_rad=-2.35,
               orientation_deg=135.25, confidence=4, review="accepted")
    a.attribution = {"created": {"by": "ruth", "at": "2026-11-01T10:00:00Z"},
                     "class": {"by": "ana", "at": "2026-11-02T09:30:00Z"}}
    placed(p, north, "buoy", 10.0, 3000.0, review="rejected")
    # No ground position of its own: where its pixel falls by the image.
    bare(p, north, "vessel", 2000.0, 100.0)
    b = placed(p, north, "rock & <reef>", 300.0, 400.0,
               'a < b & c > d "quoted" \'single\'\ttab\nnew line ]]> end',
               review="recheck", confidence=1)
    b.attribution = {"created": {"by": "Zoë <admin> & co"}}
    # Control characters cannot be written; the rest of the text is.
    c = placed(p, north, "vessel", 50.0, 60.0,
               "bell" + chr(7) + " return" + chr(13) + chr(10) + "escape"
               + chr(27) + " delete" + chr(127) + " next line" + chr(0x85)
               + " separator" + chr(0x2028) + " last" + chr(0xFFFE)
               + chr(0xFFFF), confidence=5)
    c.attribution = {"created": {"by": "tab\tbed", "at": "not a time"}}
    # A description that is nothing once cleaned still has its elements.
    placed(p, north, "buoy", 70.0, 80.0, chr(1) + chr(2))
    # At latitude and longitude zero, on an image that has ground.
    bare(p, north, "buoy", 90.0, 100.0, lat=0.0, lon=0.0)
    d = placed(p, north, "vessel", 110.0, 120.0)
    p.link_labels(a.id, d.id)

    aland = p.add_image("D:/survey/Åland/été.tif", "été", "survey/Åland",
                        300, 200, **DEGREES)
    placed(p, aland, "船", 150.5, 99.5, "café – 船 \U0001F6A2",
           orientation_deg=0.0)
    placed(p, aland, "Schiff über 30 m", 1.0, 2.0, " ")
    e = placed(p, aland, "vessel", 3.0, 4.0)
    # A class only a label names gets a style and a folder of its own.
    e.class_name = 'wreck "old"'

    dateline = p.add_image("D:/survey/dateline/fiji.tif", "fiji",
                           "survey/dateline", 200, 100,
                           affine=Affine(0.0001, 0.0, 179.99, 0.0, -0.0001,
                                         -17.0), crs=CRS.from_epsg(4326))
    placed(p, dateline, "buoy", 150.0, 50.0)
    bare(p, dateline, "buoy", 160.0, 50.0)

    # No georeferencing: only a recorded position puts a label on the
    # ground, and (0, 0) is "nowhere" there.
    plain = p.add_image("D:\\pictures\\holiday snap.png", "holiday snap",
                        "", 800, 600)
    bare(p, plain, "buoy", 400.0, 300.0)
    bare(p, plain, "buoy", 401.0, 300.0, lat=0.0, lon=0.0)
    bare(p, plain, "buoy", 402.0, 300.0, lat=-0.0, lon=0.0)
    bare(p, plain, "vessel", 403.0, 300.0, lat=12.5, lon=-45.25)
    bare(p, plain, "vessel", 404.0, 300.0, lat=0.0, lon=1e-9)

    # A transform with no CRS says nothing about the ground either.
    half = p.add_image("D:/pictures/half.tif", "half", "pictures", 100, 100)
    half.affine_coeffs = [1.0, 0.0, 0.0, 0.0, -1.0, 100.0]
    bare(p, half, "buoy", 5.0, 5.0)
    bare(p, half, "buoy", 6.0, 5.0, lat=0.0, lon=0.0)
    bare(p, half, "rock & <reef>", 7.0, 5.0, lat=-33.5, lon=151.25)

    p.add_image("D:/survey/north/tile_015.tif", "tile_015", "survey/north",
                4096, 3072)
    return p


def numbers() -> L.LabelProject:
    """Numbers on the edge of a rounding, written to two, one and eight
    places."""
    p = L.LabelProject()
    p.classes = ["mark"]
    image = p.add_image("D:/numbers/grid.tif", "grid", "numbers", 100, 100)
    pixels = [0.125, 0.375, 2.675, 1.005, -0.004, -0.0, 0.0, -12.345,
              1000000000000000.5, 1e22, 1234567.005, 0.994999, 0.995,
              99.995, 5e-324]
    lengths = [0.005, 0.015, 0.025, 1e-7, 1e22, 12.345, 0.0, 100.0]
    headings = [0.25, 0.35, 0.45, 0.05, 359.95, 359.949, 0.0, 45.05, 90.0]
    places = [(12.000000005, -0.000000005), (0.000000005, 0.000000015),
              (89.999999995, -179.999999995), (-0.000000004, 0.000000004),
              (1e-9, -1e-9), (45.123456785, 7.123456775),
              (-45.0, 180.0), (90.0, -180.0), (0.1, 0.2)]
    for i, x in enumerate(pixels):
        lat, lon = places[i % len(places)]
        label = bare(p, image, "mark", x, pixels[-1 - i], lat=lat, lon=lon,
                     confidence=i % 6)
        label.length_m = lengths[i % len(lengths)]
        if i % 3:
            label.width_m = lengths[(i + 3) % len(lengths)]
        label.orientation_deg = headings[i % len(headings)]
    return p


def unsorted() -> L.LabelProject:
    """Labels stored out of id order: the placemarks go by id, the styles
    by the order the classes are met in."""
    p = L.LabelProject()
    p.classes = ["listed"]
    first = p.add_image("D:/unsorted/first.tif", "first", "unsorted", 4096,
                        3072, **UTM)
    for i, class_name in enumerate(["zulu", "listed", "alpha", "zulu",
                                    "mike", "alpha"]):
        label = placed(p, first, "listed", 100.0 * i, 50.0)
        label.class_name = class_name
    first.labels.reverse()
    second = p.add_image("D:/unsorted/second.tif", "second", "unsorted",
                         300, 200, **DEGREES)
    for i, class_name in enumerate(["mike", "november", "alpha"]):
        label = placed(p, second, "listed", 10.0 * i, 20.0)
        label.class_name = class_name
    second.labels.insert(0, second.labels.pop())
    return p


def empty() -> L.LabelProject:
    p = L.LabelProject()
    p.classes = ["vessel", "buoy"]
    return p


PROJECTS = {"survey": survey(), "numbers": numbers(), "unsorted": unsorted(),
            "empty": empty(), "bare": L.LabelProject()}
for name, project in PROJECTS.items():
    project.save(OUT / f"{name}.geolabel")

# -- the exports ---------------------------------------------

SURVEY_COLOURS = {"vessel": "#ff0000", "buoy": "#00FF7f",
                  "rock & <reef>": "#123", "船": "#0a141e",
                  'wreck "old"': "12AbCd", "not a class": "#000000"}
EXPORTS = [
    # case, project, the Document's name, the colours
    ("survey", "survey", "Spring survey", SURVEY_COLOURS),
    ("survey_plain", "survey", None, None),
    ("survey_named_oddly", "survey",
     'Survey <1> & "two"' + chr(1) + "\ttab\nline 'three'", {}),
    ("numbers", "numbers", "numbers", {"mark": "#abcdef"}),
    ("unsorted", "unsorted", "unsorted", {"zulu": "#010203",
                                           "listed": "#040506"}),
    ("empty", "empty", "", {"buoy": "#0000ff"}),
    ("empty_name_cleaned_away", "empty", chr(1) + chr(2), None),
    ("bare", "bare", None, None),
]
cases = []
for case, project_name, name, colours in EXPORTS:
    project = L.LabelProject.load(OUT / f"{project_name}.geolabel")
    report = K.write_kml(OUT / f"{case}.kml", project, colours, name=name)
    cases.append({"case": case, "project": project_name, "name": name,
                  "colours": colours, "written": report.written,
                  "no_ground": report.no_ground, "rejected": report.rejected,
                  "classes": [[k, v] for k, v in report.classes.items()],
                  "summary": report.summary()})

# -- kml_colour ---------------------------------------------

COLOURS = [
    None, "", "#", "###", "#ff0000", "#00FF7f", "FF8800", "#FF8800", "abc",
    "#abc", "#12345g", "##00ff00", "#0x1f2e", "0X12AB", "+12345", "-0x1f2",
    "+0x1f2", " 1234 ", "1_2_3a", "_12345", "12345_", "1__234", "0x_1f2",
    "0x__12", "0x12_3", "0x    ", "0b1101", "0o1234", "1e5f2a", "１２３４５６",
    "٠١٢٣٤٥", "#ｆｆ００００", "ＡＢＣＤＥＦ", chr(0xA0) + "1234" + chr(0xA0),
    chr(0x1C) + "12345", chr(0x2003) + "abcd" + chr(0x3000), "12 345",
    "123456789", "#1234567", "ÀBCDEF", "abcdef\n", "\tabcde", "      ",
    "+_1234", "+ 1234", "++1234", "-12345", "12345-", "0x1234", "0x123",
    "x12345", "ABCDEF", "abcdef", "AbCdEf", "#A1B2C3", "gggggg", "12.456",
    "1,2345", "#" + chr(0) + "12345", "12345" + chr(0), "é12345", "𝟙𝟚𝟛𝟜𝟝𝟞",
    "१२३४५६", "a१b२c३", "0x१२३४", "0x" + chr(0x1C) + "123",
]
colours = [{"rgb": rgb, "kml": K.kml_colour(rgb)} for rgb in COLOURS]

# -- the file name of an image path ---------------------------------

PATHS = [
    "D:/survey/north/tile_014.tif", "D:\\survey\\north\\tile.tif",
    "tile.tif", "", ".", "..", "/", "//", "///", "////", "a/", "a//b/",
    "a/./b", "a/b/.", "a/b/..", "./", "./a", ".a", "a/.b", "...", "a/...",
    "C:", "C:/", "C:file.tif", "C:/dir/file.tif", "c:\\dir\\file", "C:a/b",
    "C:/a/b/", "C:.", "C:./f", "C:/./.", "C:..", "//server/share",
    "//server/share/", "//server/share/file.tif",
    "//server/share/dir/file.tif", "//server", "//server/",
    "//server//share/x", "///server/share/x", "////x/y/z",
    "\\\\server\\share\\file.tif", "/\\server/share/f",
    "//?/C:/dir/file.tif", "//?/C:", "//?/C:/", "//?/c:file",
    "//?/UNC/server/share/file.tif", "//?/unc/server/share/dir/f",
    "//?/UNC/", "//?/UNC/server", "//?/UNC/server/share",
    "//?/UNC/server/share/", "//?/", "//?/x", "//?/x/y", "//?/x/y/z",
    "//?", "//./pipe/name", "//./pipe", "//./C:/x", "//a/b/c/./d/",
    "//a/b/.", "//a/b/..", "//a/b/c/..", "/abs/unix/file.tif", "/file",
    "é:/x/y.tif", "船:/x", "船:x", "\U0001F6A2:/x", "ab:/x/y", "a:b:c",
    "1:/x", ":/x", ":", "::", "a:", "a::", "dir/file.tif:stream",
    "dir.with.dots/file.tar.gz", "  spaced / name .tif ", "con", "x:y/z",
    "x/C:", "x/C:/y", "/C:/y", "/C:", "D:/survey/Åland/été.tif",
    "D:/a/b.tif/", "D:/a/b.tif//", "D:/a/b.tif/.", "D:/a/b.tif/./",
    "D://a//b.tif", "D:a", "D:/", "D:\\", "D:\\.\\a.tif", "~/x", "~",
    "a\\b/c\\d", "tab\tname.tif", "new\nline.tif", "D:/dir/ ", "D:/dir/. ",
    "D:/dir/.. ", "D:/dir/.x.", "//server/share/.", "//server/share/..",
]
names = [{"path": path,
          "name": PurePath(str(path or "").replace("\\", "/")).name}
         for path in PATHS]

# -- KmlReport.summary ---------------------------------------------

REPORTS = [
    (0, 0, 0, []), (1, 0, 0, [("vessel", 1)]), (2, 0, 0, [("vessel", 2)]),
    (5, 1, 1, [("vessel", 1), ("rock", 2), ("barge", 2)]),
    (6, 0, 2, [("b", 2), ("a", 2), ("c", 2)]),
    (3, 4, 0, [("Zulu", 1), ("alpha", 1), ("Alpha", 1)]),
    (4, 0, 0, [("über", 1), ("zebra", 1), ("船", 1), ("éclair", 1)]),
    (0, 3, 0, []), (0, 0, 7, []), (0, 1, 1, []),
    (12, 10, 11, [("ten", 10), ("two", 2)]),
    (1, 1, 1, [("a, b", 1)]), (3, 0, 0, [("", 1), (" ", 2)]),
    (1000001, 2000000, 3000000, [("many", 1000001)]),
]
summaries = []
for written, no_ground, rejected, classes in REPORTS:
    report = K.KmlReport(written, no_ground, rejected, Counter(dict(classes)))
    summaries.append({"written": written, "no_ground": no_ground,
                      "rejected": rejected,
                      "classes": [list(pair) for pair in classes],
                      "summary": report.summary()})

(OUT / "cases.json").write_text(
    json.dumps({"created": CREATED, "app_version": K.app_version(),
                "extension": K.EXTENSION, "cases": cases, "colours": colours,
                "names": names, "summaries": summaries},
               ensure_ascii=False, indent=1),
    encoding="utf-8", newline="\n")
for entry in cases:
    print(f"{entry['case']}: {entry['summary']}")
print(f"kml_export: {len(cases)} files, {len(colours)} colours, "
      f"{len(names)} paths, {len(summaries)} summaries")
