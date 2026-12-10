"""Synthetic imagery for the How-To's pictures (and for looking at the C++
window by hand).

One made-up harbour, seen on four passes that overlap: three with vessels,
barges and buoys at the same places on the ground, one of open water. The
third pass is stored turned (a rotated geotransform), so the map draws it
north-up and Waterfall draws it as stored. Beside the harbour: a 16-bit
single-band radar scene, a paletted land-cover chart in latitude and
longitude, and a picture with no georeferencing. Apart from them, in a
folder of its own (``make_moorings``): a field of moorings, small boats and
buoys a square each, for the pictures of Suggest Confidence Ratings; and
(``make_outer``) two images of the outer moorings, the same boats and buoys
scattered and unlabelled, for the pictures of Find Objects.

    python make_demo.py <folder>

writes <folder>/harbour/pass_1.tif ... and prints where each object is on
each image (column, row). ``make(folder)`` returns the same as a dict, for
the guide's builder: it clicks on the objects by those pixels.

Nothing here is real imagery; every pixel is drawn by this script.
"""
import json
import sys
import warnings
from pathlib import Path

import numpy as np
import rasterio
from rasterio.crs import CRS
from rasterio.errors import NotGeoreferencedWarning
from rasterio.transform import Affine, from_origin

UTM = CRS.from_epsg(32618)
# The scene's top-left corner on the ground (UTM 18N), one metre a pixel.
SCENE_EAST = 583000.0
SCENE_NORTH = 4507400.0
SCENE_W = 2300
SCENE_H = 1600

# The objects of the scene: name, class, centre (x, y) in scene pixels,
# length, beam, hull colour.
OBJECTS = [
    ("ferry", "vessel", 700, 650, 120, 28, (0.80, 0.22, 0.16)),
    ("coaster", "vessel", 520, 330, 140, 30, (0.22, 0.22, 0.27)),
    ("trawler", "vessel", 1010, 520, 70, 20, (0.88, 0.82, 0.32)),
    ("tanker", "vessel", 1360, 260, 170, 34, (0.55, 0.16, 0.14)),
    ("launch", "vessel", 930, 1120, 56, 16, (0.92, 0.92, 0.90)),
    ("lighter", "barge", 300, 820, 110, 36, (0.30, 0.42, 0.30)),
    ("hopper", "barge", 1150, 760, 96, 34, (0.42, 0.36, 0.30)),
    ("fairway", "buoy", 860, 420, 10, 10, (0.95, 0.75, 0.10)),
    ("north cardinal", "buoy", 440, 560, 10, 10, (0.95, 0.20, 0.15)),
]

# The passes: name, the scene pixel its first stored pixel shows, size,
# and the turn of its stored rows against the scene (degrees, clockwise).
PASSES = [
    ("pass_1", 0, 150, 1200, 900, 0.0),
    ("pass_2", 320, 0, 1200, 900, 0.0),
    ("pass_3", 345, 330, 1100, 820, 24.0),
    ("pass_4", 1500, 520, 800, 900, 0.0),    # open water, nothing in it
]


def smooth_noise(h, w, cell, rng):
    coarse = rng.random((h // cell + 2, w // cell + 2))
    ys = np.linspace(0, coarse.shape[0] - 1.001, h)
    xs = np.linspace(0, coarse.shape[1] - 1.001, w)
    y0 = ys.astype(int)
    x0 = xs.astype(int)
    fy = (ys - y0)[:, None]
    fx = (xs - x0)[None, :]
    a = coarse[y0][:, x0]
    b = coarse[y0][:, x0 + 1]
    c = coarse[y0 + 1][:, x0]
    d = coarse[y0 + 1][:, x0 + 1]
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def harbour_scene(rng):
    """The whole harbour, float RGB in 0..1, (3, SCENE_H, SCENE_W)."""
    h, w = SCENE_H, SCENE_W
    water = smooth_noise(h, w, 110, rng) * 0.22 + smooth_noise(h, w, 11, rng) * 0.07
    img = np.zeros((3, h, w), dtype=np.float32)
    img[0] = 0.09 + water * 0.5
    img[1] = 0.21 + water * 0.7
    img[2] = 0.33 + water
    # A quay along the top, with sheds, and a mole running out from it.
    quay = 130
    ground = 0.55 + smooth_noise(quay, w, 20, rng)[None] * 0.18
    img[:, :quay, :] = ground
    for x in range(60, w - 160, 190):
        img[:, 22:quay - 30, x:x + 120] = np.array([0.72, 0.70, 0.66])[:, None, None]
        img[:, 27:quay - 35, x + 5:x + 115] = np.array([0.46, 0.31, 0.26])[:, None, None]
    img[:, quay:quay + 330, 1660:1700] = 0.58
    for (_name, kind, cx, cy, length, beam, colour) in OBJECTS:
        if kind == "buoy":
            yy, xx = np.ogrid[-8:9, -8:9]
            disc = (xx * xx + yy * yy) <= 30
            patch = img[:, cy - 8:cy + 9, cx - 8:cx + 9]
            for band in range(3):
                patch[band][disc] = colour[band]
            continue
        y0, y1 = cy - beam // 2, cy + beam // 2
        x0, x1 = cx - length // 2, cx + length // 2
        img[:, y0:y1, x0:x1] = np.array(colour)[:, None, None]
        if kind == "vessel":
            # A pointed bow (west: its tip at the middle of the beam), a pale
            # deckhouse, and a wake behind.
            for k in range(beam // 2):
                img[:, y0 + k, x0 - (k + 1):x0] = np.array(colour)[:, None]
                img[:, y1 - 1 - k, x0 - (k + 1):x0] = np.array(colour)[:, None]
            img[:, y0 + 4:y1 - 4, x0 + length // 2:x0 + length * 4 // 5] = 0.9
            for k in range(1, 70):
                if x1 + k < w:
                    img[:, cy - 1:cy + 2, x1 + k] += 0.22 * (1 - k / 70)
        else:
            # A barge: square ends and an open hold.
            img[:, y0 + 5:y1 - 5, x0 + 8:x1 - 8] *= 0.55
    return np.clip(img, 0.0, 1.0)


def pass_transform(x0, y0, turn_deg):
    """Stored pixel (column, row) -> ground, for a pass whose first pixel
    shows scene pixel (x0, y0) and whose rows are turned ``turn_deg``."""
    to_ground = from_origin(SCENE_EAST, SCENE_NORTH, 1.0, 1.0)
    return to_ground * Affine.translation(x0, y0) * Affine.rotation(turn_deg)


def scene_to_pass(x0, y0, turn_deg, sx, sy):
    """A scene pixel as a (column, row) of the pass."""
    inverse = ~(Affine.translation(x0, y0) * Affine.rotation(turn_deg))
    return inverse * (sx, sy)


def cut_pass(scene, x0, y0, width, height, turn_deg, rng):
    """The pass's stored pixels, cut from the scene (nearest pixel)."""
    cols, rows = np.meshgrid(np.arange(width) + 0.5, np.arange(height) + 0.5)
    place = Affine.translation(x0, y0) * Affine.rotation(turn_deg)
    sx = place.a * cols + place.b * rows + place.c
    sy = place.d * cols + place.e * rows + place.f
    inside = (sx >= 0) & (sx < SCENE_W) & (sy >= 0) & (sy < SCENE_H)
    xi = np.clip(sx.astype(int), 0, SCENE_W - 1)
    yi = np.clip(sy.astype(int), 0, SCENE_H - 1)
    data = scene[:, yi, xi].copy()
    # Each pass has its own light. No noise from pixel to pixel: the
    # guide's pictures are kept small by imagery that compresses well.
    data *= 0.92 + 0.16 * rng.random()
    data[:, ~inside] = 0.0
    return np.clip(data * 255, 0, 255).astype(np.uint8)


def make(out) -> dict:
    """Write the imagery under ``out``. Returns
    {"objects": {image name: {object name: {"class", "x", "y"}}},
     "images": {image name: path}}."""
    out = Path(out)
    rng = np.random.default_rng(7)
    scene = harbour_scene(rng)
    manifest = {"objects": {}, "images": {}}

    passes = out / "harbour"
    passes.mkdir(parents=True, exist_ok=True)
    for index, (name, x0, y0, width, height, turn) in enumerate(PASSES):
        data = cut_pass(scene, x0, y0, width, height, turn,
                        np.random.default_rng(100 + index))
        path = passes / f"{name}.tif"
        with rasterio.open(path, "w", driver="GTiff", width=width,
                           height=height, count=3, dtype="uint8", crs=UTM,
                           transform=pass_transform(x0, y0, turn), tiled=True,
                           blockxsize=256, blockysize=256,
                           compress="deflate") as dst:
            dst.write(data)
        manifest["images"][name] = str(path)
        here = {}
        for (object_name, kind, cx, cy, length, _beam, _colour) in OBJECTS:
            column, row = scene_to_pass(x0, y0, turn, cx, cy)
            margin = length / 2 + 12
            if (margin <= column < width - margin and
                    margin <= row < height - margin):
                here[object_name] = {"class": kind, "x": round(column, 1),
                                     "y": round(row, 1)}
        manifest["objects"][name] = here

    # A 16-bit single-band scene with a few bright returns, east of the
    # harbour.
    radar = out / "radar"
    radar.mkdir(exist_ok=True)
    h, w = 800, 800
    speckle = rng.gamma(4.0, 300.0, (h, w))
    speckle[:, :260] *= 2.2
    returns = {"return 1": (400, 300), "return 2": (520, 610),
               "return 3": (650, 180)}
    for (cx, cy) in returns.values():
        speckle[cy - 4:cy + 5, cx - 12:cx + 13] += 20000
    path = radar / "scene_hh.tif"
    with rasterio.open(path, "w", driver="GTiff", width=w, height=h, count=1,
                       dtype="uint16", crs=UTM,
                       transform=from_origin(585600, 4507300, 2.0, 2.0),
                       tiled=True, blockxsize=256, blockysize=256) as dst:
        dst.write(np.clip(speckle, 0, 65535).astype(np.uint16), 1)
    manifest["images"]["scene_hh"] = str(path)
    manifest["objects"]["scene_hh"] = {
        name: {"class": "vessel", "x": cx, "y": cy}
        for name, (cx, cy) in returns.items()}

    # A paletted raster in latitude and longitude, over the harbour's shore.
    chart = out / "chart"
    chart.mkdir(exist_ok=True)
    h, w = 500, 700
    cover = (smooth_noise(h, w, 60, rng) * 5).astype(np.uint8)
    path = chart / "landcover.tif"
    with rasterio.open(path, "w", driver="GTiff", width=w, height=h, count=1,
                       dtype="uint8", crs=CRS.from_epsg(4326),
                       transform=from_origin(-74.020, 40.730, 0.00003, 0.00003),
                       photometric="palette") as dst:
        dst.write(cover, 1)
        dst.write_colormap(1, {0: (20, 60, 130, 255), 1: (60, 130, 190, 255),
                               2: (210, 200, 150, 255), 3: (90, 160, 80, 255),
                               4: (40, 100, 50, 255), 5: (150, 150, 150, 255)})
    manifest["images"]["landcover"] = str(path)

    # A picture with no georeferencing: a corner of the same harbour.
    plain = out / "plain"
    plain.mkdir(exist_ok=True)
    photo = cut_pass(scene, 380, 180, 640, 480, 0.0, np.random.default_rng(55))
    path = plain / "photo.tif"
    with warnings.catch_warnings():
        # rasterio warns that the file has no georeferencing: the point of
        # it.
        warnings.simplefilter("ignore", NotGeoreferencedWarning)
        with rasterio.open(path, "w", driver="GTiff", width=640, height=480,
                           count=3, dtype="uint8") as dst:
            dst.write(photo)
    manifest["images"]["photo"] = str(path)
    manifest["objects"]["photo"] = {
        "coaster": {"class": "vessel", "x": 520 - 380, "y": 330 - 180}}
    return manifest


# The moorings: a field of small boats and buoys on open water, one in each
# square of 224 pixels, for the pictures of Suggest Confidence Ratings. A
# model learns from the snippets round labels people rated, so each object
# has a square to itself. Some are drawn clearly and some faintly: what a
# labeller would rate sure and unsure. In the order the guide labels them:
# kind, how clearly drawn (1 clear, 0.12 barely there), the rating Alex
# gives it (0: none), how many.
MOORINGS_CELL = 224
MOORINGS_COLUMNS = 10
MOORINGS_ROWS = 7
MOORINGS = [
    ("vessel", 1.0, 5, 20),
    ("vessel", 0.12, 2, 15),
    ("vessel", 0.5, 3, 3),
    ("vessel", 1.0, 0, 5),
    ("vessel", 0.65, 0, 3),
    ("vessel", 0.35, 0, 3),
    ("vessel", 0.12, 0, 5),
    ("buoy", 0.8, 4, 6),
    ("buoy", 0.8, 0, 4),
]


def moorings_objects() -> list[tuple[str, int, int, int, float]]:
    """(class, rating, x, y, strength) of each object of the moorings, in
    the order the guide labels them: its label ids run 1, 2, 3..."""
    objects = []
    for (kind, strength, rating, count) in MOORINGS:
        for _ in range(count):
            cell = len(objects)
            x = MOORINGS_CELL // 2 + MOORINGS_CELL * (cell % MOORINGS_COLUMNS)
            y = MOORINGS_CELL // 2 + MOORINGS_CELL * (cell // MOORINGS_COLUMNS)
            objects.append((kind, rating, x, y, strength))
    return objects


def make_moorings(out) -> Path:
    """Write <out>/moorings.tif: half a metre a pixel, east of the harbour.
    Returns its path."""
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    rng = np.random.default_rng(11)
    h = MOORINGS_CELL * MOORINGS_ROWS
    w = MOORINGS_CELL * MOORINGS_COLUMNS
    water = smooth_noise(h, w, 160, rng) * 0.18 + smooth_noise(h, w, 23, rng) * 0.05
    img = water_of(water)
    for (kind, _rating, cx, cy, strength) in moorings_objects():
        draw_mooring(img, kind, cx, cy, strength, rng)
    path = out / "moorings.tif"
    write_mooring_tif(path, img, 588000)
    return path


def water_of(water):
    """The moorings' water, a (3, h, w) float image, from noise 0..1."""
    img = np.zeros((3, *water.shape), dtype=np.float32)
    img[0] = 0.08 + water * 0.5
    img[1] = 0.20 + water * 0.7
    img[2] = 0.31 + water
    return img


def draw_mooring(img, kind: str, cx: int, cy: int, strength: float, rng):
    """A buoy (a yellow disc) or a small boat (a white hull with a pointed
    bow, a darker cabin, its length drawn from ``rng``) at (cx, cy)."""
    if kind == "buoy":
        yy, xx = np.ogrid[-9:10, -9:10]
        disc = (xx * xx + yy * yy) <= 64
        colour = np.array([0.98, 0.80, 0.12])
        patch = img[:, cy - 9:cy + 10, cx - 9:cx + 10]
        for band in range(3):
            patch[band][disc] += strength * (colour[band] - patch[band][disc])
        return
    h, w = img.shape[1:]
    length = int(rng.integers(52, 72))
    beam = 18
    hull = np.zeros((h, w), dtype=bool)
    x0, x1 = cx - length // 2, cx + length // 2
    y0, y1 = cy - beam // 2, cy + beam // 2
    hull[y0:y1, x0:x1 - beam // 2] = True
    for k in range(beam // 2):
        hull[y0 + k:y1 - k, x1 - beam // 2 + k] = True
    cabin = np.zeros((h, w), dtype=bool)
    cabin[cy - 5:cy + 5, cx - length // 5:cx + length // 8] = True
    for mask, colour in ((hull, (0.95, 0.95, 0.92)),
                         (cabin, (0.45, 0.40, 0.36))):
        for band in range(3):
            img[band][mask] += strength * (colour[band] - img[band][mask])


def write_mooring_tif(path: Path, img, east: float):
    """``img`` as an 8-bit GeoTIFF at half a metre a pixel, its top left
    corner ``east`` metres east (UTM 18N) on the moorings' northing."""
    data = np.clip(img * 255, 0, 255).astype(np.uint8)
    with rasterio.open(path, "w", driver="GTiff", width=img.shape[2],
                       height=img.shape[1], count=3, dtype="uint8", crs=UTM,
                       transform=from_origin(east, 4507400, 0.5, 0.5),
                       tiled=True, blockxsize=256, blockysize=256,
                       compress="deflate") as dst:
        dst.write(data)


# The outer moorings, for the pictures of Find Objects: the same small boats
# and buoys, nobody's labels on them, scattered rather than one a square.
# Two images east of the moorings, each this many cells of the moorings'
# squares, with (vessels, buoys) on them.
OUTER_COLUMNS = 6
OUTER_ROWS = 4
OUTER = [(9, 3), (7, 4)]


def outer_objects(number: int) -> list[tuple[str, int, int]]:
    """(class, x, y) of each object drawn on outer_<number>.tif (1 or 2):
    in cells of their own, at random within them, none at an edge."""
    rng = np.random.default_rng(40 + number)
    vessels, buoys = OUTER[number - 1]
    cells = rng.permutation(OUTER_COLUMNS * OUTER_ROWS)[:vessels + buoys]
    objects = []
    for i, cell in enumerate(cells):
        kind = "vessel" if i < vessels else "buoy"
        # A boat is up to 72 px long: it keeps 50 px from its cell's sides.
        x = MOORINGS_CELL * (cell % OUTER_COLUMNS) + int(rng.integers(50, 174))
        y = MOORINGS_CELL * (cell // OUTER_COLUMNS) + int(rng.integers(30, 194))
        objects.append((kind, x, y))
    return objects


def make_outer(out) -> list[Path]:
    """Write <out>/outer_1.tif and outer_2.tif. Returns their paths."""
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    paths = []
    for number in (1, 2):
        rng = np.random.default_rng(20 + number)
        h, w = MOORINGS_CELL * OUTER_ROWS, MOORINGS_CELL * OUTER_COLUMNS
        water = (smooth_noise(h, w, 160, rng) * 0.18 +
                 smooth_noise(h, w, 23, rng) * 0.05)
        img = water_of(water)
        for kind, x, y in outer_objects(number):
            draw_mooring(img, kind, x, y, float(rng.uniform(0.75, 1.0)), rng)
        path = out / f"outer_{number}.tif"
        # Side by side, a little apart, east of the moorings (1120 m wide).
        write_mooring_tif(path, img, 589300 + (number - 1) * 800)
        paths.append(path)
    return paths


def crop_left(path, columns: int):
    """Rewrite a GeoTIFF without its first ``columns`` columns, its
    georeferencing moved to match: the same file by name, cropped - what
    File > Re-seat Labels to Imagery is for."""
    path = Path(path)
    with rasterio.open(path) as src:
        data = src.read()[:, :, columns:]
        profile = src.profile
        transform = src.transform * Affine.translation(columns, 0)
    profile.update(width=data.shape[2], transform=transform)
    with rasterio.open(path, "w", **profile) as dst:
        dst.write(data)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    made = make(sys.argv[1])
    print(json.dumps(made["objects"], indent=1))
    print("written to", sys.argv[1])
