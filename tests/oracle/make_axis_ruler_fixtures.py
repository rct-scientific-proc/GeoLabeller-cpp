"""Expected results for the C++ map rulers, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_axis_ruler_fixtures.py

It writes tests/fixtures/axis_ruler/cases.json. The file is committed,
so a C++ test run needs no Python; run this again only when
app/axis_ruler.py, or what the canvas tells the rulers, changes.

The rulers are the app's own widgets, round the app's own canvas, in a
window that is never shown (Qt's offscreen platform). Each view is set
through the canvas - a fit, a zoom to a point or a layer, a turn of the
wheel, a drag of the scroll bars - and each ruler's paintEvent is then run
against a painter that draws nothing and writes down what it was asked to
draw. Three things are watched and nothing is replaced: the painter, the
font's measuring of each label (offscreen fonts measure wider than real
ones, so the C++ test is handed the widths Python used), and the value
each label was made from.

What it writes:
  style          thickness, tick and text places, font and colours of the
                 two kinds of ruler, as painted
  layout         where MapCanvasWithAxes puts its parts, for a few sizes
  nice_interval  ranges with the tick interval chosen for each
  format         values with the text of their labels
  scenes         canvases with their layers, and for each a list of views:
                 the view as a camera (centre, map units a pixel, size),
                 what view_ruler_scale answers, and the four rulers

A view is written as the C++ camera holds one: the place at the middle of
the viewport (Web Mercator metres, north up), the map units across one
pixel, and the viewport's size.
"""
import json
import math
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ["QT_QPA_PLATFORM"] = "offscreen"
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
import rasterio                                             # noqa: E402
from rasterio.transform import Affine                       # noqa: E402
from PyQt5.QtCore import QPoint, QPointF, Qt                # noqa: E402
from PyQt5.QtGui import (                                   # noqa: E402
    QColor, QFontMetrics, QPainter, QPen, QWheelEvent)
from PyQt5.QtWidgets import QApplication, QFrame, QWidget   # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv)

from app import axis_ruler as AR                            # noqa: E402
from app import canvas as C                                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "axis_ruler"
OUT.mkdir(parents=True, exist_ok=True)
TMP = Path(tempfile.mkdtemp(prefix="geolabeller_rulers_"))
rng = random.Random(20261207)

MERCATOR_MAX = 20037508.342789244
# The C++ camera's limits (view/camera.h): the view no smaller than half a
# map unit across, no larger than four worlds.
CAMERA_MIN_VIEW = 0.5
CAMERA_MAX_VIEW = 4.0 * 2.0 * MERCATOR_MAX


# -- watching the rulers paint -----------------------------------------------

class RecordingPainter:
    """Stands where QPainter does in axis_ruler: draws nothing, keeps the
    calls. It takes what the real painter's overloads take and no more."""

    Antialiasing = QPainter.Antialiasing
    made = None

    def __init__(self, widget):
        self.calls = []
        self.pen = None
        self.shift = None
        self.turn = 0
        self.saved = []
        RecordingPainter.made = self

    def _ink(self):
        return [self.pen.color().name(), self.pen.width()]

    def setRenderHint(self, hint):
        self.calls.append(["hint", int(hint)])

    def fillRect(self, rect, colour):
        self.calls.append(["fill", list(rect.getRect()), QColor(colour).name()])

    def setPen(self, pen):
        self.pen = QPen(pen)

    def drawLine(self, x1, y1, x2, y2):
        assert all(type(v) is int for v in (x1, y1, x2, y2)), (x1, y1, x2, y2)
        self.calls.append(["line", x1, y1, x2, y2] + self._ink())

    def drawText(self, x, y, text):
        assert type(x) is int and type(y) is int and type(text) is str
        self.calls.append(["text", x, y, text, self.shift, self.turn]
                          + self._ink())

    def save(self):
        self.saved.append((self.pen, self.shift, self.turn))

    def restore(self):
        self.pen, self.shift, self.turn = self.saved.pop()

    def translate(self, dx, dy):
        assert self.shift is None, "one move per label"
        self.shift = [dx, dy]

    def rotate(self, degrees):
        self.turn = degrees

    def end(self):
        assert not self.saved
        self.calls.append(["end"])


WIDTHS = []


class WatchedMetrics:
    """QFontMetrics, keeping each width it is asked for."""

    def __init__(self, font):
        self._real = QFontMetrics(font)

    def horizontalAdvance(self, text):
        width = self._real.horizontalAdvance(text)
        WIDTHS.append([text, width])
        return width


AR.QPainter = RecordingPainter
AR.QFontMetrics = WatchedMetrics


class Watch:
    """Keeps the value each label is made from; the ruler's own method
    still makes the label."""

    def __init__(self, ruler, method):
        self.seen = []
        real = getattr(ruler, method)

        def call(*args):
            self.seen.append(args[0])
            return real(*args)
        setattr(ruler, method, call)


STYLES = {}


def read_ruler(ruler, watch, kind):
    """Run the ruler's paintEvent; its ticks as
    [value, pixel, text, where the text starts, the text's width]."""
    upright = ruler.orientation == Qt.Horizontal
    RecordingPainter.made = None
    del WIDTHS[:]
    del watch.seen[:]
    ruler.paintEvent(None)
    calls = RecordingPainter.made.calls
    across = ruler.height() if upright else ruler.width()
    along = ruler.width() if upright else ruler.height()

    assert calls[0] == ["hint", int(QPainter.Antialiasing)], calls[0]
    assert calls[1][0] == "fill" and calls[1][1] == [
        0, 0, ruler.width(), ruler.height()], calls[1]
    edge = ([0, across - 1, along, across - 1] if upright
            else [across - 1, 0, across - 1, along])
    assert calls[2][:5] == ["line"] + edge and calls[2][6] == 1, calls[2]
    assert calls[-1] == ["end"]
    body = calls[3:-1]
    assert len(body) % 2 == 0
    assert len(body) // 2 == len(watch.seen) == len(WIDTHS)

    ticks = []
    style = None
    for i in range(0, len(body), 2):
        line, text = body[i], body[i + 1]
        value = watch.seen[i // 2]
        label, width = WIDTHS[i // 2]
        assert line[0] == "line" and text[0] == "text" and text[3] == label
        if upright:
            _, x1, y1, x2, y2, ink, pen_width = line
            assert x1 == x2 and text[4] is None and text[5] == 0
            at, tick_from, tick_to = x1, y1, y2
            text_at, baseline = text[1], text[2]
        else:
            _, x1, y1, x2, y2, ink, pen_width = line
            assert y1 == y2 and text[1] == 0 and text[2] == 0
            assert text[5] == -90, "the label reads upwards"
            at, tick_from, tick_to = y1, x1, x2
            baseline, text_at = text[4]
        assert pen_width == 1 and text[6] == ink
        here = [tick_from, tick_to, baseline, ink]
        assert style in (None, here)
        style = here
        ticks.append([float(value), at, label, text_at, width])

    font = ruler.font()
    fixed = {"thickness": across, "font": font.family(),
             "points": font.pointSize(), "background": calls[1][2],
             "border": calls[2][5]}
    if style is not None:
        fixed.update(tick_from=style[0], tick_to=style[1],
                     text_baseline=style[2], ink=style[3])
    known = STYLES.setdefault(kind, fixed)
    if len(fixed) > len(known):
        assert all(fixed[key] == known[key] for key in known)
        STYLES[kind] = fixed
    else:
        assert all(known[key] == fixed[key] for key in fixed), (known, fixed)
    return {"length": along, "ticks": ticks}


# -- a canvas with its rulers ------------------------------------------------

def tif(name, width, height, crs=None, transform=None):
    """A small image on disk: the canvas reads a layer's header from it."""
    path = TMP / name
    profile = dict(driver="GTiff", width=width, height=height, count=1,
                   dtype="uint8", compress="deflate")
    if crs is not None:
        profile.update(crs=crs, transform=Affine(*transform))
    with rasterio.open(path, "w", **profile) as dst:
        dst.write(np.full((1, height, width), 90, np.uint8))
    return str(path)


class Stage:
    """One canvas inside MapCanvasWithAxes, and what is written of it."""

    def __init__(self, name):
        self.name = name
        self.canvas = C.MapCanvas()
        self.both = AR.MapCanvasWithAxes(self.canvas)
        self.both.resize(900, 700)
        self.both.show()
        _app.processEvents()
        # No event is processed after this: nothing the canvas does later
        # (a picture arriving, a view framed again by its data) can move
        # the view between setting it and reading the rulers, so two runs
        # write the same file. A resize lays the visible widgets out at
        # once, without the event loop.
        self.framed_style = self.canvas.frameStyle()
        self.watch = {
            "longitude": Watch(self.both.h_ruler, "_format_lon"),
            "latitude": Watch(self.both.v_ruler, "_format_lat"),
            "across": Watch(self.both.h_meter_ruler, "_format_distance"),
            "down": Watch(self.both.v_meter_ruler, "_format_distance"),
        }
        self.ids = []
        self.layers = []
        self.stacked = []
        self.views = []
        self.skipped = 0
        self.origins = set()

    # -- layers ------------------------------------------------------------
    def add(self, name, width, height, epsg=None, transform=None,
            group="", visible=True):
        """A georeferenced image on the map, or (no epsg) a plain picture
        in the pixel zone - as the window adds each."""
        path = tif(name + ".tif", width, height,
                   None if epsg is None else f"EPSG:{epsg}", transform)
        if epsg is None:
            layer_id = self.canvas.add_pixel_layer(path, group_path=group,
                                                   visible=visible)
        else:
            layer_id = self.canvas.add_layer(path, visible=visible)
        assert layer_id is not None, name
        self.ids.append(layer_id)
        self.layers.append({
            "name": name, "group": group, "width": width, "height": height,
            "epsg": epsg,
            "affine": None if transform is None else list(transform),
            "visible": visible})
        return layer_id

    def stack(self, layer_ids):
        """Waterfall: the layers as stored, one below the other."""
        self.canvas.layout_waterfall(layer_ids)
        self.stacked = [self.ids.index(layer_id) for layer_id in layer_ids]

    def layer(self, index):
        return self.canvas._layers[self.ids[index]]

    def finish_layers(self):
        for index, entry in enumerate(self.layers):
            layer = self.layer(index)
            entry["bounds"] = list(layer.bounds)
            entry["metres"] = layer.source_metres_per_pixel()

    # -- views -------------------------------------------------------------
    def shape(self, width, height, bare):
        """The window's size, and whether the canvas has its frame and
        scroll bars (as the app has it) or neither (as the C++ map has
        it: the rulers are then exactly as long as the view)."""
        canvas = self.canvas
        if bare:
            canvas.setFrameShape(QFrame.NoFrame)
            canvas.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
            canvas.setVerticalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        else:
            canvas.setFrameStyle(self.framed_style)
            canvas.setHorizontalScrollBarPolicy(Qt.ScrollBarAsNeeded)
            canvas.setVerticalScrollBarPolicy(Qt.ScrollBarAsNeeded)
        self.both.resize(width, height)
        self.bare = bare

    def fit(self, x, y, width, height=None):
        height = width if height is None else height
        self.canvas._fit_world((x - width / 2.0, y - height / 2.0,
                                x + width / 2.0, y + height / 2.0))

    def fit_place(self, lon, lat, width, height=None):
        x, y = self.canvas._wgs84_to_web_mercator(lon, lat)
        self.fit(x, y, width, height)

    def pan(self, dx, dy):
        """A drag: the scroll bars move by whole pixels."""
        across = self.canvas.horizontalScrollBar()
        down = self.canvas.verticalScrollBar()
        across.setValue(across.value() + dx)
        down.setValue(down.value() + dy)

    def wheel(self, x, y, notches):
        """The wheel turned over a place in the view."""
        event = QWheelEvent(QPointF(x, y), QPointF(x, y), QPoint(0, 0),
                            QPoint(0, int(round(notches * 120))),
                            Qt.NoButton, Qt.NoModifier, Qt.NoScrollPhase,
                            False)
        self.canvas.wheelEvent(event)

    def record(self, name):
        canvas, both = self.canvas, self.both
        port = canvas.viewport().rect()
        width, height = port.width(), port.height()
        rect = canvas.mapToScene(port).boundingRect()
        centre_x, centre_y = canvas._scene_to_web(rect.center())
        scale = canvas._scene_units_per_pixel()
        bounds = canvas._get_view_bounds()

        # The C++ camera cannot hold a view outside its zoom limits.
        if not (scale * min(width, height) >= CAMERA_MIN_VIEW * 1.001
                and scale * max(width, height) <= CAMERA_MAX_VIEW * 0.999):
            self.skipped += 1
            return False
        # The camera written here shows what the canvas shows.
        reach = max(abs(v) for v in bounds) * 4e-16 + scale * 1e-6
        assert abs(centre_x - width * scale / 2.0 - bounds[0]) <= reach
        assert abs(centre_x + width * scale / 2.0 - bounds[2]) <= reach
        assert abs(centre_y - height * scale / 2.0 - bounds[1]) <= reach
        assert abs(centre_y + height * scale / 2.0 - bounds[3]) <= reach
        # The rulers lie along the canvas; without frame and scroll bars
        # they are as long as the view.
        assert both.h_ruler.width() == canvas.width()
        assert both.v_ruler.height() == canvas.height()
        assert both.h_meter_ruler.width() == canvas.width()
        assert both.v_meter_ruler.height() == canvas.height()
        if self.bare:
            assert (canvas.width(), canvas.height()) == (width, height)

        self.origins.add((canvas._origin.x(), canvas._origin.y()))
        amount, unit = canvas.view_ruler_scale()
        by_layer = None
        if canvas.is_in_pixel_zone(centre_x):
            source = canvas._pixel_zone_layer_for_scale(centre_x, centre_y)
            if source is not None:
                by_layer = [canvas._layers[i] for i in self.ids].index(source)
        view = {
            "name": name, "bare": self.bare, "viewport": [width, height],
            "centre": [centre_x, centre_y], "scale": scale,
            "bounds": list(bounds), "per_pixel": amount, "unit": unit,
            "by_layer": by_layer,
            "longitude": read_ruler(both.h_ruler, self.watch["longitude"],
                                    "degrees"),
            "latitude": read_ruler(both.v_ruler, self.watch["latitude"],
                                   "degrees"),
            "across": read_ruler(both.h_meter_ruler, self.watch["across"],
                                 "distance"),
            "down": read_ruler(both.v_meter_ruler, self.watch["down"],
                               "distance"),
        }
        self.views.append(view)
        return True

    def look(self, name, action, size=None, bare=None):
        """One view: the window's shape, the view set by ``action``, the
        rulers read."""
        if size is None:
            size = (rng.randint(420, 1500), rng.randint(360, 1100))
        if bare is None:
            bare = rng.random() < 0.5
        self.shape(size[0], size[1], bare)
        action()
        return self.record(name)

    def written(self):
        return {"name": self.name, "layers": self.layers,
                "stacked": self.stacked, "views": self.views}


def random_view(stage, x_range, y_range, size_range):
    """A view somewhere in a box, at some zoom, perhaps dragged and
    wheeled from where a fit left it."""
    x = rng.uniform(*x_range)
    y = rng.uniform(*y_range)
    width = 10.0 ** rng.uniform(math.log10(size_range[0]),
                                math.log10(size_range[1]))
    height = width * 10.0 ** rng.uniform(-0.5, 0.5)
    moves = rng.random()
    drag = (rng.randint(-400, 400), rng.randint(-400, 400))
    notches = rng.choice([-3.0, -2.0, -1.0, -0.25, 0.5, 1.0, 2.0, 4.0])
    spot = (rng.uniform(0.0, 1.0), rng.uniform(0.0, 1.0))

    def action():
        stage.fit(x, y, width, height)
        if moves < 0.35:
            stage.pan(*drag)
        elif moves < 0.6:
            port = stage.canvas.viewport().rect()
            stage.wheel(spot[0] * port.width(), spot[1] * port.height(),
                        notches)
        elif moves < 0.7:
            stage.pan(*drag)
            port = stage.canvas.viewport().rect()
            stage.wheel(spot[0] * port.width(), spot[1] * port.height(),
                        notches)
    return action


# -- the map: images over the world, and one plain picture -------------------

# Every canvas is made before any has a layer: making one runs the event
# loop once, and no layer is to hear it.
world = Stage("map")
alone = Stage("one image on the map")
plain = Stage("plain pictures")
fall = Stage("waterfall")
empty = Stage("nothing open")

NEW_YORK = world.add("new_york", 512, 384, 32618,
                     (1.0, 0.0, 583000.0, 0.0, -1.0, 4507000.0), "survey")
DATELINE = world.add("dateline", 400, 200, 4326,
                     (0.001, 0.0, 179.8, 0.0, -0.001, -16.0), "fiji")
SYDNEY = world.add("sydney", 300, 300, 32756,
                   (0.5, 0.0, 334000.0, 0.0, -0.5, 6251000.0), "survey")
SVALBARD = world.add("svalbard", 256, 256, 32633,
                     (2.0, 0.0, 510000.0, 0.0, -2.0, 8680000.0), "north")
NULL_ISLAND = world.add("null_island", 200, 160, 3857,
                        (2.0, 0.0, -300.0, 0.0, -2.0, 200.0), "")
SCAN = world.add("scan", 640, 480, group="scans")
world.finish_layers()
canvas = world.canvas
lat85 = canvas._wgs84_to_web_mercator(0.0, 85.0)[1]

world.look("the whole world",
           lambda: world.fit(0.0, 0.0, 2 * MERCATOR_MAX), (1000, 800), True)
world.look("the whole world, as the app frames its canvas",
           lambda: world.fit(0.0, 0.0, 2 * MERCATOR_MAX), (1000, 800), False)
world.look("the whole world in a view an odd number of pixels wide",
           lambda: world.fit(0.0, 0.0, 2 * MERCATOR_MAX), (857, 713), True)
world.look("as far out as the camera goes",
           lambda: world.fit(0.0, 0.0, 1.5e8, 9.0e7), (1200, 800), True)
world.look("two worlds across",
           lambda: world.fit(0.0, 0.0, 8.0e7, 4.0e7))
world.look("the western half", lambda: world.fit(-1.0e7, 0.0, 2.0e7))
world.look("the eastern half", lambda: world.fit(1.0e7, 0.0, 2.0e7))
world.look("the northern half", lambda: world.fit(0.0, 1.0e7, 4.0e7, 2.0e7))
world.look("the southern half", lambda: world.fit(0.0, -1.0e7, 4.0e7, 2.0e7))
world.look("a continent", lambda: world.fit_place(20.0, 5.0, 9.0e6, 8.0e6))
world.look("a country", lambda: world.fit_place(-3.0, 54.5, 1.4e6, 1.8e6))
world.look("Greenwich and the equator",
           lambda: world.fit(0.0, 0.0, 2000.0, 1500.0))
world.look("Greenwich and the equator, a metre across",
           lambda: world.fit(0.0, 0.0, 1.0))
world.look("just west of Greenwich, just south of the equator",
           lambda: world.fit(-900.0, -700.0, 1200.0, 900.0))
world.look("just east of Greenwich, just north of the equator",
           lambda: world.fit(900.0, 700.0, 1200.0, 900.0))
# The first tick of each ruler is zero itself, reached from the negative
# side: it is labelled 0, not -0.
world.look("Greenwich and the equator just inside the view",
           lambda: world.fit(400.0, 300.0, 1000.0, 800.0), (1056, 856), True)
for ruler in ("longitude", "latitude"):
    first = world.views[-1][ruler]["ticks"][0]
    assert first[0] == 0.0 and first[2].startswith("0.000000"), first
# 180 degrees and the edges of the map.
world.look("across 180 degrees",
           lambda: world.fit(MERCATOR_MAX, -1.8e6, 4.0e5))
world.look("across 180 degrees, wide",
           lambda: world.fit(MERCATOR_MAX, 0.0, 6.0e6))
world.look("east of 180 degrees",
           lambda: world.fit(MERCATOR_MAX + 2.0e5, -1.8e6, 1.0e5))
world.look("the west edge", lambda: world.fit(-MERCATOR_MAX, 5.0e6, 4.0e5))
world.look("west of the west edge",
           lambda: world.fit(-MERCATOR_MAX - 5.0e5, 0.0, 2.0e5))
world.look("the image across 180 degrees",
           lambda: canvas.zoom_to_layer(DATELINE))
world.look("a label on the far side of 180 degrees",
           lambda: canvas.zoom_to_point(-179.9, -16.1, 50.0, DATELINE))
# Latitude stops at 85 degrees.
world.look("85 north in the middle",
           lambda: world.fit(0.0, lat85, 4.0e5))
world.look("north of 85", lambda: world.fit(1.0e6, 20.5e6, 5.0e5))
world.look("85 north to 85 south and beyond",
           lambda: world.fit(3.0e6, 0.0, 3.0e7, 5.6e7), (700, 1000))
world.look("the far south", lambda: world.fit(-3.0e6, -19.5e6, 2.0e6))
world.look("south of 85 south", lambda: world.fit(0.0, -21.0e6, 4.0e5))
world.look("the image at 78 north", lambda: canvas.zoom_to_layer(SVALBARD))
# Down to the street, and to the closest the camera goes.
PLACES = [("New York", -73.98, 40.75), ("Sydney", 151.2, -33.87),
          ("Quito", -78.5, -0.2), ("Reykjavik", -21.9, 64.1),
          ("McMurdo", 166.7, -77.85), ("Null Island", 0.0, 0.0),
          ("Fiji", 179.95, -16.1)]
for place, lon, lat in PLACES:
    for metres in (20000.0, 1000.0, 100.0, 10.0, 1.0):
        world.look(f"{place}, {metres:g} m of ground",
                   lambda: canvas.zoom_to_point(lon, lat, metres))
    world.look(f"{place}, as close as the camera goes",
               lambda: world.fit_place(lon, lat, 0.6))
for layer_id, name in ((NEW_YORK, "New York"), (SYDNEY, "Sydney"),
                       (NULL_ISLAND, "Null Island")):
    world.look(f"the image at {name}",
               lambda: canvas.zoom_to_layer(layer_id))
# The pixel zone, east of the map.
world.look("the plain picture", lambda: canvas.zoom_to_layer(SCAN))
world.look("beside the plain picture",
           lambda: world.fit(C.PIXEL_ZONE_ORIGIN_X + 60000.0, -5000.0,
                             20000.0))
world.look("the map and the zone at once, the middle on the map",
           lambda: world.fit(23.0e6, 0.0, 1.2e7, 6.0e6))
world.look("the middle in the zone, the west of the view on the map",
           lambda: world.fit(25.5e6, 0.0, 1.4e7, 5.0e6))
world.look("the middle just inside the zone",
           lambda: world.fit(C.PIXEL_ZONE_ORIGIN_X + 10.0, -12000.0, 5.0e4))
world.look("the middle just outside the zone",
           lambda: world.fit(C.PIXEL_ZONE_ORIGIN_X - 10.0, -12000.0, 5.0e4))

for i in range(230):
    world.look(f"anywhere {i}",
               random_view(world, (-21.0e6, 26.5e6), (-22.0e6, 22.0e6),
                           (0.6, 9.0e7)))
for i in range(40):
    world.look(f"near 180 degrees {i}",
               random_view(world, (MERCATOR_MAX - 4.0e5, MERCATOR_MAX + 4.0e5),
                           (-1.0e7, 1.0e7), (50.0, 3.0e6)))
for i in range(30):
    side = rng.choice([-1.0, 1.0])
    world.look(f"near 85 degrees {i}",
               random_view(world, (-1.0e7, 1.0e7),
                           (side * (lat85 - 3.0e5), side * (lat85 + 3.0e5)),
                           (50.0, 3.0e6)))

# -- georeferenced images only: nothing lies in the zone ---------------------

ONLY = alone.add("only", 400, 300, 32618,
                 (0.25, 0.0, 583000.0, 0.0, -0.25, 4507000.0), "survey")
alone.finish_layers()
alone.look("the image", lambda: alone.canvas.zoom_to_layer(ONLY))
alone.look("the zone, where no picture is",
           lambda: alone.fit(C.PIXEL_ZONE_ORIGIN_X + 2.0e5, -1.0e4, 5.0e4))
for i in range(8):
    alone.look(f"anywhere {i}",
               random_view(alone, (-9.0e6, 27.0e6), (-6.0e6, 6.0e6),
                           (10.0, 2.0e7)))

# -- plain pictures only: two groups, two columns of the zone ----------------

A1 = plain.add("a1", 800, 600, group="one")
A2 = plain.add("a2", 400, 300, group="one", visible=False)
B1 = plain.add("b1", 300, 900, group="two")
plain.finish_layers()
ZONE = C.PIXEL_ZONE_ORIGIN_X
plain.look("the first picture", lambda: plain.canvas.zoom_to_layer(A1))
plain.look("the picture of the second group",
           lambda: plain.canvas.zoom_to_layer(B1))
plain.look("a hidden picture's place",
           lambda: plain.canvas.zoom_to_layer(A2))
plain.look("between the two columns",
           lambda: plain.fit(ZONE + 42000.0, -15000.0, 8000.0))
plain.look("a few pixels of the first picture",
           lambda: plain.fit(ZONE + 20000.0, -15000.0, 400.0))
plain.look("far east of every picture",
           lambda: plain.fit(ZONE + 4.0e6, 0.0, 1.0e6))
plain.look("both columns from far out",
           lambda: plain.fit(ZONE + 30000.0, -20000.0, 4.0e6))
plain.look("on the map, where there is no image",
           lambda: plain.fit(-8.0e6, 5.0e6, 1.0e6))
for i in range(16):
    plain.look(f"round the pictures {i}",
               random_view(plain, (ZONE - 3.0e4, ZONE + 9.0e4),
                           (-7.0e4, 2.0e4), (60.0, 4.0e5)))

# -- Waterfall: a group as stored, one image below the other -----------------

W_UTM = fall.add("w_utm", 300, 200, 32618,
                 (1.0, 0.0, 500000.0, 0.0, -1.0, 4428000.0), "pass")
W_DEGREES = fall.add("w_degrees", 256, 256, 4326,
                     (0.002, 0.0, -100.0, 0.0, -0.002, 40.0), "pass",
                     visible=False)
W_PLAIN = fall.add("w_plain", 320, 240, group="pass", visible=False)
W_FEET = fall.add("w_feet", 200, 300, 2263,
                  (2.0, 0.0, 980000.0, 0.0, -2.0, 200000.0), "pass",
                  visible=False)
W_SOUTH = fall.add("w_south", 500, 150, 32756,
                   (0.5, 0.0, 334000.0, 0.0, -0.5, 6251000.0), "pass",
                   visible=False)
STACK = [W_UTM, W_DEGREES, W_PLAIN, W_FEET, W_SOUTH]
fall.stack(STACK)
fall.finish_layers()
for index, layer_id in enumerate(STACK):
    fall.look(f"image {index + 1} of the stack, whole",
              lambda: fall.canvas.zoom_to_layer(layer_id))
    west, south, east, north = fall.layer(index).bounds
    fall.look(f"image {index + 1} of the stack, close",
              lambda: fall.fit((west + east) / 2.0, (south + north) / 2.0,
                               600.0))
    fall.look(f"just below image {index + 1}",
              lambda: fall.fit(west + 900.0, south - 300.0, 3000.0))
    fall.look(f"just above image {index + 1}",
              lambda: fall.fit(west + 900.0, north + 300.0, 3000.0))
    fall.look(f"east of image {index + 1}",
              lambda: fall.fit(east + 5000.0, (south + north) / 2.0, 4000.0))
    fall.look(f"west of image {index + 1}, off the zone",
              lambda: fall.fit(west - 800.0, (south + north) / 2.0, 3000.0))
BOTTOM = fall.layer(len(STACK) - 1).bounds[1]
fall.look("below the whole stack",
          lambda: fall.fit(ZONE + 5000.0, BOTTOM - 40000.0, 9000.0))
fall.look("above the whole stack",
          lambda: fall.fit(ZONE + 5000.0, 30000.0, 9000.0))
fall.look("the whole stack",
          lambda: fall.fit(ZONE + 12000.0, BOTTOM / 2.0, 30000.0, -BOTTOM))
for i in range(40):
    fall.look(f"along the stack {i}",
              random_view(fall, (ZONE - 2.0e4, ZONE + 5.0e4),
                          (BOTTOM - 2.0e4, 2.0e4), (40.0, 2.0e5)))

# -- nothing open ------------------------------------------------------------

empty.look("as the window opens", lambda: None, (900, 700), False)
empty.look("a wide view", lambda: empty.fit(0.0, 0.0, 1.0e6))
empty.look("a close view",
           lambda: empty.canvas.zoom_to_point(-73.98, 40.75, 100.0))
empty.look("the zone", lambda: empty.fit(ZONE + 1.0e4, -1.0e4, 2.0e4))
for i in range(6):
    empty.look(f"anywhere {i}",
               random_view(empty, (-2.0e7, 2.6e7), (-1.5e7, 1.5e7),
                           (5.0, 5.0e7)))

stages = [world, alone, plain, fall, empty]


# -- where MapCanvasWithAxes puts its parts ----------------------------------

def box(widget):
    return list(widget.geometry().getRect())


layout = []
for size in ((900, 700), (640, 480), (1600, 1000), (301, 257)):
    world.shape(size[0], size[1], False)
    both = world.both
    named = {id(both.h_ruler), id(both.v_ruler), id(both.h_meter_ruler),
             id(both.v_meter_ruler), id(both.canvas)}
    corners = [box(child) for child in both.children()
               if isinstance(child, QWidget) and id(child) not in named]
    assert len(corners) == 2
    layout.append({
        "size": list(size), "across": box(both.h_meter_ruler),
        "longitude": box(both.h_ruler), "down": box(both.v_meter_ruler),
        "latitude": box(both.v_ruler), "map": box(both.canvas),
        "corners": sorted(corners)})


# -- the interval between ticks ----------------------------------------------

ranges = [0.0, -0.0, -1.0, -1e300, 1.0, 7.0, 360.0, 170.0, 1e-9, 1e9,
          4.4e-6, 2.5e-320]
# Either side of each change of step, across the sizes a view can have.
for power in range(-9, 10):
    for edge in (1.0, 1.5, 3.0, 7.0, 10.0):
        at = 7.0 * edge * 10.0 ** power
        ranges += [at, math.nextafter(at, 0.0), math.nextafter(at, math.inf)]
ranges += [10.0 ** rng.uniform(-12.0, 12.0) for _ in range(300)]
nice = [[value, float(AR._nice_interval(value))] for value in ranges]


# -- the labels --------------------------------------------------------------

degrees = [0.0, -0.0, 1e-7, -1e-7, 4e-7, -4e-7, 5e-7, -5e-7, 6e-7, -6e-7,
           1.5e-6, -2.5e-6, 0.1, -0.1, 0.3 - 0.1 - 0.1 - 0.1, 1.0, -1.0,
           45.0, 85.0, -85.0, 90.0, 179.9999994, 179.9999995, 179.9999996,
           180.0, -180.0, 123.456789, -123.4567895, 0.0000005, 12.3456785,
           359.9999999, -1e-12, 1e10]
degrees += [rng.uniform(-180.0, 180.0) for _ in range(60)]
degrees += [round(rng.uniform(-180.0, 180.0), rng.randrange(0, 8))
            for _ in range(60)]
longitudes = [[v, AR.AxisRuler._format_lon(world.both.h_ruler, v)]
              for v in degrees]
latitudes = [[v, AR.AxisRuler._format_lat(world.both.v_ruler, v)]
             for v in degrees]

amounts = [0.0, -0.0, 0.001, 0.002, 0.004, 0.005, 0.015, 0.025, 0.25, 0.5,
           0.6000000000000001, 0.994, 0.995, 0.996, 0.999, 0.9999, 1.0,
           1.0000001, 1.5, 2.0, 5.0, 10.0, 12.5, 250.0, 999.0, 999.9994,
           999.9996, 999.99999, 1000.0, 1000.0001, 1500.0, 2000.0, 9999.0,
           9999.99, 9999.999, 9999.9999, 10000.0, 12345.0, 20000.0,
           123456.0, 1234567.0, 1e6, 999999.5, 1e7, 1e8, 1e9, 2.5e9, 1e12,
           1e15, 1e20, 1e-5, 1e-9, -0.5, -5.0, -2000.0, -20000.0]
# What a ruler asks for: whole steps of a rounded interval.
for power in range(-4, 8):
    for lead in (1.0, 2.0, 5.0):
        interval = lead * 10.0 ** power
        amounts += [step * interval for step in range(1, 12)]
amounts += [10.0 ** rng.uniform(-4.0, 9.0) for _ in range(80)]
distances = []
for unit in ("m", "px"):
    distances += [[v, unit, AR.MeterRuler._format_distance(v, unit)]
                  for v in amounts]

fixture = {
    "style": STYLES,
    "layout": layout,
    "nice_interval": nice,
    "format": {"longitude": longitudes, "latitude": latitudes,
               "distance": distances},
    "scenes": [stage.written() for stage in stages],
}
(OUT / "cases.json").write_text(
    json.dumps(fixture, ensure_ascii=False, separators=(",", ":"))
    .replace('{"name"', '\n{"name"'),
    encoding="utf-8", newline="\n")

for stage in stages:
    views = stage.views
    ticks = {key: sum(len(view[key]["ticks"]) for view in views)
             for key in ("longitude", "latitude", "across", "down")}
    blank = {key: sum(1 for view in views if not view[key]["ticks"])
             for key in ("longitude", "latitude")}
    units = sorted({view["unit"] for view in views})
    print(f"{stage.name}: {len(views)} views ({stage.skipped} outside the "
          f"camera's zoom), ticks {ticks}, blank {blank}, units {units}, "
          f"{len(stage.origins)} places of the floating origin")
print(f"axis_ruler: {sum(len(s.views) for s in stages)} views, "
      f"{len(nice)} intervals, {len(longitudes) * 2 + len(distances)} labels")
sys.stdout.flush()
# The canvases' loader threads are still reading the little images; left to
# the interpreter's own shutdown, Qt's objects are torn down under them.
os._exit(0)
