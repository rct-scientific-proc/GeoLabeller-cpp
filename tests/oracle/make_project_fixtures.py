"""Expected results for the C++ project model, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_project_fixtures.py

It writes tests/fixtures/project/. The files are committed, so a C++
test run needs no Python; run this again only when the Python app's file
format changes.

What it writes:
  written/*.geolabel      projects built through the Python API and saved
                          by LabelProject.save - what the C++ reader must
                          load, and its writer reproduce
  tolerant/*.json         files a script might write (numbers as text, ids
                          missing); *.expected.json beside each is the
                          Python app's load-and-save of it
  refused.json            files the Python app refuses, each with the
                          sentence it gives
  functions.json          canonical_path, pixel <-> ground, distances
  combined.geolabel       combine_projects(written/survey, written/second)
"""
import json
import os
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from affine import Affine                                   # noqa: E402
from rasterio.crs import CRS                                # noqa: E402

from app import labels as L                                 # noqa: E402
from app.display_settings import (                          # noqa: E402
    ChannelAdjust, DisplaySettings, Stretch, MODE_SINGLE, STRETCH_RANGE)

OUT = CPP / "tests" / "fixtures" / "project"
(OUT / "written").mkdir(parents=True, exist_ok=True)
(OUT / "tolerant").mkdir(parents=True, exist_ok=True)

# Fixed identifiers, so a regenerated fixture differs only when the format
# does.
_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids


def survey() -> L.LabelProject:
    """A project that uses every field the format has."""
    p = L.LabelProject()
    p.classes = ["vessel", "buoy", "Schiff \u00fcber 30 m", "\u8239"]
    p.descriptions = ["spring pass", "needs a second look"]
    p.mask_names = ["hull", "shadow"]

    utm = p.add_image("D:/survey/north/tile_014.tif", "tile_014",
                      "survey/north", 4096, 3072,
                      affine=Affine(0.31, 0.0, 583000.5, 0.0, -0.31,
                                    4507000.25),
                      crs=CRS.from_epsg(32618))
    a = p.add_label("vessel", 1024.5, 768.25, None, None, "tile_014",
                    "survey/north", utm.path, description="white hull")
    a.lat, a.lon = utm.pixel_to_latlon(a.pixel_x, a.pixel_y)
    a.length_m, a.width_m = 41.5, 8.0
    a.orientation_px_rad, a.orientation_deg = -2.356194490192345, 135.25
    a.confidence, a.review = 4, "accepted"
    a.attribution = {"created": {"by": "ruth", "at": "2026-11-01T10:00:00Z"},
                     "class": {"by": "ana", "at": "2026-11-02T09:30:00Z"}}
    a.masks = [{"name": "hull", "x0": 0, "y0": 0, "width": 4096,
                "height": 3072, "rle": "3145728,14,4082,14,9437310",
                "by": "ruth", "at": "2026-11-01T10:05:00Z"}]
    b = p.add_label("buoy", 10.0, 3000.0, None, None, "tile_014",
                    "survey/north", utm.path)
    b.lat, b.lon = utm.pixel_to_latlon(b.pixel_x, b.pixel_y)
    b.review = "rejected"
    # A label with no ground position of its own (from a script).
    p.add_label("vessel", 2000.0, 100.0, None, None, "tile_014",
                "survey/north", utm.path)

    rotated = p.add_image("D:/survey/north/rotated pass.tif", "rotated pass",
                          "survey/north", 640, 480,
                          affine=Affine(0.4, 0.3, 431200.0, 0.3, -0.4,
                                        4582100.0),
                          crs=CRS.from_epsg(32633))
    c = p.add_label("vessel", 320.0, 240.0, None, None, "rotated pass",
                    "survey/north", rotated.path)
    c.lat, c.lon = rotated.pixel_to_latlon(c.pixel_x, c.pixel_y)
    c.orientation_px_rad, c.orientation_deg = 0.5, 61.0
    c.orientation_derived = True

    # Linked: a and c are one object with a name.
    p.link_labels(a.id, c.id)
    p.set_group_id(a.id, "  HULL-77 ")

    degrees = p.add_image("D:/survey/\u00c5land/\u00e9t\u00e9.tif",
                          "\u00e9t\u00e9", "survey/\u00c5land", 300, 200,
                          affine=Affine(0.0001, 0.0, 12.4, 0.0, -0.0001, 41.8),
                          crs=CRS.from_epsg(4326))
    d = p.add_label("\u8239", 150.5, 99.5, None, None, degrees.name,
                    degrees.group, degrees.path,
                    description="caf\u00e9 \u2013 \u8239 \U0001F6A2")
    d.lat, d.lon = degrees.pixel_to_latlon(d.pixel_x, d.pixel_y)
    degrees.location = "Tyrrhenian Sea"

    # Written past 180 degrees: 179.99 to 180.01.
    dateline = p.add_image("D:/survey/dateline/fiji.tif", "fiji",
                           "survey/dateline", 200, 100,
                           affine=Affine(0.0001, 0.0, 179.99, 0.0, -0.0001,
                                         -17.0),
                           crs=CRS.from_epsg(4326))
    e = p.add_label("buoy", 150.0, 50.0, None, None, "fiji",
                    "survey/dateline", dateline.path)
    e.lat, e.lon = dateline.pixel_to_latlon(e.pixel_x, e.pixel_y)

    # No EPSG code: the WKT is kept.
    local = CRS.from_proj4(
        "+proj=tmerc +lat_0=41 +lon_0=-74 +k=0.9999 +x_0=1000 +y_0=2000 "
        "+ellps=GRS80 +units=m +no_defs")
    odd = p.add_image("D:/survey/local/grid.tif", "grid", "survey/local",
                      1000, 1000, affine=Affine(0.5, 0.0, 800.0, 0.0, -0.5,
                                                2600.0), crs=local)
    f = p.add_label("vessel", 500.0, 500.0, None, None, "grid",
                    "survey/local", odd.path)
    f.lat, f.lon = odd.pixel_to_latlon(f.pixel_x, f.pixel_y)

    # State plane in feet.
    feet = p.add_image("D:/survey/harbour/nyc.tif", "nyc", "survey/harbour",
                       400, 300, affine=Affine(0.5, 0.0, 980000.0, 0.0, -0.5,
                                               200000.0),
                       crs=CRS.from_epsg(2263))
    g = p.add_label("vessel", 200.0, 150.0, None, None, "nyc",
                    "survey/harbour", feet.path)
    g.lat, g.lon = feet.pixel_to_latlon(g.pixel_x, g.pixel_y)

    # No georeferencing: pixel positions only.
    plain = p.add_image("D:/pictures/sonar_0001.tif", "sonar_0001",
                        "pictures", 800, 600)
    p.add_label("buoy", 400.0, 300.0, None, None, "sonar_0001", "pictures",
                plain.path)

    # No labels, flagged; a custom reader; a size not known yet.
    empty = p.add_image("D:/survey/north/tile_015.tif", "tile_015",
                        "survey/north", 4096, 3072,
                        affine=Affine(0.31, 0.0, 584270.26, 0.0, -0.31,
                                      4507000.25),
                        crs=CRS.from_epsg(32618))
    empty.hard_negative_source = True
    p.add_image("D:/survey/custom/frame.h5", "frame", "survey/custom", 512,
                512, reader={"h5": "custom_hdf5"})
    p.add_image("D:/survey/custom/unknown.tif", "unknown", "survey/custom")

    p.add_waypoint(40.7536, -73.9832)
    p.add_waypoint(-17.0005, 179.9999, "  Fiji mooring ")
    p.add_waypoint(41.79, 12.41, "\u00c5 \u2013 anchorage")

    p.display_settings = {
        "survey/north": DisplaySettings().with_channel(
            0, ChannelAdjust(12, -30, 1.25)).with_channel(
            2, ChannelAdjust(0, 0, 1.0, True)),
        "survey": DisplaySettings(bands=(4, 3, 2)).with_stretch(
            Stretch(STRETCH_RANGE, 0.0, 1.0)),
        "pictures": DisplaySettings(mode=MODE_SINGLE, band=2).with_channel(
            0, ChannelAdjust(-5, 40, 0.8)).with_palette(False),
        "survey/local": DisplaySettings().with_stretch(Stretch(low=0.5,
                                                               high=99.5)),
    }
    # Train / validate / test by group (5.4): given out of order, a group
    # under a set that is in none, and a name past ASCII, which sorts last.
    p.group_splits = {"survey/north": "validate", "pictures": "test",
                      "\u00c5land/pass": "test", "survey": "train",
                      "survey/custom": "none"}
    return p


def second() -> L.LabelProject:
    """Another annotator's project, sharing one image with the survey."""
    p = L.LabelProject()
    p.classes = ["buoy", "wreck"]
    p.descriptions = ["spring pass", "autumn pass"]
    p.mask_names = ["shadow", "wake"]
    utm = p.add_image("D:\\survey\\north\\tile_014.tif", "tile_014",
                      "survey/north", 4096, 3072,
                      affine=Affine(0.31, 0.0, 583000.5, 0.0, -0.31,
                                    4507000.25),
                      crs=CRS.from_epsg(32618))
    a = p.add_label("wreck", 3000.0, 2000.0, None, None, "tile_014",
                    "survey/north", utm.path)
    a.lat, a.lon = utm.pixel_to_latlon(a.pixel_x, a.pixel_y)
    utm.location = "Hudson"
    utm.hard_negative_source = False
    other = p.add_image("D:/survey/south/tile_200.tif", "tile_200",
                        "survey/south", 2048, 2048,
                        affine=Affine(0.5, 0.0, 500000.0, 0.0, -0.5,
                                      4400000.0),
                        crs=CRS.from_epsg(32618))
    b = p.add_label("buoy", 100.0, 200.0, None, None, "tile_200",
                    "survey/south", other.path)
    b.lat, b.lon = other.pixel_to_latlon(b.pixel_x, b.pixel_y)
    c = p.add_label("buoy", 300.0, 400.0, None, None, "tile_200",
                    "survey/south", other.path)
    c.lat, c.lon = other.pixel_to_latlon(c.pixel_x, c.pixel_y)
    p.link_labels(b.id, c.id)
    p.add_waypoint(40.0, -74.0)
    p.display_settings = {"survey/south": DisplaySettings(bands=(3, 2, 1)),
                          "survey": DisplaySettings(mode=MODE_SINGLE, band=1)}
    # Combined with the survey: its "survey" wins, this "survey/south" and
    # "wrecks" fill in.
    p.group_splits = {"survey": "test", "survey/south": "train",
                      "wrecks": "validate"}
    return p


def empty() -> L.LabelProject:
    return L.LabelProject()


written = {"survey": survey(), "second": second(), "empty": empty()}
for name, project in written.items():
    project.save(OUT / "written" / f"{name}.geolabel")

combined = L.combine_projects(L.LabelProject.load(OUT / "written" / "survey.geolabel"),
                              L.LabelProject.load(OUT / "written" / "second.geolabel"))
combined.save(OUT / "combined.geolabel")

# -- files a script might write --------------------------------------------------

IMAGE = {"path": "D:/gt/a.tif", "name": "a", "group": "gt",
         "original_width": 1000, "original_height": 500,
         "affine_coeffs": [0.5, 0.0, 500000.0, 0.0, -0.5, 4649776.0],
         "crs_epsg": 32633}


def project_with(label: dict, image: dict | None = None, **top) -> dict:
    return {"version": "5.4", "classes": ["vessel"],
            "images": [{**IMAGE, **(image or {}), "labels": [label]}],
            **top}


GOOD = {"id": 1, "class_name": "vessel", "pixel_x": 0.25, "pixel_y": 0.5,
        "lon": 15.0, "lat": 41.99, "unique_id": "u-1", "object_id": "o-1"}

tolerant = {
    "numbers_as_text": project_with(
        {**GOOD, "id": "7", "pixel_x": "0.25", "pixel_y": "0.5",
         "lon": "15.0", "lat": "41.99", "length_m": "12.5", "width_m": 3,
         "orientation_deg": "90", "description": 5, "group_id": 12.5}),
    "whole_numbers": project_with(
        {**GOOD, "pixel_x": 0, "pixel_y": 1, "lon": 15, "lat": 42},
        image={"original_width": 1000.0, "original_height": "500",
               "affine_coeffs": [1, 0, 500000, 0, -1, 4649776],
               "crs_epsg": "32633"}),
    "no_ground": project_with(
        {**GOOD, "lon": None, "lat": None}),
    "latitude_off_the_globe": project_with({**GOOD, "lat": 123.0}),
    "ids_missing": project_with(
        {"id": 3, "class_name": "vessel", "pixel_x": 0.1, "pixel_y": 0.2,
         "lon": 15.0, "lat": 41.99}),
    "ratings_not_ratings": project_with(
        {**GOOD, "confidence": 6, "review": "maybe",
         "orientation_derived": 1, "attribution": {
             "created": {"by": "  ruth \n hall ", "at": "2026-01-01T00:00:00Z"},
             "class": {"by": ""}, "size": "nobody", "review": {"by": "ana"}}}),
    "stale_counters": project_with(
        {**GOOD, "id": 41}, _next_id=3,
        waypoints=[{"id": 9, "name": "nine", "lat": 1.5, "lon": 2.5}]),
    "group_names_disagree": {
        "version": "5.4", "classes": ["vessel"],
        "images": [{**IMAGE, "labels": [
            {**GOOD, "id": 2, "unique_id": "u-2", "group_id": ""},
            {**GOOD, "id": 5, "unique_id": "u-5", "group_id": "second"},
            {**GOOD, "id": 3, "unique_id": "u-3", "group_id": "first"}]}]},
    "duplicate_image_entries": {
        "version": "5.4", "classes": ["vessel"],
        "images": [
            {**IMAGE, "path": "D:/gt/a.tif", "labels": [GOOD],
             "affine_coeffs": None, "crs_epsg": None},
            {**IMAGE, "path": "D:\\gt\\.\\a.tif", "location": "there",
             "hard_negative_source": True,
             "labels": [{**GOOD, "id": 2, "unique_id": "u-2"}]}]},
    "legacy_mask_runs": project_with(
        {**GOOD, "masks": [{"name": 7, "x0": 0, "y0": 0, "width": 1000.0,
                            "height": "500", "rle": [499000, 10, 990]}]}),
    "odd_display_settings": project_with(
        GOOD, display_settings={
            "a": {"mode": "single", "band": "3", "channels": [
                {"brightness": 250, "contrast": "-30.4", "gamma": 9,
                 "hidden": True}]},
            "b": {"mode": "nonsense", "bands": [5, "4", 0],
                  "channels": [{"gamma": 1.234}, 7],
                  "stretch": {"kind": "percentile", "low": 5.55, "high": 250},
                  "palette": 0},
            "c": {"stretch": {"kind": "range", "low": 5, "high": 1}},
            "d": 12}),
    "presets_as_numbers": project_with(GOOD, descriptions=["a", 5, 2.5],
                                       mask_names=["hull", 3]),
    # Only the four words say anything; every other entry is left out.
    "odd_group_splits": project_with(
        GOOD, group_splits={
            "z/y": "test", "a": "train", "b": "Train", "c": 3, "d": None,
            "e": "none", "f": ["test"], "g": "", "h": "validate",
            "i": {"set": "train"}, "j": True, "k": "holdout"}),
    "group_splits_not_an_object": project_with(GOOD, group_splits=["a"]),
    # The format before group_splits: read as it is, saved as the current.
    "format_5_3": {**project_with(GOOD), "version": "5.3"},
}
for name, data in tolerant.items():
    source = OUT / "tolerant" / f"{name}.json"
    source.write_text(json.dumps(data, indent=2), encoding="utf-8")
    L.LabelProject.load(source).save(
        OUT / "tolerant" / f"{name}.expected.json")

# -- files that are refused --------------------------------------------------------

refused_cases = {
    "not an object": [1, 2, 3],
    "class as an index": project_with({**GOOD, "class_name": 2}),
    "id is text that is no number": project_with({**GOOD, "id": "seven"}),
    "id missing": project_with({k: v for k, v in GOOD.items() if k != "id"}),
    "pixel is null": project_with({**GOOD, "pixel_x": None}),
    "pixel is a bool": project_with({**GOOD, "pixel_y": True}),
    "pixel is a list": project_with({**GOOD, "pixel_x": [1]}),
    "masks not a list": project_with({**GOOD, "masks": "hull"}),
    "mask rle a number": project_with(
        {**GOOD, "masks": [{"name": "hull", "x0": 0, "y0": 0, "width": 1000,
                            "height": 500, "rle": 5}]}),
    "label not an object": {"version": "5.4", "classes": [],
                            "images": [{**IMAGE, "labels": ["label"]}]},
    "image path missing": {"version": "5.4", "classes": [], "images": [
        {"name": "a", "labels": []}]},
    "image name null": {"version": "5.4", "classes": [], "images": [
        {"path": "D:/a.tif", "name": None, "labels": []}]},
    "affine too short": {"version": "5.4", "classes": [], "images": [
        {**IMAGE, "affine_coeffs": [1, 2, 3], "labels": []}]},
    "affine holds text": {"version": "5.4", "classes": [], "images": [
        {**IMAGE, "affine_coeffs": [1, 0, "x", 0, 1, 0], "labels": []}]},
    "width is a fraction": {"version": "5.4", "classes": [], "images": [
        {**IMAGE, "original_width": 10.5, "labels": []}]},
    "labels not a list": {"version": "5.4", "classes": [], "images": [
        {**IMAGE, "labels": {"a": 1}}]},
    "class name a number": {"version": "5.4", "classes": ["a", 2],
                            "images": []},
    "classes not a list": {"version": "5.4", "classes": "vessel",
                           "images": []},
    "waypoint off the globe": {"version": "5.4", "classes": [], "images": [],
                               "waypoints": [{"id": 1, "name": "x",
                                              "lat": 91.0, "lon": 0.0}]},
    "waypoint latitude text": {"version": "5.4", "classes": [], "images": [],
                               "waypoints": [{"id": 1, "name": "x",
                                              "lat": "north", "lon": 0.0}]},
    "version a number": {"version": 5.4, "classes": [], "images": []},
    "next id is text": {"version": "5.4", "classes": [], "images": [],
                        "_next_id": "soon"},
}
refused = []
for name, data in refused_cases.items():
    source = Path(tempfile.mkdtemp()) / "refused.json"
    source.write_text(json.dumps(data), encoding="utf-8")
    try:
        L.LabelProject.load(source)
    except L.ProjectFileError as error:
        refused.append({"name": name, "file": data, "sentence": str(error)})
    else:
        raise SystemExit(f"the Python app loaded {name!r}; not a refusal")
(OUT / "refused.json").write_text(
    json.dumps(refused, indent=2, ensure_ascii=False), encoding="utf-8")

# -- functions --------------------------------------------------------------------------

paths = [
    "C:/dir/a.tif", "C:\\dir\\a.tif", "C:\\dir\\sub\\..\\a.tif",
    "C:/dir//double/./a.tif", "C:/dir/", "C:/", "C:", "C:a.tif",
    "c:/Dir/A.TIF", "relative/path/a.tif", "./a.tif", "../up/a.tif",
    "a/../../b.tif", "/rooted/a.tif", "/rooted/../../a.tif",
    "\\\\server\\share\\dir\\a.tif", "//server/share/dir/../a.tif",
    "\\\\server\\share", "\\\\?\\C:\\long\\a.tif", "D:/\u00c5land/\u00e9t\u00e9.tif",
    "D:/with space/a b.tif", "a.tif", ".", "..", "C:/dir/a.tif/",
    "C:\\dir\\.\\.\\a.tif", "C:/a/b/c/../../d.tif", "",
]
functions = {"canonical_path": [[p, L.canonical_path(p)] for p in paths]}

survey_loaded = L.LabelProject.load(OUT / "written" / "survey.geolabel")
ground = []
for image in survey_loaded.images.values():
    w = image.original_width or 100
    h = image.original_height or 100
    samples = []
    for px, py in [(0.0, 0.0), (w, 0.0), (w / 2, h / 2), (w - 0.5, h - 0.25),
                   (-10.0, h + 10.0), (w * 0.9, h * 0.1)]:
        place = image.pixel_to_latlon(px, py)
        back = None if place is None else image.latlon_to_pixel(*place)
        samples.append({"pixel": [px, py],
                        "latlon": None if place is None else list(place),
                        "back": None if back is None else list(back)})
    ground.append({"path": image.path, "samples": samples})
functions["ground"] = ground

pairs = [(41.0, -74.0, 41.0, -73.0), (0.0, 0.0, 0.0, 1.0),
         (60.0, 10.0, 60.001, 10.002), (-17.0, 179.99, -17.0, -179.99),
         (89.9, 0.0, 89.9, 180.0), (40.7536, -73.9832, 40.7536, -73.9832),
         (10.0, 20.0, -30.0, 140.0)]
functions["geodesic"] = []
for lat1, lon1, lat2, lon2 in pairs:
    forward, back, distance = L.GEOD.inv(lon1, lat1, lon2, lat2)
    functions["geodesic"].append({
        "from": [lat1, lon1], "to": [lat2, lon2],
        "distance": L.geodesic_distance(lat1, lon1, lat2, lon2),
        "azimuth": forward, "back_azimuth": back})
(OUT / "functions.json").write_text(json.dumps(functions, indent=2),
                                    encoding="utf-8")

print("written:", sorted(written), "| tolerant:", len(tolerant),
      "| refused:", len(refused), "| paths:", len(paths))
