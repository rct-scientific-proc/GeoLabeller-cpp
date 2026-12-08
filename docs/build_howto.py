"""Builds the How-To guide of the C++ draft: docs/GeoLabeller-HowTo.pdf.

From this repository's root, with the Python app's environment (its
repository sits beside this one):

    ..\\python\\.venv\\Scripts\\python.exe docs\\build_howto.py             everything
    ..\\python\\.venv\\Scripts\\python.exe docs\\build_howto.py --pdf-only  the PDF
                                                again, from the last pictures
    ..\\python\\.venv\\Scripts\\python.exe docs\\build_howto.py --only a,b  pictures
                                                a and b again, then the PDF

Every picture in the guide is taken from the running program, by this script,
so the pictures show the build they were taken from:

 1. imagery is drawn by howto/make_demo.py into a scratch folder (nothing
    real, nothing of anybody's);
 2. the built GeoLabeller.exe is run once for each picture, always as
    ``--screenshot <png> --do <steps>`` - a run that keeps its settings in
    memory and writes nothing outside the scratch folder. The steps are the
    ones Ui::run_command knows (src/app/ui.cpp);
 3. the guide is laid out by howto/pdf.py (fpdf2).

The program is run from inside the scratch folder and given paths relative to
it, so no picture shows a folder of the machine the guide was built on (Help
> About, which names the folder the program is in, leaves it out of a
picture). What the pictures do show of that machine is in Help > About: its
graphics driver and card, and its version of Windows.

A run stops at the first thing that goes wrong: the program not built, a run
that fails, a step the program does not know, a project to start from that is
not there, a dialog or a menu that is to be shown and did not open, a picture
the text asks for and no run took, a picture taken and never shown, a chapter
referred to that does not exist, a character the PDF's fonts cannot write.

A dialog or a menu is cut out of its picture by where the program says the
window is (it lists its windows as it saves a picture; ``around`` below), not
by measurements: one that grows or moves is still shown whole. What nothing
checks is the text: after a change to the program, read the chapters it
touches, and add a new menu item to its chapter and to "Every menu, item by
item".

To add a chapter: write a function under ``@chapter("key", "Title")`` where it
belongs among the others (they are written in the order they are defined, and
numbered by it; ``ref("key")`` gives "chapter 12" wherever one is mentioned),
and a ``shot(...)`` above it for each picture it shows. A picture starts from
one of the projects ``prepare`` makes, or from nothing. ``--only name`` takes
that one picture again while its steps are being got right; a crop alone needs
only ``--pdf-only``.

Needs: fpdf2, Pillow, numpy, rasterio (the Python app's .venv has them).
"""
from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent              # docs
CPP = HERE.parent                                   # this repository
EXE = CPP / "out" / "build" / "bin" / "RelWithDebInfo" / "GeoLabeller.exe"
SHOTS = HERE / "howto" / "shots"
OUT_PDF = HERE / "GeoLabeller-HowTo.pdf"
ICON = CPP / "packaging" / "geolabel_icon.ico"

sys.path.insert(0, str(HERE / "howto"))

WINDOW = (1280, 780)        # the window the pictures are taken of


class Failed(Exception):
    """A run of the program that went wrong."""


def fail(message: str):
    sys.exit("build_howto: " + message)


def project_version() -> str:
    """The version CMakeLists.txt gives the build."""
    text = (CPP / "CMakeLists.txt").read_text(encoding="utf-8")
    found = re.search(r"project\(\s*GeoLabeller\s+VERSION\s+([0-9.]+)", text)
    if not found:
        fail("no version in CMakeLists.txt")
    return found.group(1)


# =============================================================================
# Running the program
# =============================================================================

def steps_of(script: str) -> list[str]:
    """A script as its steps: one to a line or parted by ';', '#' lines left
    out."""
    steps = []
    for line in script.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        steps += [step.strip() for step in line.split(";") if step.strip()]
    return steps


def run_app(folder: Path, script: str, picture: Path, start: str | None = None,
            size=WINDOW, what: str = "") -> float:
    """One run of the program, in ``folder``: open ``start`` (a path in that
    folder), do the script's steps, save the picture. Seconds it took."""
    if not EXE.exists():
        fail(f"the program is not built: {EXE}\n"
             "  build it first (cmake --build --preset dev, in this "
             "repository)")
    picture.parent.mkdir(parents=True, exist_ok=True)
    if picture.exists():
        picture.unlink()
    command = [str(EXE)]
    if start:
        # The program starts empty when the file is not there, and a
        # picture of that would pass for the one that was wanted.
        if not (folder / start).exists():
            raise Failed(f"{what}: there is no {start} to start from")
        command.append(start)
    command += ["--screenshot", str(picture),
                "--do", ";".join(steps_of(script)),
                "--size", f"{size[0]}x{size[1]}"]
    began = time.perf_counter()
    try:
        done = subprocess.run(command, cwd=folder, capture_output=True,
                              text=True, timeout=300)
    except subprocess.TimeoutExpired:
        raise Failed(f"{what}: the program did not finish") from None
    taken = time.perf_counter() - began
    said = (done.stderr or "").strip()
    if done.returncode != 0 or "Unknown step" in said:
        raise Failed(f"{what}: the run failed (exit code {done.returncode})"
                     f"\n  {said or 'nothing on stderr'}")
    if not picture.exists():
        raise Failed(f"{what}: no picture was written")
    # Beside the picture, where the program says each of its windows lies
    # in it: what ``around`` cuts dialogs and menus out by.
    windows = [line for line in (done.stdout or "").splitlines()
               if line.startswith("window ")]
    picture.with_suffix(".txt").write_text("\n".join(windows) + "\n",
                                           encoding="utf-8")
    return taken


# =============================================================================
# The demonstration: imagery, and the projects the pictures start from
# =============================================================================

# What every run that opens a project starts with: who is working (a
# setting, and a picture's run has none), and the Layers panel unfolded.
ALEX = "user:Alex; expand"
# Passes 1 and 2 on the map, framed on pass 1, the harbour group selected.
PASSES_12 = ("rowmenu:pass_1,pass_2; pick:Turn on layers; "
             "select:survey/harbour; zoomlayer:2; leave")


def prepare(work: Path):
    """The scratch folder: the imagery, then the projects, each made by
    driving the program as a user would."""
    import make_demo
    make_demo.make(work / "survey")

    def stage(name: str, start: str | None, script: str, folder: Path = work):
        run_app(folder, script, SHOTS / "stages" / f"{name}.png", start,
                what=f"stage '{name}'")

    # A folder added, classes and description presets made: nothing labelled.
    stage("started", None, """
        adddir:survey; wait; expand
        classes:vessel,barge,buoy
        descriptions:under way,at anchor,alongside
        user:Alex
        save:started.geolabel
    """)
    # Two passes labelled, in Cycle mode: each object where that pass shows
    # it, a little apart on the two so that both markers can be seen.
    stage("labelled", "started.geolabel", ALEX + """
        select:survey/harbour; mode:cycle; next; next
        class:1; description:1; click:410,650@pass_2; click:230,330@pass_2
        description:0; click:705,520@pass_2
        description:2; click:1040,260@pass_2
        class:2; description:3; click:830,760@pass_2
        next
        class:1; description:1; click:670,500@pass_1; click:490,180@pass_1
        description:0; click:995,370@pass_1
        class:2; description:3; click:300,670@pass_1
        class:3; description:0; click:860,270@pass_1; click:440,410@pass_1
        class:1
        waypoint:40.7108,-74.0045,Harbour mouth
        waypoint:40.7067,-74.0122,Anchorage
        save:labelled.geolabel
    """)
    # The same objects linked across the two passes, each by another of the
    # three ways; the ferry named; the pass of open water flagged.
    stage("linked", "labelled.geolabel", ALEX + ";" + PASSES_12 + """
        mode:label
        rclick:670,500@pass_1; pick:Link with...; click:410,650@pass_2
        chain:on; click:490,180@pass_1; click:230,330@pass_2; chain:off
        rclick:995,370@pass_1; pick:Link by Box...
        drag:960,330,1060,410@pass_1
        rclick:670,500@pass_1; pick:Group ID...; type:Aurora; ok
        mode:pan; rowmenu:pass_3,pass_4; pick:Turn on layers
        rclick:400,450@pass_4; pick:Hard negative source
        leave
        save:linked.geolabel
    """)
    # A third pass looked at with View > Cycling's stops on: the ferry and
    # a barge labelled where the cycle stopped for them, which links them.
    stage("full", "linked.geolabel", ALEX + """
        stops:on; select:survey/harbour; mode:cycle; next; next
        click:454.5,147.9@pass_3
        next
        click:910.3,65.4@pass_3
        leave
        save:full.geolabel
    """)
    # What goes to other people: a ground truth file, the waypoints.
    stage("exports", "full.geolabel", ALEX + """
        exportgt:truth.json; gpx:waypoints.gpx
    """)
    # A copy another window is about to save over.
    shutil.copyfile(work / "full.geolabel", work / "shared.geolabel")
    # The project as a machine that keeps its imagery elsewhere recorded it,
    # in a folder with no imagery beside it.
    project = json.loads((work / "full.geolabel").read_text(encoding="utf-8"))
    for image in project["images"]:
        image["path"] = "D:/imagery/" + image["path"]
    (work / "elsewhere").mkdir()
    (work / "elsewhere" / "moved.geolabel").write_text(
        json.dumps(project, indent=1), encoding="utf-8")
    # The same project beside imagery of which one file was cropped since:
    # pass 1 without its first 150 columns.
    cropped = work / "cropped"
    shutil.copytree(work / "survey", cropped / "survey")
    shutil.copyfile(work / "full.geolabel", cropped / "full.geolabel")
    make_demo.crop_left(cropped / "survey" / "harbour" / "pass_1.tif", 150)


def pixel_of(lat: float, lon: float) -> str:
    """A place on the ground as the pixel of pass 1 that shows it, in the
    form the pointer's steps take: "x,y@pass_1"."""
    import make_demo
    from rasterio.warp import transform
    east, north = transform("EPSG:4326", make_demo.UTM, [lon], [lat])
    (_name, x0, y0, _w, _h, turn) = make_demo.PASSES[0]
    column, row = ~make_demo.pass_transform(x0, y0, turn) * (east[0], north[0])
    return f"{column:.1f},{row:.1f}@pass_1"


# =============================================================================
# The pictures and the chapters: what the guide is made of
# =============================================================================

class Shot:
    def __init__(self, name, script, start, size, crop, folder):
        self.name = name
        self.script = script
        self.start = start
        self.size = size
        self.crop = crop
        self.folder = folder
        self.used = False

    @property
    def path(self) -> Path:
        return SHOTS / f"{self.name}.png"


SHOT_LIST: dict[str, Shot] = {}
CONTENT: list[tuple] = []       # ("part", title) | ("chapter", key, title, fn)


def shot(name: str, script: str = "", start: str | None = None, size=WINDOW,
         crop=None, folder: str = ""):
    """A picture: the program started on ``start`` (a project ``prepare``
    made; none: an empty window), the script's steps done, the window
    saved. ``crop``: the part of it the guide shows unless a figure asks for
    another - ``around(...)`` for a dialog or a menu, or (left, top, right,
    bottom) in the window's pixels."""
    if name in SHOT_LIST:
        fail(f"two pictures are called '{name}'")
    SHOT_LIST[name] = Shot(name, script, start, size, crop, folder)


# In ``around``: every menu that is open, a right-click menu included.
MENUS = "(menus)"


def around(*names: str, margin: int = 16):
    """A crop that follows the program: the windows named, and ``margin``
    pixels round them. A name is the start of a window's title ("Import
    Options"; "Layers"), or MENUS. The program says where its windows are
    as it saves a picture, so a dialog that has grown is still shown whole,
    and one that did not open stops the build."""
    return ("around", names, margin)


def box_around(item: Shot, crop) -> tuple[int, int, int, int]:
    """``around(...)`` as (left, top, right, bottom) in ``item``'s picture."""
    _kind, names, margin = crop
    listed = item.path.with_suffix(".txt")
    if not listed.exists():
        fail(f"picture '{item.name}' has no list of its windows: take it "
             "again (without --pdf-only)")
    windows = []
    for line in listed.read_text(encoding="utf-8").splitlines():
        parts = line.split(" ", 5)
        if len(parts) == 6 and parts[0] == "window":
            windows.append((*(int(value) for value in parts[1:5]), parts[5]))
    boxes = []
    for name in names:
        if name == MENUS:
            found = [w for w in windows
                     if "##Menu_" in w[4] or w[4].startswith("##Popup_")]
        else:
            # A title, without the "##id" ImGui lets follow it.
            found = [w for w in windows
                     if w[4].split("##")[0].startswith(name)]
        if not found:
            there = ", ".join(sorted({w[4] for w in windows})) or "none"
            fail(f"picture '{item.name}': no window '{name}' in it "
                 f"(there are: {there})")
        boxes += found
    return (max(0, min(b[0] for b in boxes) - margin),
            max(0, min(b[1] for b in boxes) - margin),
            min(item.size[0], max(b[2] for b in boxes) + margin),
            min(item.size[1], max(b[3] for b in boxes) + margin))


def part(title: str):
    """The chapters that follow belong together under this heading."""
    CONTENT.append(("part", title))


def chapter(key: str, title: str):
    """The function below writes a chapter. ``key`` is what ref() and
    nothing else knows it by."""
    def register(write):
        if any(item[0] == "chapter" and item[1] == key for item in CONTENT):
            fail(f"two chapters are called '{key}'")
        CONTENT.append(("chapter", key, title, write))
        return write
    return register


def ref(key: str) -> str:
    """"chapter 12", for the chapter registered under ``key``."""
    number = 0
    for item in CONTENT:
        if item[0] != "chapter":
            continue
        number += 1
        if item[1] == key:
            return f"chapter {number}"
    fail(f"ref('{key}'): there is no such chapter")


def take_pictures(work: Path, only: set[str] | None, carry_on: bool):
    """Every picture (or the ones named). ``carry_on``: for working on this
    script - a picture that fails is noted and the rest are still taken,
    and the run fails at the end."""
    failures = []
    for item in SHOT_LIST.values():
        if only is not None and item.name not in only:
            continue
        try:
            taken = run_app(work / item.folder, item.script, item.path,
                            item.start, item.size,
                            what=f"picture '{item.name}'")
        except Failed as problem:
            if not carry_on:
                raise
            failures.append(str(problem))
            print(f"  {item.name:28s} FAILED")
            continue
        print(f"  {item.name:28s} {taken:5.1f} s")
    if failures:
        raise Failed("\n".join(failures))


class Page:
    """What a chapter's function writes with: the guide's blocks, and its
    pictures by the names ``shot`` gave them."""

    def __init__(self, guide):
        self.guide = guide

    def __getattr__(self, name):
        # h2, body, steps, bullets, table, tip.
        return getattr(self.guide, name)

    def _picture(self, name: str, crop):
        item = SHOT_LIST.get(name)
        if item is None:
            fail(f"the text shows a picture nobody takes: '{name}'")
        if not item.path.exists():
            fail(f"picture '{name}' has not been taken: run without "
                 "--pdf-only")
        item.used = True
        crop = item.crop if crop is None else crop
        if isinstance(crop, tuple) and crop and crop[0] == "around":
            crop = box_around(item, crop)
        return item.path, crop

    def figure(self, name: str, caption: str, crop=None, width=None):
        """A picture and its caption. ``crop`` overrides the shot's own
        ("whole": the whole window)."""
        path, crop = self._picture(name, crop)
        self.guide.figure(path, caption, None if crop == "whole" else crop,
                          width)

    def row(self, names: list[str], caption: str, crop=None):
        """Pictures side by side under one caption."""
        self.guide.row([self._picture(name, crop) for name in names], caption)

    def stack(self, parts: list[tuple[str, tuple]], caption: str):
        """Strips of pictures one under another, each (name, crop), under
        one caption: the menu bar and the status bar of one window, say."""
        self.guide.stack([self._picture(name, crop) for name, crop in parts],
                         caption)

    def map_and_status(self, name: str, caption: str, top: int | None = None):
        """The map of a picture (from ``top`` down, to leave out the upper
        part of it), and under it the status bar from its left end, where
        what the program says is written: the panels beside the map are
        left out."""
        wide = WINDOW[0] - MAP_LEFT
        top = MAP_TOP if top is None else top
        self.stack([(name, (MAP_LEFT, top, WINDOW[0], STATUS_BAR[1])),
                    (name, (0, STATUS_BAR[1], wide, STATUS_BAR[3]))], caption)


# The parts of the window, in its pixels.
MENU_BAR_RIGHT = (560, 0, 1280, 24)
STATUS_BAR = (0, 756, 1280, 780)
LISTS_PANEL = (0, 478, 307, 757)
MAP_LEFT, MAP_TOP = 307, 22

# The finished project open, passes 1 and 2 on the map.
FULL = dict(start="full.geolabel")
LINKED = dict(start="linked.geolabel")
LABELLED = dict(start="labelled.geolabel")
STARTED = dict(start="started.geolabel")
SEEN = ALEX + "; " + PASSES_12


# -----------------------------------------------------------------------------
part("Getting started")
# -----------------------------------------------------------------------------

@chapter("draft", "What this draft is")
def _draft(g):
    g.body("""This is the guide to the C++ draft of GeoLabeller. The draft is
        a second program beside the released GeoLabeller, which is written in
        Python. It does the labelling side of the work: imagery on a map,
        labels placed on it, the labels of one object linked across images,
        ways of working through a group of images one at a time, and the
        files that go to and from other people.""")
    g.body("""It reads and writes the same project files (.geolabel) as the
        Python app, so a project can go back and forth between the two.""")
    g.h2("What is not in it")
    g.bullets([
        "the Snippet Editor;",
        "Model Review;",
        "Suggest Confidence Ratings;",
        "the HDF5 export.",
    ])
    g.body("""Those four are in the Python app, which works on the same
        project files: do that part of the work there. A few things in this
        draft exist only for them - the list under **Labels > Edit Mask
        Names...**, the hard negative flag on an image - and the chapters
        that meet them say so.""")
    g.h2("Before starting")
    g.bullets([
        """It reads project files of format 5.3 only. An older project is
        opened and saved once in the Python app first.""",
        "Imagery is read from GeoTIFF files (.tif, .tiff).",
        """It installs as a program of its own, GeoLabeller (C++ draft),
        beside the Python app. Neither replaces the other, and each keeps
        its own settings: the user name, the list of recent projects and the
        switches in the menus are set in each.""",
    ])
    g.h2("About this guide")
    g.body("""Every picture was taken from the running program by the script
        that builds the guide, so the pictures show the version named on the
        cover. The imagery in them is invented: a harbour seen on four
        passes, a radar scene, a land-cover chart and a picture without
        georeferencing. The person labelling is called Alex.""")
    g.body("""Menu items are written **File > Save Project**, keys
        **Ctrl+S**. What the status bar says is quoted as it appears.""")


shot("window", SEEN + "; mode:label; move:600,330@pass_1", **FULL)


@chapter("window", "The window")
def _window(g):
    g.figure("window", """A project open: the menu bar, the Layers panel with
        three lists below it, the map inside its rulers, and the status
        bar.""")
    g.table([
        ("Menu bar", """File, Edit, Labels, Mode, View, Export and Help. At
            its right end: the mode the map is in, the **Class** box (the
            class the next label gets) and the **Description** box."""),
        ("Layers", f"""The project's images in their groups. An image is
            drawn while its box is ticked ({ref("layers")})."""),
        ("Labeled Images, Waypoints, Hard Negatives", f"""Three lists that
            share the place under Layers, a tab each ({ref("panels")},
            {ref("waypoints")})."""),
        ("The map", """The ticked images, with the labels and waypoints over
            them. Two rulers run along its top and its left side: the outer
            one counts metres from the edge of the view, the inner one gives
            longitude and latitude."""),
        ("Status bar", """On the left, what the program did last or what a
            mode is waiting for. On the right, where the pointer is, which
            image is under it, the pixel values there, and who is
            labelling."""),
    ], first=52)
    g.stack([("window", MENU_BAR_RIGHT), ("window", (560, 756, 1280, 780))],
            """The right end of the menu bar and of the status bar, from the
            picture above.""")
    g.body("""The title bar names the project file, with a * after the name
        while there are changes that have not been saved. While imagery in
        view is still being read from its file, a small turning mark shows
        in the top-left corner of the map.""")
    g.body("""A panel can be dragged by its tab to another edge of the
        window, or onto another panel to share its place, and the borders
        between panels drag. The arrangement is kept for the next start;
        **View > Reset Panel Layout** puts the panels back as they are in
        the picture.""")
    g.body("""Rest the pointer on a menu item and, for most of them, a line
        says what it does.""")


shot("empty", "", size=(1280, 420), crop=(400, 196, 1244, 282))


@chapter("first", "A first session")
def _first(g):
    g.figure("empty", """Started with nothing open, the map says how to
        begin.""")
    g.steps([
        f"""**File > Add Directory...** (Ctrl+Shift+O), and choose the folder
        that holds the imagery. Its images are listed in the Layers panel
        under a group named after the folder; none is drawn yet
        ({ref("adding")}).""",
        f"""Unfold the group with its arrow and tick the images to look at.
        Double-click an image's name to bring the view to it
        ({ref("layers")}).""",
        f"""**Labels > Edit Classes...**, and name the kinds of thing to be
        labelled ({ref("classes")}).""",
        f"""Give a user name when the program asks for one at its first
        start. It is recorded with each label; **File > Switch User...**
        changes it ({ref("classes")}).""",
        f"""Press **L** for Label mode, choose a class in the Class box or by
        its number key, and click on an object ({ref("placing")}).""",
        f"""**File > Save Project** (Ctrl+S). The first save asks where; the
        file's name ends in .geolabel ({ref("projects")}).""",
    ])
    g.body(f"""The chapters after these cover the same ground in order, then
        the labels of one object tied together across images
        ({ref("linking")}), a group of images worked through one at a time
        ({ref("cycle")} onwards), and work sent to other people
        ({ref("importing")}, {ref("exporting")}). The last chapters list
        every menu item ({ref("menus")}) and every key ({ref("keys")}).""")


# -----------------------------------------------------------------------------
part("Imagery")
# -----------------------------------------------------------------------------

shot("layers_added", "adddir:survey; wait; expand; show:5; leave")


@chapter("adding", "Adding imagery")
def _adding(g):
    g.h2("A folder")
    g.body("""**File > Add Directory...** (Ctrl+Shift+O) adds every GeoTIFF
        in a folder and in the folders inside it. The folder becomes a group
        in the Layers panel and each folder inside it a group within that
        one, with the images in the order of their names. While the files
        are read the status bar counts them (Reading image headers: 3 of 7),
        and it ends with how many were added (Loaded 7 of 7 image
        files).""")
    g.body("""Images added this way are not drawn until they are ticked: a
        folder may hold thousands of them. Added to an empty map, the view
        goes to the first of them; added to a map that has images already,
        the view stays where it is.""")
    g.figure("layers_added", """The demonstration's folder added, its groups
        unfolded and its first five images ticked: a land-cover chart and,
        south of it, four passes over a harbour.""")
    g.h2("Single files")
    g.body("""**File > Add GeoTIFF...** (Ctrl+O) adds the files that are
        picked, outside every group: drag them into a group afterwards if
        they belong in one. They are drawn at once and the view goes to the
        last of them. A file the project has already is left out, and the
        status bar says how many were (Skipped 2 already loaded image(s));
        one that cannot be read is named in a message.""")
    g.h2("Dropping files on the window")
    g.body("""A folder dropped on the window is added as Add Directory adds
        it, and .tif files as Add GeoTIFF adds them. A .geolabel file
        dropped on the window is opened as a project, after the question
        about unsaved changes if there are any.""")
    g.h2("Images without georeferencing")
    g.body("""An image with no georeferencing, or with a local coordinate
        system that has no place on the map, is added as a plain picture
        (the status bar says so for a local coordinate system). Plain
        pictures are listed under a group of their own,
        **Non-Georeferenced**, and are drawn apart from the map, measured in
        pixels: the status bar gives the pointer's place as Pixel: (x, y),
        the ruler measures in px, a label placed on one has no position on
        the ground, and no waypoint can be added there.""")
    g.h2("An image that cannot be read")
    g.body(f"""A file that is listed and then cannot be read when it is to
        be drawn - damaged, or no longer a GeoTIFF - is said once on the
        status bar, with the reason: Could not load pass_3.tif: (why). Use
        Locate Missing Images, or Free Group to retry. The program does not
        go on trying; **Free Group** on its group ({ref("layers")}) makes it
        try again. A file that is not there at all is another matter:
        {ref("missing")}.""")


shot("layers_group_menu", SEEN + "; rowmenu:harbour", crop=around("Layers", MENUS, margin=0), **FULL)
shot("layers_image_menu", SEEN + "; rowmenu:pass_2", crop=around("Layers", MENUS, margin=0), **FULL)
shot("layers_multi_menu", SEEN + "; rowmenu:pass_3,pass_4", crop=around("Layers", MENUS, margin=0),
     **FULL)
shot("remove_question", SEEN + "; rowmenu:harbour; pick:Remove",
     crop=around("Remove from Project"), **FULL)
shot("set_location", SEEN + "; rowmenu:harbour; pick:Set Location...; "
     "type:Hudson approaches", crop=around("Set Location"), **FULL)


@chapter("layers", "The Layers panel")
def _layers(g):
    g.body("""The panel lists every image of the project, in groups. Its
        first line counts them (7 images, 2 shown), and a group's row ends
        with how many of its images are shown: harbour (2/4).""")
    g.table([
        ("Arrow", "Folds a group away, or unfolds it."),
        ("Tick box", """Draws the image, or hides it. A group's box does the
            same for every image under it, and holds a square in place of
            the tick while only some of them are on."""),
        ("Click", f"""Selects the row; Ctrl+click adds a row to the selection
            or takes it out, Shift+click selects the run of rows from the
            last one clicked. The selected group is the one the cycle modes
            work through ({ref("cycle")}) and the one View > Display
            Settings opens on; selecting an image selects its group for
            both."""),
        ("Double-click", """An image: the view goes to it. A group: it folds
            or unfolds."""),
        ("Drag", """A row dragged onto a group goes into that group, at its
            end. Dragged onto an image, it goes into that image's group,
            in front of the image. Dragged onto the empty space below the
            rows, it leaves every group. A row that is part of a selection
            takes the whole selection with it."""),
        ("Colours", f"""An image whose file was not found is grey and marked
            (not found): see {ref("missing")}. The image a cycle is showing
            is yellow."""),
        ("Resting the pointer", "On an image: the path of its file."),
    ], first=40)
    g.h2("Right-click menus")
    g.row(["layers_group_menu", "layers_image_menu", "layers_multi_menu"],
          """Right-click on a group, on an image, and on one of several
          selected rows.""")
    g.table([
        ("New Group", """Asks for a name and adds an empty group, to drag
            rows into. It is also what a right-click on the empty space
            below the rows offers."""),
        ("Zoom to Layer", "An image's row: the view goes to that image."),
        ("Select all children, Unselect all children", """A group's row:
            ticks, or unticks, every image under the group."""),
        ("Expand All, Collapse All", """A group's row: unfolds, or folds,
            the group and every group inside it."""),
        ("Set Location...", """A group's row: one line of text for every
            image in the group - the name of the place, say. It is stored
            with each image in the project, and leaving it empty clears it.
            The Python app's HDF5 export carries it."""),
        ("Display Settings...", f"""A group's row: the bands and the
            brightness the group's images are drawn with
            ({ref("display")})."""),
        ("Preload Group", """A group's row: reads a picture of every image
            in the group now and keeps it in memory, so that each is drawn
            at once when it is shown. Worth doing before stepping through a
            group. The status bar counts (Preloading 12 of 40) with a
            **Cancel** button beside the count: what has been read by then
            is kept. At the end it says how many were read, and names the
            files that could not be."""),
        ("Free Group", """A group's row: lets go of the memory the group's
            images hold, and says how many it freed. They are read again
            when next shown."""),
        ("Turn on layers, Turn off layers", """Several rows selected: ticks,
            or unticks, the selected images."""),
        ("Remove", """Takes the image, the group's images or the selected
            images out of the project, with the labels on them."""),
    ], first=52)
    g.row(["set_location", "remove_question"], """Set Location asks for the
        text. Remove says what will go and asks first (a single image
        without labels is removed without a question).""")
    g.tip("""Remove is not undone by Ctrl+Z. The project file is not touched
        until it is saved, so closing without saving brings the images
        back.""", "Note")


shot("map_menu", SEEN + "; rclick:150,300@pass_1", crop=around(MENUS, margin=70),
     **FULL)
shot("pixel_values", ALEX + "; show:1; zoomlayer:1; move:300,200@landcover",
     **FULL)
shot("hover_snippet", SEEN + "; ctrl:down; move:670,500@pass_1; wait",
     crop=(640, 380, 1280, 680), **FULL)
shot("hover_menu", SEEN + "; menu:View/Hover Snippet (hold Ctrl)",
     crop=around(MENUS, margin=50), **FULL)


@chapter("map", "Moving round the map")
def _map(g):
    g.table([
        ("Mouse wheel", "Zooms in and out, in every mode."),
        ("Pan mode (P)", "Drag with the left button to move the map."),
        ("Label mode and the cycles", """Drag with the right button to move
            the map. (A right click that does not drag opens a menu.)"""),
        ("Ruler mode (R)", "Drag with the right button to move the map."),
        ("Layers panel", """Double-click an image, or right-click it > Zoom
            to Layer: the view goes to that image."""),
        ("Ctrl+G", f"Go to a latitude and longitude ({ref('goto')})."),
    ], first=52)
    g.h2("The map's right-click menu")
    g.body("""A right click on the map opens this menu in Pan mode, and in
        Label mode and the cycles wherever there is no label under the
        pointer (on a label, the label's own menu opens; on a waypoint's
        marker, the waypoint's).""")
    g.figure("map_menu", "A right click on pass_1, away from any label.")
    g.table([
        ("Add waypoint here", f"""A waypoint at the place clicked
            ({ref("waypoints")}). On a plain picture the item is grey: a
            waypoint needs a place on the ground."""),
        ("Select layers in view", """Ticks every image the view touches,
            hidden ones included."""),
        ("Unselect layers outside view", """Unticks every image the view
            does not touch."""),
        ("Unselect layer (name)", "Hides the image under the pointer."),
        ("Hard negative source (name)", f"""Flags the image under the
            pointer, or takes the flag off ({ref("panels")})."""),
    ], first=58)
    g.h2("Where the pointer is, and what is under it")
    g.body("""The right end of the status bar follows the pointer: its
        longitude and latitude, the image under it (its group and name) and,
        with **View > Pixel Values in Status Bar** ticked, the value of
        every band of that image at that pixel. Over ground with no image
        the bar names the nearest one. On a plain picture the place is given
        in pixels.""")
    g.figure("pixel_values", """The pointer on the land-cover chart, an image
        of one band with a colour table: the status bar gives the value and,
        in a small square, the colour the table gives it.""",
             crop=(300, 470, 1280, 780))
    g.body("""The values are the file's own, read from the file as the
        pointer rests; nothing done in Display Settings changes them. The
        switch is on to begin with.""")
    g.h2("A label's snippet beside the pointer")
    g.body("""Hold **Ctrl** and rest the pointer on a label: a small picture
        of the image round that label opens beside the pointer, drawn as
        the group's Display Settings draw it, with the label's class, its
        image and its description under it. It goes when the pointer leaves
        the label, when Ctrl is let go, or when a button is pressed. The
        picture is read from the label's own image whether that image is
        ticked or not, so it is a quick look at a label whose image is not
        on the map.""")
    g.figure("hover_snippet", """Ctrl held, the pointer resting on the
        ferry's label on pass_1.""")
    g.figure("hover_menu", "View > Hover Snippet (hold Ctrl).")
    g.table([
        ("Off", "No snippet opens."),
        ("96 px, 128 px, 192 px, 256 px", """How many pixels across the
            snippet is; 128 to begin with."""),
        ("Oriented as on the map", f"""Ticked, as it is to begin with, the
            snippet is turned north up, the way the map shows the image, and
            its caption says so. Unticked, it is shown as the pixels lie in
            the file. In Waterfall ({ref("waterfall")}), where the map
            itself shows the image as stored, the snippet does too."""),
    ], first=58)
    g.body("The size and the switch are kept for the next start.")


shot("display", ALEX + "; rowmenu:radar; pick:Select all children; "
     "zoomlayer:7; leave; rowmenu:radar; pick:Display Settings...; leave",
     crop=around("Display Settings", margin=70), **FULL)
shot("display_range", ALEX + "; rowmenu:radar; pick:Select all children; "
     "zoomlayer:7; leave; rowmenu:radar; pick:Display Settings...; leave; "
     "display:values:0,20000", crop=around("Display Settings", margin=70), **FULL)
shot("display_chart", ALEX + "; show:1; zoomlayer:1; rowmenu:chart; "
     "pick:Display Settings...; leave; display:single; display:band:1",
     crop=around("Display Settings", margin=70), **FULL)


@chapter("display", "Display Settings")
def _display(g):
    g.body("""Display Settings choose which bands a group's images are drawn
        with, which values are drawn black and which white, and the
        brightness, contrast and gamma of each channel. They are for looking
        only - as the window says, exports keep the raw pixels - and they
        belong to a group: every image under the group is drawn the same
        way, unless a group inside it has settings of its own.""")
    g.body("""Open them from a group's row in the Layers panel (right-click >
        **Display Settings...**), or with **View > Display Settings...**
        (Ctrl+D) for the group that is selected. With no group selected a
        message asks for one. The window reads one of the group's images -
        the first that is found - for what it shows about the imagery: its
        bands, the values it holds and a histogram of each band. Every
        change is drawn on the map as it is made.""")
    g.figure("display", """The radar group: one band of 16-bit values, drawn
        between the 2nd and the 98th percentile of each image. Under each
        channel's name, the histogram of its band and the line the three
        sliders make.""")
    g.table([
        ("Show", """**A band for red, green and blue**: three bands, whose
            numbers are in the Bands row (the file's first three to begin
            with). **One band as grayscale**: a single band, in grey."""),
        ("Colour table", """For a file with a colour table, shown as One
            band: ticked, the band is drawn in the table's colours, which
            is how such a file is drawn to begin with, and the stretch below
            does not apply. The **Legend** row lists the values the image
            holds, each with its colour and its share of the pixels."""),
        ("Percentiles", """The values spread from black to white are taken
            from each image: from the low percentile of each band's values
            to the high one, 2 and 98 to begin with. What lies outside is
            clipped."""),
        ("Values", """The same range typed as two values, the same for
            every band and every image of the group. **Sampled range**
            fills in the lowest and the highest value the window read. For
            imagery stored as a fraction, 0 to 1 draws it as it is."""),
        ("The line below", """What the image holds: its type and the values
            that were sampled. For 8-bit imagery it says that the image is
            drawn as stored: the stretch applies to 16-bit and
            floating-point imagery."""),
        ("Brightness, Contrast, Gamma", """A slider and a number box of each
            for every channel. The white line over the histogram shows what
            they do to the band's values."""),
        ("Hide this channel", """With three bands: draws that channel as
            black. Its sliders are kept for when it comes back."""),
        ("Auto, Reset", """A channel's own: **Auto** sets its sliders to
            spread the band's 2nd to 98th percentile over the whole range
            from black to white; **Reset** puts them back to brightness 0,
            contrast 0, gamma 1."""),
        ("Auto All, Reset All", """Auto for every channel that is not
            hidden; and everything in the window back to how the program
            draws imagery when nothing has been set."""),
        ("OK", "Keeps what is showing as the group's settings."),
        ("Cancel", """Puts back what the group had when the window opened.
            Escape and the window's own X do the same."""),
    ], first=52)
    g.figure("display_range", """The same scene with one range of values, 0
        to 20000, in place of the percentiles.""")
    g.figure("display_chart", """The land-cover chart's group: one band,
        drawn through the file's own colour table, with its legend.""")
    g.body("""A group that has no settings of its own takes those of the
        group it is in. The settings are saved in the project. Changing them
        is not a step that Ctrl+Z undoes: open the window again and use
        **Reset All**, then OK.""")


# -----------------------------------------------------------------------------
part("Labelling")
# -----------------------------------------------------------------------------

shot("edit_classes", SEEN + "; dialog:classes", crop=around("Edit Classes"),
     **FULL)
shot("edit_descriptions", SEEN + "; dialog:descriptions",
     crop=around("Edit Descriptions"), **FULL)
shot("rename_class", SEEN + "; dialog:rename; type:ship",
     crop=around("Rename Class"), **FULL)
shot("switch_user", SEEN + "; dialog:user", crop=around("User Name"), **FULL)


@chapter("classes", "Classes, descriptions and the user name")
def _classes(g):
    g.h2("Classes")
    g.body("""Every label has a class. **Labels > Edit Classes...** is the
        list of them: add one with **Add class** and type its name, move a
        row with its arrows, take one out with Remove. Empty rows and a
        name given twice are dropped when OK is pressed.""")
    g.row(["edit_classes", "edit_descriptions"], """Edit Classes and Edit
        Descriptions are the same kind of list.""")
    g.bullets([
        """The class the next label gets is the one in the **Class** box at
        the right of the menu bar. Choose it there, or press the number of
        its place in the list: **1** to **9**.""",
        """A class's colour goes with its place in the list; its labels are
        drawn in it.""",
        """Taking a class off the list deletes the labels that have it. The
        program says how many and asks first.""",
        """A name typed over another in this list is a class taken off and
        another added, as the window says: its labels would go. To change a
        class's name and keep its labels, use Rename Class, below.""",
        """The name hard_negative is kept for the negative examples of the
        Python app's HDF5 export, and is refused as a class, here and in
        Rename Class.""",
    ])
    g.h2("Rename Class")
    g.body("""To change a class's name on the labels that already have it,
        use **Labels > Rename Class...**: pick the class, type the new name,
        press Rename. The window says how many labels have the class. The
        class keeps its place in the list, and so its colour and its number
        key. If the new name is a class already, the two are merged into it,
        after a question that says how many labels each has.""")
    g.figure("rename_class", "Rename Class, about to turn vessel into ship.")
    g.h2("Descriptions")
    g.body("""A label may carry a line of description. **Labels > Edit
        Descriptions...** keeps a list of ready-made ones. The one showing
        in the **Description** box of the menu bar is given to every label
        placed, until another is chosen:""")
    g.table([
        ("Shift+1 to Shift+9", """The description at that place in the list.
            The same key again goes back to none."""),
        ("Shift+0", "None: new labels get no description."),
    ], first=40)
    g.body(f"""A few words over the map confirm each change (Description: at
        anchor). A label's own description can be written or changed
        afterwards from its menu ({ref("placing")}).""")
    g.h2("Mask names")
    g.body("""**Labels > Edit Mask Names...** is a third list of the same
        kind: the names the Python app's Snippet Editor offers when a mask
        is added. This draft keeps the list in the project and does nothing
        else with it.""")
    g.h2("The user name")
    g.body("""Each label records who placed it. The program asks for a user
        name the first time it starts, and **File > Switch User...** changes
        it: a name, not a login, with no password. It is shown at the right
        end of the status bar (User: Alex; User: not set until one is
        given), and resting the pointer on a label says who placed it.""")
    g.figure("switch_user", "File > Switch User...")


shot("label_placed", ALEX + """
    rowmenu:pass_1,pass_2; pick:Turn on layers; select:survey/harbour
    zoomlayer:3; mode:label
    class:1; click:230,330@pass_2
    class:2; click:830,760@pass_2
    class:3; click:540,420@pass_2
    class:1; description:2; click:1040,260@pass_2; move:1040,260@pass_2
""", **STARTED)
shot("label_menu", SEEN + "; mode:label; rclick:300,670@pass_1",
     crop=around(MENUS, margin=60), **LABELLED)
shot("change_class", SEEN + "; mode:label; rclick:300,670@pass_1; "
     "menu:Change Class", crop=around(MENUS, margin=60), **LABELLED)
shot("description_prompt", SEEN + "; mode:label; rclick:300,670@pass_1; "
     "pick:Description...; type:Moored at the coal quay, hold empty",
     crop=around("Label Description"), **LABELLED)
shot("move_question", SEEN + "; mode:label; rclick:995,370@pass_1; pick:Move; "
     "click:980,400@pass_2", crop=around("Move Label to Another Image"), **LABELLED)


@chapter("placing", "Placing and changing labels")
def _placing(g):
    g.h2("Placing a label")
    g.steps([
        "Tick the image, and bring the object into view.",
        "Press **L**, or choose **Mode > Label**.",
        """Choose the class: in the Class box, or by its number key. Choose
        a description, if the labels are to have one.""",
        "Click on the object.",
    ])
    g.body("""The label goes on the image that is under the click - where
        images overlap, the one drawn on top - and the status bar says what
        was added and where (Added label: vessel at (-74.001286, 40.710859)
        on pass_2). A click on a part of an image that holds no picture, the
        empty corner of a turned image for one, adds nothing and says so. A
        click beside every image adds nothing.""")
    g.figure("label_placed", """Four labels placed on pass_2 in Label mode.
        The pointer rests on the last: it says the label's description and
        who placed it.""")
    g.body("""A label is drawn as a disc in its class's colour with the
        class's name beside it. A label that has a place on the ground stays
        on the map when its image is unticked; a label on a plain picture is
        drawn only while the picture is.""")
    g.body("""With more than 1,500 labels in view at once the names are left
        off and the discs are drawn more plainly, so that a map of many
        thousands of labels still moves freely. Zoom in and they are drawn
        in full again.""")
    g.h2("A label's menu")
    g.body("""Right-click a label, in Label mode or in a cycle, for its menu.
        In a cycle, Ctrl+click on the label opens it too. The first line is
        the label's number and class.""")
    g.row(["label_menu", "change_class"], """The menu of a barge's label,
        and its Change Class list.""")
    g.table([
        ("Link with..., Link by Box...", f"""Tie this label to others of the
            same object ({ref("linking")})."""),
        ("Move", """The next left click is the label's new place; a right
            click or Escape leaves it where it was. A click that is on no
            image is not taken, and the move goes on waiting."""),
        ("Description...", """A box to write the label's description in, or
            to change it. Ctrl+Enter stores it, as OK does; storing nothing
            clears it."""),
        ("Group ID...", f"""A name shared by the labels of one object
            ({ref("linking")})."""),
        ("Change Class", """The classes, the label's own ticked. Choosing
            another gives it to the label and, when the label is linked, to
            every label of its object."""),
        ("Toggle Image Visibility", """Hides the image the label is on, or
            shows it."""),
        ("Remove Label", "Deletes the label. Ctrl+Z brings it back."),
    ], first=52)
    g.figure("description_prompt", "Description... on the barge's label.")
    g.h2("Moving a label onto another image")
    g.body("""Where images overlap, a moved label stays on its own image
        whenever the click is on that image. A click that is only on another
        image moves the label to that image, which is seldom what a small
        correction meant, so the program asks first. What the label would
        lose is named in the question: masks painted on it and a heading
        measured on it in the Python app belong to the old image's pixels.
        """)
    g.figure("move_question", """A label of pass_1 moved to a place only
        pass_2 covers.""")
    g.body("""The box in the question, and **Labels > Warn Before Moving a
        Label to Another Image**, are the same switch: untick either and
        such moves are made without a question.""")
    g.h2("Removing every label")
    g.body("""**Labels > Clear All Labels** deletes every label of the
        project, after a question that says how many. Ctrl+Z brings them
        back.""")


shot("link_with", SEEN + "; mode:label; rclick:670,500@pass_1; "
     "pick:Link with...; move:410,650@pass_2", **LABELLED)
shot("link_done", SEEN + "; mode:label; rclick:670,500@pass_1; "
     "pick:Link with...; click:410,650@pass_2; leave", **LABELLED)
shot("link_box", SEEN + "; mode:label; rclick:995,370@pass_1; "
     "pick:Link by Box...; hold:940,320,1080,420@pass_1", **LABELLED)
shot("chain_link", SEEN + "; mode:label; chain:on; click:490,180@pass_1; "
     "click:230,330@pass_2; leave", **LABELLED)
shot("label_menu_linked", SEEN + "; mode:label; rclick:670,500@pass_1",
     crop=around(MENUS, margin=70), **FULL)
shot("view_menu_markers", SEEN + "; menu:View/Label Markers",
     crop=around(MENUS, margin=50), **FULL)
MARKERS = (820, 320, 1240, 500)
shot("markers_every", SEEN + "; markers:every", crop=MARKERS, **FULL)
shot("markers_dots", SEEN + "; markers:dots", crop=MARKERS, **FULL)
shot("markers_one", SEEN + "; markers:one", crop=MARKERS, **FULL)


@chapter("linking", "Linking the labels of one object")
def _linking(g):
    g.body("""The same object is often on several images: a ship seen on two
        passes has a label on each. Linking says that those labels are one
        object. Linked labels are drawn with a ring round the disc, the same
        colour for every label of the object, and the Labeled Images panel
        lists them together. There are three ways to link by hand, and a
        cycle can do it as the labels are placed.""")
    g.h2("Link with...")
    g.steps([
        "Right-click a label > **Link with...**. The label gets a thick "
        "yellow ring and the status bar waits for the other.",
        "Click the other label. Drag with the right button, or use the "
        "wheel, to bring it into view first if need be.",
    ])
    g.figure("link_with", """Link with... chosen on the ferry's label on
        pass_1 (ringed in yellow), the pointer on its label on pass_2.""")
    g.map_and_status("link_done", """After the click: both labels have the
        object's ring, and the status bar counts the object's labels.""",
                     top=300)
    g.body("""A click that is not on another label, a right click, or Escape
        ends it with nothing linked. Linking a label to one that is linked
        already adds it to that object; linking two labels that each belong
        to an object makes the two objects one.""")
    g.h2("Link by Box...")
    g.body("""Right-click a label > **Link by Box...**, then drag a box with
        the left button: every label inside the box is linked to the label
        the menu was opened on. A box that catches nothing leaves the tool
        waiting for another; a right click or Escape gives up.""")
    g.map_and_status("link_box", """The box being dragged round the trawler's
        two labels.""", top=200)
    g.h2("Chain Link")
    g.body("""For many objects in a row, **Mode > Chain Link** (K) turns
        clicks into links, in Label mode and in the cycles. The first label
        clicked starts a chain; every label clicked after it is linked to
        it, at once. **N** ends the chain and starts another with the next
        click. **K** again or Escape leaves the tool, keeping what was
        linked. While it is on, a click places no label, and the menu bar
        says so: Mode: Label + Chain Link.""")
    g.figure("chain_link", """Chain Link on: the coaster's two labels
        clicked one after the other.""")
    g.h2("A linked label's menu")
    g.figure("label_menu_linked", """The menu of a linked label has two more
        items.""")
    g.table([
        ("Unlink", """Takes this label out of its object. The object's other
            labels stay linked to each other."""),
        ("Cycle This Object's Images", f"""Steps through the images the
            object is labelled on ({ref("objectcycle")})."""),
        ("Group ID...", """A name for the object - a ship's name, say - held
            by every one of its labels. It shows when the pointer rests on
            a label (Group: Aurora) and is cleared by storing nothing."""),
    ], first=52)
    g.h2("Label Markers: one marker for an object")
    g.body("""Where the labels of one object lie on top of each other, the
        map gets crowded. **View > Label Markers** chooses what is drawn
        for a linked object:""")
    g.figure("view_menu_markers", "View > Label Markers.")
    g.table([
        ("Every Label", "Every label is a marker of its own, linked or not."),
        ("One per Object, the Rest as Dots", """One of the object's labels
            is drawn in full, with the number of the object's labels after
            the class (vessel ×3); the others are small dots, still there
            to click."""),
        ("One per Object", """One marker for the object and nothing for its
            other labels."""),
    ], first=58)
    g.row(["markers_every", "markers_dots", "markers_one"], """The ferry,
        labelled on three images, and the trawler, on two: Every Label; One
        per Object, the Rest as Dots; One per Object.""")
    g.body("""The label drawn in full is the one on the image a cycle is
        showing; otherwise the one last asked for from a panel; otherwise
        the one on the topmost image that is shown.""")


shot("edit_menu", SEEN + "; mode:label; class:3; click:540,420@pass_2; "
     "rclick:300,670@pass_1; pick:Remove Label; undo; leave; menu:Edit",
     crop=around(MENUS, margin=24), **LABELLED)


@chapter("undo", "Undo and redo")
def _undo(g):
    g.body("""**Edit > Undo** (Ctrl+Z) takes back the last change to the
        project, and **Edit > Redo** (Ctrl+Y, or Ctrl+Shift+Z) makes it
        again. The two menu items name the step they would take.""")
    g.figure("edit_menu", """After placing a label, removing another and
        pressing Ctrl+Z once.""")
    g.body("These are the steps that can be undone:")
    g.bullets([
        """labels: placing, moving and removing one; describing it; changing
        its class or its Group ID; linking and unlinking; Clear All Labels;
        the removals made in Clean Close Labels;""",
        """the lists: Edit Classes, Rename Class, Edit Descriptions, Edit
        Mask Names;""",
        """images: Set Location, the hard negative flag, Remove Missing
        Images, Re-seat Labels to Imagery;""",
        "waypoints: adding, renaming, removing and importing them;",
        "Import Ground Truth.",
    ])
    g.body("""What one action does is one step: the links made by one box of
        Link by Box come back together. A label placed at a cycle's stop and
        linked there is two steps, so that Ctrl+Z can take the link back and
        keep the label.""")
    g.body("""Not undone by Ctrl+Z: which images are ticked, the order and
        grouping of the Layers panel, Display Settings, adding images, and
        removing images from the Layers panel. The steps are forgotten when
        a project is opened or started, and when Locate Missing Images
        gives images new paths.""")


shot("hard_negative_menu", ALEX + "; rowmenu:pass_3,pass_4; "
     "pick:Turn on layers; select:survey/harbour; zoomlayer:5; leave; "
     "rclick:400,450@pass_4", crop=around(MENUS, margin=60), **FULL)
shot("hard_negatives_panel", SEEN + "; panel:Hard Negatives",
     crop=LISTS_PANEL, **FULL)


@chapter("panels", "Labeled Images and Hard Negatives")
def _panels(g):
    g.h2("Labeled Images")
    g.row(["window", "hard_negatives_panel"], """The Labeled Images panel
        and the Hard Negatives panel.""", crop=LISTS_PANEL)
    g.body("""The panel lists every label, under the object it belongs to. An
        object's row starts with the first letters of the object's
        identifier and ends with the number of its labels: (3) is one
        object labelled three times, and a label that is linked to nothing
        is an object of one. A label's row gives its number, its image and
        its class: #6: pass_1 [vessel].""")
    g.table([
        ("Arrow", "Folds an object's labels away, or unfolds them."),
        ("Tick box", """A label's: draws its image, or hides it - the same
            box as the image's in the Layers panel. An object's: ticked
            while any of its images is shown, and shows or hides all of
            them."""),
        ("Double-click a label", """Shows the label's image and brings the
            view to the label."""),
        ("Right-click a label", """**Zoom to Label** does the same;
            **Zoom to Layer** shows its image and brings the view to the
            whole of it."""),
        ("Right-click an object", """**Select all** shows every image the
            object is labelled on; **Unselect all** hides them. An object
            of several labels also has **Zoom to Label**, which goes to its
            first."""),
        ("Resting the pointer", """On a label: its image's path, and its
            longitude and latitude."""),
    ], first=48)
    g.h2("Hard negative sources")
    g.body("""An image known to hold none of the classes can be flagged as a
        hard negative source. The flag is for the Python app, whose HDF5
        export cuts its negative examples from such images; this draft sets
        the flag, shows it and saves it.""")
    g.figure("hard_negative_menu", """A right click on pass_4, open water
        with nothing to label. The tick says the image is flagged.""")
    g.body("""Right-click the map over the image > **Hard negative source
        (name)** sets the flag, and the same item takes it off. The Hard
        Negatives panel lists the flagged images with their groups.
        Double-click a row there, or right-click it > **Zoom to Layer**, to
        show the image and go to it; right-click > **Remove hard negative
        flag** takes the flag off.""")


shot("labels_menu", SEEN + "; menu:Labels", crop=around(MENUS, margin=50), **FULL)
shot("clean", SEEN + "; mode:label; class:1; click:416,655@pass_2; leave; "
     "dialog:clean; clean:find", crop=around("Clean Close Labels"), **LABELLED)


@chapter("tidy", "Clean Close Labels")
def _tidy(g):
    g.body("""Two labels a few pixels apart on one image are usually one
        object labelled twice. **Labels > Clean Close Labels...** finds such
        pairs and shows them one at a time, to remove one, both or
        neither.""")
    g.figure("clean", """One pair found on pass_2: two vessel labels 7.8
        pixels apart. Each picture is of one label of the pair, marked with
        a yellow cross; the blue ring is where the other one lies.""",
             width=132.0)
    g.steps([
        """Set what counts as close: **Centres within** so many pixels of
        the image; pairs of **Any classes**, **The same class only** or
        **Different classes only**; and whether to **Include linked
        pairs**, two labels that are one object already.""",
        "Press **Find**. The line below says how many pairs there are.",
        """For each pair, decide with the buttons or their keys. The two
        labels are described under the two pictures, left and right: class,
        pixel, number, description, and who placed it.""",
    ])
    g.table([
        ("Remove left (1), Remove right (2)", "Deletes that label of the pair."),
        ("Remove both (3)", "Deletes the two."),
        ("Keep both (K)", "Leaves them and goes to the next pair."),
        ("Previous, Next", """The pair before and the pair after; the Left
            and Right arrow keys do the same, and so do P and N."""),
        ("Show on map", "Shows the label's image and goes to the label."),
        ("Chip", """The size, in pixels of the image, of the piece of the
            image shown round each label."""),
        ("Close", "Closes the window; Escape does too."),
    ], first=58)
    g.body("""The keys work while the window is the one in front. Each
        removal is a step Ctrl+Z undoes, and the window stays open while
        the map is used: a pair whose label has gone meanwhile leaves the
        list.""")


# -----------------------------------------------------------------------------
part("Working through many images")
# -----------------------------------------------------------------------------

shot("mode_menu", SEEN + "; menu:Mode", crop=around(MENUS, margin=50), **FULL)
shot("cycle", ALEX + "; select:survey/harbour; mode:cycle; next", **FULL)
shot("cycle_end", ALEX + "; select:survey/harbour; mode:cycle; next; next; "
     "next; next", **FULL)


@chapter("cycle", "Cycle: a group one image at a time")
def _cycle(g):
    g.body("""A cycle shows the images of a group one after another, each
        framed whole, so that every one of them is looked at once. It is a
        labelling mode: a left click places a label exactly as in Label
        mode, and a right click on a label opens its menu.""")
    g.steps([
        "In the Layers panel, click the group (or one of its images).",
        "Press **C**, or choose **Mode > Cycle**.",
        """Press **Space** for the next image and **Ctrl+Space** for the one
        before. Held down, Space keeps stepping.""",
    ])
    g.figure("cycle", """The second image of the harbour group in Cycle
        mode. The menu bar names the group, the status bar counts the
        images, and the image's row in the Layers panel is yellow.""")
    g.bullets([
        """The run starts at the bottom image of the group and goes up the
        list.""",
        """Each step ticks its image and unticks the one before it. An image
        that was ticked before the cycle came to it is left on.""",
        """The labels of the image being shown have small white corners
        round them, to tell them from the labels of images that overlap
        it.""",
        """A group that holds groups is stepped through as one run, every
        image under it.""",
        "The next image is read ahead, so a step does not wait for the file.",
    ])
    g.h2("The end of the run")
    g.figure("cycle_end", """Space on the last image: the run stays there
        and says so.""", crop=(307, 22, 1280, 250))
    g.body("""At the last image the status bar reads End of group: Layer 4/4
        - Ctrl+Space=prev, C=start again. **C** there starts the group
        again from its first image. Ctrl+Space on the first image says
        Start of group.""")
    g.h2("Leaving and coming back")
    g.body("""Another mode's key leaves the cycle - **P** to pan, **R** to
        measure - and **C** comes back to the image it was on (Cycle
        resumed). Each cycle mode remembers its own place. With another
        group selected, C starts on that group instead. Pressing C in the
        middle of a run does nothing, so a stray key does not lose the
        place.""")
    g.h2("The cycle modes")
    g.figure("mode_menu", "The Mode menu.")
    g.table([
        ("Cycle (C)", "Every image of the selected group."),
        ("View Cycle (V)", f"""The group's images that are on screen
            ({ref("viewcycle")})."""),
        ("Labeled Cycle (Shift+C)", f"""The group's images that have labels
            ({ref("viewcycle")})."""),
        ("Object Cycle (Shift+O)", f"""The images one linked object is on
            ({ref("objectcycle")})."""),
        ("Waterfall (W)", f"""Every image of the group, each drawn as it is
            stored in its file ({ref("waterfall")})."""),
    ], first=52)
    g.body(f"""Space and Ctrl+Space step all five, all five place labels, and
        all five can stop at objects labelled on other images
        ({ref("stops")}).""")


shot("view_cycle", SEEN + "; mode:view", **FULL)
shot("labeled_cycle", ALEX + "; select:survey/harbour; mode:labeled", **FULL)


@chapter("viewcycle", "View Cycle and Labeled Cycle")
def _viewcycle(g):
    g.h2("View Cycle")
    g.body("""**V**, or **Mode > View Cycle**, steps through the images of
        the selected group that reach into the view - hidden ones too. It
        answers the question: what else covers the place I am looking at?
        Zoom or pan to the place, select the group, press V.""")
    g.stack([("view_cycle", (400, 0, 1280, 24)),
             ("view_cycle", (0, 756, 880, 780))],
            """View Cycle started with pass_1 filling the view: three of the
            group's four images reach into it.""")
    g.bullets([
        """Each step shows its image whole, as Cycle does, so the view moves
        with the steps.""",
        """At the end of the run, **V** runs the same images again while the
        view has not been moved since; once it has been panned or zoomed, V
        takes the images that are on screen then.""",
        """Left for another mode and come back to, the run goes on from the
        image it was on, as long as that image is still on screen.""",
        """With no group selected, or none of the group's images on screen,
        the status bar says what is missing.""",
    ])
    g.h2("Labeled Cycle")
    g.body("""**Shift+C**, or **Mode > Labeled Cycle**, steps through the
        images of the selected group that have at least one label: a way of
        going back over what has been labelled, without the images that
        have nothing on them.""")
    g.stack([("labeled_cycle", (400, 0, 1280, 24)),
             ("labeled_cycle", (0, 756, 880, 780))],
            """Labeled Cycle on the harbour group: three of its four images
            have labels.""")
    g.body("""Left and come back to, it resumes on the image it was on while
        that image still has labels.""")


shot("object_cycle", ALEX + "; select:survey/harbour; zoomlayer:2; "
     "mode:label; move:670,500@pass_1; mode:object", **FULL)


@chapter("objectcycle", "Object Cycle: one object's images")
def _objectcycle(g):
    g.body("""Object Cycle steps through the images that one linked object
        is labelled on, to compare how each of them shows it.""")
    g.steps([
        """Point at one of the object's labels and press **Shift+O**; or
        right-click the label > **Cycle This Object's Images**.""",
        "Press **Space** and **Ctrl+Space** to step, as in the other cycles.",
    ])
    g.figure("object_cycle", """Object Cycle started from the ferry's label
        on pass_1. The menu bar names the object by its class and Group ID
        and counts its images.""")
    g.bullets([
        """The run opens on the image of the label it was started from, and
        takes the object's images in the order of their names. An image the
        object is labelled on twice is one step.""",
        """Each step shows its image whole and draws the object's label on
        that image.""",
        """A label that is linked to nothing has no other image to go to,
        and the status bar says so.""",
        """Images whose files are not found are left out, and counted in the
        menu bar.""",
        """**Mode > Object Cycle** goes back to an Object Cycle that was
        left for another mode. With none to go back to, the status bar says
        how to start one.""",
    ])
    g.body(f"""With the stops of {ref("stops")} switched on, Object Cycle
        also visits the images that cover the object's place and have no
        label of it yet, and goes straight to the place on each.""")


shot("waterfall", ALEX + "; select:survey/harbour; mode:waterfall; next",
     **FULL)


@chapter("waterfall", "Waterfall: images as they are stored")
def _waterfall(g):
    g.body("""On the map every image is turned so that north is up.
        Waterfall steps through a group like Cycle, but draws each image as
        its pixels are stored in the file: the first row at the top, nothing
        turned. It is for imagery that reads best the way it was
        recorded.""")
    g.steps([
        """Select a group that holds images only, no groups, and press
        **W** (**Mode > Waterfall**).""",
        "Press **Space** and **Ctrl+Space** to step.",
    ])
    g.figure("waterfall", """pass_3 in Waterfall. The file stores this pass
        turned, so the ships lie at another angle than on the map. The
        rulers count metres; there are no degrees to show.""")
    g.bullets([
        """One image is shown at a time, framed whole. The images of the
        group that were ticked are hidden while the mode is on, and come
        back when it is left.""",
        """A click places a label as in the other modes. Its longitude and
        latitude come from the file's georeferencing, so the label is at
        the same place on the map.""",
        """Labels that other images of the group put on the same ground are
        drawn as hollow rings.""",
        "The ruler measures on the ground here too.",
        """Entered from another cycle on one of the group's images, it opens
        on that image. Left for another mode, the view goes to the same
        image on the map, which stays ticked.""",
        """A double-click on one of the group's images in the Layers panel,
        or Zoom to Layer on it, goes to that image without leaving
        Waterfall.""",
        """A group that holds groups is refused, with a line on the status
        bar.""",
    ])


shot("cycling_menu", SEEN + "; stops:on; menu:View/Cycling",
     crop=around(MENUS, margin=50), **FULL)
STOPS = ALEX + "; stops:on; select:survey/harbour; mode:cycle; next; next"
shot("stop", STOPS, **LINKED)
shot("stop_linked", STOPS + "; click:454.5,147.9@pass_3; leave", **LINKED)
shot("stop_whole", STOPS + "; click:454.5,147.9@pass_3; leave; next; next; "
     "next", **LINKED)


@chapter("stops", "Stops at objects labelled on other images")
def _stops(g):
    g.body("""Once an object has been labelled on one image, the program
        knows where on the ground it is, and so where it ought to be on
        every other image that covers that ground. With **View > Cycling >
        Stop at Objects Labelled on Other Images** ticked, a cycle uses
        this: on each image it goes, one after another, to the objects that
        other images have labelled and this image has not.""")
    g.figure("cycling_menu", "View > Cycling, with both switches on.")
    g.h2("What a step does with the stops on")
    g.steps([
        """Space shows the next image and goes straight to its first stop:
        the view closes in on the place, and the Class box takes the
        object's class.""",
        """Look. If the object is there, click on it: the label is placed
        and linked to the object.""",
        """Space goes to the image's next stop. After the last, one more
        Space shows the whole image, to look for anything no other image
        has labelled yet.""",
        "Space again goes to the next image.",
    ])
    g.figure("stop", """Cycle at a stop on pass_3: the ferry, labelled on
        two other images and named Aurora there. The status bar says which
        stop of the image this is.""")
    g.figure("stop_linked", """A click on the ferry: the new label is linked
        to the object, which is now on three images.""")
    g.stack([("stop_whole", (0, 756, 1000, 780))], """After the last stop of
        an image, the status bar at the whole-image look.""")
    g.bullets([
        """An image with no such objects is shown whole, as without the
        switch.""",
        """Ctrl+Space goes back through the stops the same way.""",
        """An object stops being a stop on an image once it is labelled
        there.""",
        """Away from a stop - at the whole-image look, or on an image
        without stops - the Class box goes back to the class that was
        chosen by hand. Choosing a class at a stop, in the box or by its
        number, makes that the class chosen by hand.""",
        """Zoom in or out at a stop and the stops after it open at that
        zoom.""",
    ])
    g.h2("Linking at a stop")
    g.body("""**View > Cycling > Link a New Label to the Stop's Object** is
        on to begin with, and can be changed only while the first switch is
        on. With it on, a label placed at a stop, on the image being shown
        and of the object's class, joins the object, and the status bar
        says so: Added vessel and linked it to the object at this stop, now
        on 3 images (Ctrl+Z unlinks it). A label of another class is placed
        and not linked, and the status bar says that too. Ctrl+Z once takes
        the link back and keeps the label; twice takes the label too.""")
    g.h2("In the other cycles")
    g.body(f"""View Cycle, Labeled Cycle and Waterfall stop the same way.
        Object Cycle already has its object: with the switch on it visits
        the images that cover the object's place as well as those that
        label it, goes to the place on each, and says in the menu bar how
        many are not labelled yet ({ref("objectcycle")}).""")


# -----------------------------------------------------------------------------
part("Places and distances")
# -----------------------------------------------------------------------------

shot("ruler", SEEN + "; mode:ruler; drag:610,500,1045,370@pass_1; leave",
     **FULL)


@chapter("ruler", "The Ruler")
def _ruler(g):
    g.table([
        ("Shift+drag", """Measures from one point to another, in any mode,
            without leaving the mode."""),
        ("Ruler mode (R)", """**Mode > Ruler**: a drag with the left button
            measures, a drag with the right button moves the map."""),
        ("Escape", "Clears the measurement."),
    ], first=40)
    g.map_and_status("ruler", """From the ferry to the trawler: the distance
        is written at the end of the line and on the status bar.""")
    g.body("""The distance is measured over the ground, on the ellipsoid, not
        across the picture: in metres to two decimals, and in kilometres
        from 1000 m up. On a plain picture, which has no scale, it is in
        pixels.""")
    g.body("""A measurement stays until Escape, until the next one, until the
        mode is changed, or until a cycle steps to another image.""")


shot("goto_dialog", SEEN + "; dialog:goto; type:40 42 30 N, 74 00 40 W",
     crop=around("Go to Coordinates"), **FULL)
shot("goto_marker", SEEN + "; goto:40.7083,-74.0111,400", **FULL)


@chapter("goto", "Go to Coordinates")
def _goto(g):
    g.body("""**View > Go to Coordinates...** (Ctrl+G) brings the view to a
        latitude and longitude that is typed.""")
    g.figure("goto_dialog", """As the place is typed, the line below shows
        how it was understood.""")
    g.body("The place can be written in any of these ways, latitude first:")
    g.bullets([
        "decimal degrees: 40.7536, -73.9832",
        "with hemisphere letters: 40.7536N 73.9832W",
        "degrees, minutes and seconds: 40 45 12.9 N, 73 58 59.5 W",
    ])
    g.body("""A place that cannot be read is said so in red, and Go stays
        grey until it can. **View width** is how much ground the view covers
        on arrival, in metres; it is 200 m to begin with and the last one
        used is kept. The text last gone to is in the box the next time.""")
    g.map_and_status("goto_marker", """On arrival a light blue cross marks
        the place, and the status bar repeats it.""", top=200)
    g.body("""The cross stays until Escape or **View > Clear Coordinate
        Marker**, which says on the status bar that it cleared it.
        Latitudes beyond 85.0511 degrees are refused: the map has no place
        for them.""")


shot("add_waypoint", SEEN + "; dialog:waypoint; "
     "type:Fuel berth|40.7102, -74.0131", crop=around("Add Waypoint"), **FULL)
shot("waypoints_panel", SEEN + "; panel:Waypoints", crop=LISTS_PANEL, **FULL)
shot("waypoint_menu", SEEN + "; rclick:" + pixel_of(40.7067, -74.0122),
     crop=around(MENUS, margin=50), **FULL)
shot("import_waypoints", SEEN + "; importwaypoints:waypoints.gpx",
     crop=around("Import Waypoints"), **STARTED)


@chapter("waypoints", "Waypoints")
def _waypoints(g):
    g.body("""A waypoint is a named place to come back to: a point on the
        ground, not a label, and not tied to any image. Waypoints are saved
        in the project and drawn on the map as orange crosses with their
        names.""")
    g.h2("Adding one")
    g.bullets([
        """Right-click the map > **Add waypoint here**. It is named by its
        number; rename it afterwards.""",
        """**View > Add Waypoint...** (Ctrl+Shift+W), or **Add by
        coordinates...** in the Waypoints panel: a name, and a latitude and
        longitude written as for Go to Coordinates.""",
    ])
    g.row(["add_waypoint", "waypoints_panel", "waypoint_menu"], """Add
        Waypoint; the Waypoints panel with the demonstration's two; a right
        click on a waypoint's marker.""")
    g.h2("Using them")
    g.table([
        ("Double-click a row of the panel", """The view goes to the waypoint,
            as wide as Go to Coordinates last made it."""),
        ("Right-click a row, or a marker on the map", """**Go to Waypoint**,
            **Rename Waypoint...** and **Remove Waypoint**."""),
        ("Remove", "The panel's button: removes the selected row's waypoint."),
        ("Show on map", """The panel's box: unticked, no waypoint marker is
            drawn."""),
        ("Resting the pointer on a marker", "Its name and its coordinates."),
    ], first=58)
    g.body("Adding, renaming and removing a waypoint are steps Ctrl+Z undoes.")
    g.h2("Sharing them")
    g.body(f"""**Export > Waypoints (GPX)...** writes every waypoint to a GPX
        file, which other mapping tools read ({ref("exporting")}). **File >
        Import Waypoints...** adds the waypoints of a GPX file, or of
        another GeoLabeller project. Only what is new is added - a waypoint
        the project already has at that place under that name is left as it
        is - so importing the same file twice adds nothing the second time.
        The program says how many it would add and asks first.""")
    g.figure("import_waypoints", """Import Waypoints, about to add two from
        a GPX file.""")


# -----------------------------------------------------------------------------
part("Projects and files")
# -----------------------------------------------------------------------------

shot("file_menu", SEEN + "; menu:File/Open Recent", crop=around(MENUS, margin=50),
     **FULL)
shot("unsaved", SEEN + "; mode:label; class:3; click:540,420@pass_2; leave; "
     "dialog:unsaved", crop=around("Unsaved Changes"), **FULL)
shot("changed_on_disk", SEEN + "; mode:label; class:3; click:540,420@pass_2; "
     "leave; outside:shared.geolabel; saveproject", crop=around("Save Project"),
     start="shared.geolabel")


@chapter("projects", "Projects: new, open, save")
def _projects(g):
    g.body("""A project is one file, with a name ending in .geolabel. It
        holds the list of images (their paths, not their pixels), the
        labels, the classes and descriptions, the waypoints and the display
        settings.""")
    g.figure("file_menu", "The File menu, with Open Recent unfolded.")
    g.table([
        ("New Project (Ctrl+N)", "Starts an empty project."),
        ("Open Project... (Ctrl+Shift+P)", """Opens a project file. Its
            images are listed with none ticked, the groups folded, and the
            view on the first of them. A file that cannot be opened is said
            in a message, and the project that was open stays as it
            was."""),
        ("Open Recent", """The last ten projects opened or saved, the newest
            first; resting the pointer on one gives its path. One whose
            file is no longer where it was is said so and taken off the
            list. **Clear List** empties the list."""),
        ("Save Project (Ctrl+S)", """Saves to the project's file. A project
            that has no file yet is asked for one."""),
        ("Save Project As... (Ctrl+Shift+S)", """Saves under another name,
            which becomes the project's file."""),
        ("Exit (Ctrl+Q)", "Closes the program, as the window's own X does."),
    ], first=58)
    g.h2("Unsaved changes")
    g.body("""A * after the name in the title bar means there are changes
        that are not in the file. New Project, Open Project, a recent
        project, Open Recovery and Exit all ask about them first.""")
    g.figure("unsaved", "Exit, with a change not yet saved.")
    g.body("""**Save** saves and goes on - unless the save is cancelled or
        fails, in which case the project stays open. **Discard** goes on
        without saving. **Cancel** goes back to the project.""")
    g.h2("A file changed by somebody else")
    g.body("""If the project's file has been saved from elsewhere since this
        window opened it - by another window, or by another person working
        on a shared copy - Save does not write over it without asking.""")
    g.figure("changed_on_disk", """Save, after another program saved the
        same file.""")
    g.table([
        ("Replace it", """Writes this window's project over the file. What
            the other saved is lost."""),
        ("Save As...", """Saves this window's project under another name,
            and leaves the other's file as it is."""),
        ("Cancel", "Saves nothing. Enter and Escape give this answer."),
    ], first=40)
    g.tip(f"""Two people's work on copies of one project is put together
        with File > Combine Projects ({ref("importing")}).""")


@chapter("recovery", "Recovery after a crash")
def _recovery(g):
    g.body("""While a project is being changed the program keeps a recovery
        copy of it, apart from the project file: written five seconds after
        the changes stop and, while they go on, at least once a minute.
        Saving the project, and closing the program in the ordinary way,
        remove the copy.""")
    g.body("""If the program did not close in the ordinary way, the next
        start finds the copy and asks: GeoLabeller appears to have closed
        unexpectedly. A recovery file was found from 12 minutes ago. Would
        you like to restore your previous session?""")
    g.table([
        ("Yes", """Opens the copy as an unsaved session of the project it
            came from (Recovered the unsaved work - save it to keep it).
            Save then writes to that project's own file."""),
        ("No", """Sets the copy aside under a dated name and starts as
            usual. The five latest copies set aside are kept."""),
    ], first=30)
    g.body("""**File > Open Recovery...** opens a copy that was set aside,
        from the folder they are kept in.""")
    g.body("""The copies are kept with the program's settings. If that
        folder cannot be made or written, or a copy cannot be written
        later, the status bar says so once - Auto-save is failing - crash
        recovery is NOT active (and why). Save your project manually - and
        the program carries on without it.""")
    g.tip("""The offer is not pictured: the runs that take this guide's
        pictures keep no recovery copy.""", "Note")


shot("locate", ALEX, crop=around("Locate Missing Images"),
     start="elsewhere/moved.geolabel")
shot("locate_found", ALEX + "; locatedir:survey", crop=around("Locate Missing Images"),
     start="elsewhere/moved.geolabel")
shot("remove_missing", ALEX + "; close; dialog:removemissing",
     crop=around("Remove Missing Images"), start="elsewhere/moved.geolabel")


@chapter("missing", "Images that are not where the project says")
def _missing(g):
    g.body("""A project records the path of each image. Moved to another
        machine, or after the imagery has been moved, the paths may lead
        nowhere. The project still opens, with its labels: the images are
        listed in grey, marked (not found), and cannot be drawn.""")
    g.body("""When a project is opened, images that are not found are first
        looked for beside the project file. Those found there - the same
        files, by their size and coordinate system - are taken without a
        question (Relocated 7 image(s) next to the project file - save the
        project to keep the new paths). For the rest, this window
        opens.""")
    g.h2("Locate Missing Images")
    g.figure("locate", """The demonstration's project opened where its
        imagery is not: every path was recorded on another drive.""")
    g.table([
        ("Search a folder...", """Goes through a folder and the folders
            inside it once, and matches the missing images by file name."""),
        ("Locate one file...", """Point at the new place of the image that
            is selected in the list. The difference between its old path
            and its new one is applied to the others."""),
        ("Apply (n found)", """Gives the images that were found their new
            paths. Save the project to keep them."""),
        ("Remove From Project...", """For images that are not coming back:
            goes to Remove Missing Images, below."""),
        ("Cancel", """Leaves everything as it is. **File > Locate Missing
            Images...** opens the window again at any time."""),
    ], first=48)
    g.figure("locate_found", """After Search a folder...: every image found,
        each checked against the size and coordinate system the project
        recorded.""")
    g.body("""A file is trusted only if it has the recorded size and
        coordinate system; the Result column says what was found for each
        image and, resting the pointer on it, why one was refused. Applying
        new paths empties the list of steps Ctrl+Z can undo.""")
    g.h2("Remove Missing Images")
    g.body("""**File > Remove Missing Images...** takes images that cannot
        be found out of the project, with their labels.""")
    g.figure("remove_missing", """Every image is ticked to begin with. Here
        all of the project's images are missing, and the window warns that
        this is more likely a drive that is not connected.""")
    g.bullets([
        """Tick the images to remove: **Tick All**, **Untick All**, and
        **Only Those With Labels** set the boxes together.""",
        """The button on the right says what it will remove: so many images
        and so many labels. Cancel is the answer Enter and Escape give.""",
        """The removal is one step: Ctrl+Z brings the images and their
        labels back.""",
    ])
    g.body("""With no image missing, both menu items say that every image
        path in the project resolves on this machine.""")
    g.h2("A file that has come back")
    g.body("""Whether a file is there is looked into when the project opens.
        A file that turns up afterwards - a drive connected since, a share
        mounted - needs no Locate: asking for one of its labels (a
        double-click in the Labeled Images panel, Zoom to Label, an Object
        Cycle) looks again, finds it, and shows it.""")


shot("reseat_offer", ALEX, crop=around("Re-seat Labels to Imagery"), start="full.geolabel",
     folder="cropped")
shot("reseat_done", ALEX + "; answer:yes", crop=around("Re-seat Labels to Imagery"),
     start="full.geolabel", folder="cropped")


@chapter("reseat", "Imagery cropped since it was labelled")
def _reseat(g):
    g.body("""A label is stored as a pixel of its image and as a place on the
        ground. If the image's file is replaced by a cropped copy, the same
        pixel is another place: every label on it would sit beside its
        object. The project records each image's size and position, so the
        program can tell, and can put the labels back on the ground they
        were placed on.""")
    g.figure("reseat_offer", """Opening the demonstration's project beside a
        copy of pass_1 that has lost its first 150 columns.""")
    g.body("""After a project opens, the images that have labels are checked
        against the record, and this question is asked if any differs.
        **Yes** moves the labels; **No** leaves them, and the status bar
        says where to find the tool later.""")
    g.figure("reseat_done", "The report after Yes.")
    g.bullets([
        """**File > Re-seat Labels to Imagery...** makes the same check at
        any time, on every image, and reports what it did.""",
        """The labels are moved by the georeferencing of the old record and
        of the new file. An image the program cannot work out is left
        alone and named in the report.""",
        "The whole re-seat is one step for Ctrl+Z.",
        """An image without labels has nothing to move: its record is
        brought up to date with its file without a question, and that is
        not a step for Ctrl+Z. The summary says "Ctrl+Z takes it back" only
        when labels were moved.""",
    ])


shot("import_options", SEEN + "; dialog:importoptions",
     crop=around("Import Options"), **FULL)
shot("gt_preview", SEEN + "; gt:truth.json", crop=around("Import Ground Truth"),
     **STARTED)
shot("duplicates", ALEX + """
    select:survey/harbour; mode:cycle; next; next
    class:1; click:414,653@pass_2; click:234,333@pass_2
    mode:pan; policy:ask; gt:truth.json; gt:import
""", crop=around("Possible duplicate labels"), **STARTED)
shot("combine", SEEN + "; dialog:combine; "
     "type:labelled.geolabel|full.geolabel|combined.geolabel",
     crop=around("Combine Projects"), **FULL)
shot("combine_done", SEEN + "; "
     "combine:labelled.geolabel|full.geolabel|combined.geolabel",
     crop=around("Projects Combined"), **FULL)


@chapter("importing", "Bringing in other people's work")
def _importing(g):
    g.h2("Import Ground Truth")
    g.body("""**File > Import Ground Truth...** adds the labels of a ground
        truth file (.json) or of another project (.geolabel) to the project
        that is open: labels made on another computer, on the same
        imagery. The project needs its images first.""")
    g.figure("gt_preview", """The preview: a ground truth file matched to a
        project that has the same seven images and no labels yet.""")
    g.body("""Nothing changes until **Import** is pressed. The preview lists
        each image of the file: whether the project has it, how many labels
        it brings, and where the image is here, or why it was not matched.
        Images are matched by file name and checked against the coordinate
        system the file recorded. An image of another size is taken to be
        the same imagery at another resolution, and the preview says so, to
        be checked before importing.""")
    g.body("""The labels come with their classes (classes the project lacks
        are added), their descriptions and their links. A label that is in
        the project already, the very same one, is not added twice. The
        status bar sums up what was imported, and the whole import is one
        step for Ctrl+Z. Waypoints are not imported this way: they have an
        import of their own, below.""")
    g.h2("Import Options: labels that land on labels")
    g.body("""An imported label may land on an object that is labelled here
        already - not the same label, but another person's label of the
        same thing. **File > Import Options...** says what happens then.
        It applies to Import Ground Truth and to Combine Projects.""")
    g.figure("import_options", "File > Import Options...")
    g.table([
        ("Keep the labels already here", "The new label is dropped."),
        ("Keep the new labels", "The label already here is dropped."),
        ("Keep both", "Nothing is dropped."),
        ("Ask", """A window lists every such pair, to decide each by
            hand."""),
        ("Same object within", """How close, in pixels of the image, two
            labels on one image must be to count as the same object: 10 to
            begin with."""),
    ], first=58)
    g.figure("duplicates", """Import Ground Truth with the option on Ask:
        two imported labels landed a few pixels from labels already
        here.""")
    g.body("""In the window, each row's **Keep** box chooses between both,
        the label already here and the new one; the three buttons below set
        every row at once. OK applies the choices. Cancel keeps both labels
        of every pair: what was imported stays.""")
    g.h2("Combine Projects")
    g.body("""**File > Combine Projects...** merges two project files into
        a third. The project that is open is not changed, and neither are
        the two files.""")
    g.body("""The second project's images, labels, classes, descriptions and
        waypoints are added to the first's. A waypoint both projects hold,
        at the same place with the same name, is kept once. Labels of the
        second that land on labels of the first are settled as Import
        Options says, in the window above when it says Ask, before anything
        is saved. A report says what the combined project holds, and how
        many repeated waypoints were left out.""")
    g.row(["combine", "combine_done"], """The three files on one form
        (Browse... picks each), and the report: here the second project
        held every label of the first, and those were dropped as
        duplicates.""")
    g.h2("Import Waypoints")
    g.body(f"""**File > Import Waypoints...** is described with the
        waypoints, in {ref("waypoints")}.""")


shot("export_menu", SEEN + "; menu:Export", crop=around(MENUS, margin=50), **FULL)
shot("export_kml", SEEN + "; kml:labels.kml", **FULL)
shot("export_subimages", SEEN + "; dialog:subimages",
     crop=around("Sub-image Size"), **FULL)
shot("export_optimize", SEEN + "; dialog:optimize",
     crop=around("Create Optimized GeoTIFFs"), **FULL)


@chapter("exporting", "Exporting")
def _exporting(g):
    g.figure("export_menu", "The Export menu.")
    g.table([
        ("Ground Truth...", """Writes the project's images and labels to a
            JSON file, the file Import Ground Truth reads on another
            computer. The name is given .json if it has no such ending."""),
        ("Ground Truth (Labeled Only)...", """The same file without the
            images that have no label."""),
        ("Labels (KML)...", """Writes the labels to a KML file, for Google
            Earth or a GIS: a folder for each class, in the class's colour,
            and a placemark for each label. Labels without a place on the
            ground are left out, and so are labels marked as rejected in
            the Python app's review; the status bar counts both."""),
        ("Sub-images...", """Writes a small GeoTIFF round every label, cut
            from the label's own image (below)."""),
        ("Waypoints (GPX)...", """Writes every waypoint to a GPX file, for
            another person's project or another tool."""),
        ("Optimized GeoTIFFs...", """Writes a copy of every image that is
            quicker to draw (below)."""),
    ], first=58)
    g.stack([("export_kml", (0, 756, 900, 780))], """The status bar after
        Labels (KML)...""")
    g.body("""Each export asks where to write, starting in the folder the
        last export went to, and the status bar says what was written. With
        nothing to export - no labels, no waypoints - a message says so
        instead.""")
    g.h2("Sub-images")
    g.body("""**Export > Sub-images...** cuts a square out of its image
        round every label and writes each as a GeoTIFF of its own, in a
        folder for each class. The pixels are the file's own - every band,
        the pixel type, the coordinate system and the no-data value are
        kept - so nothing done in Display Settings is in them.""")
    g.figure("export_subimages", """The size of the square, in metres on the
        ground: from 0.1 to 10000, 10 to begin with.""")
    g.body("""After the size the program asks for the folder to write into.
        A window counts the labels as they are written, and its Cancel
        stops the export where it is. A message at the end says how many
        were written and names what went wrong; after Cancel it is titled
        Export Cancelled and says how many of how many were written before
        the export stopped.""")
    g.h2("Optimized GeoTIFFs")
    g.body("""A large GeoTIFF without tiles and overviews is slow to draw.
        **Export > Optimized GeoTIFFs...** writes a copy of every image of
        the project whose file is there, tiled and with overviews, into a
        folder laid out as the Layers panel's groups are. The copies keep
        the coordinate system, the bands, the colour table and the rest of
        what the files carry. The originals are not touched, and the
        project still points at them: to work on the copies, add them as a
        directory.""")
    g.figure("export_optimize", """Create Optimized GeoTIFFs, before a
        folder is chosen: the list at the bottom is what will be
        written.""")
    g.table([
        ("Output directory", """The folder to write into: typed, or picked
            with Browse.... Create stays grey until there is one."""),
        ("Pyramid levels", """How many times smaller each overview is than
            the image: 2, 4, 8, 16, 32 to begin with."""),
        ("Overview resampling", """How an overview's pixels are made:
            Average suits imagery, Nearest a classified image or one with a
            colour table."""),
        ("Compression, Tile block size", """How the copy is stored. DEFLATE
            and 512 are the ones to begin with."""),
        ("Overwrite existing output files", """Unticked, an image whose
            copy is already in the folder is left out."""),
    ], first=58)
    g.body("""A window shows how far the export has got, and its Cancel
        stops it: the copy being written then is removed, so no half-made
        file is left behind. A report at the end says what was written,
        what was left out and what failed.""")


# -----------------------------------------------------------------------------
part("Help and reference")
# -----------------------------------------------------------------------------

shot("help_menu", SEEN + "; menu:Help", crop=around(MENUS, margin=50), **FULL)
shot("release_notes", SEEN + "; dialog:releasenotes",
     crop=around("Release Notes"), **FULL)
shot("about", SEEN + "; dialog:about", crop=around("About GeoLabeller"), **FULL)
shot("notices", SEEN + "; dialog:notices", crop=around("Third-Party Notices"), **FULL)
shot("debug_console", SEEN + "; dialog:debug", crop=around("Debug Console"),
     **FULL)


@chapter("help", "The Help menu")
def _help(g):
    g.figure("help_menu", "The Help menu.")
    g.table([
        ("Keyboard Shortcuts... (F1)", f"""Every key, in a window
            ({ref("keys")}). Escape closes it."""),
        ("How-To", "Opens this guide in the PDF reader of the computer."),
        ("ICD", """Opens the Interface Control Document, which describes
            the project file, in the PDF reader."""),
        ("Release Notes", "What each version changed."),
        ("About", "The version, and what the build is made of."),
        ("Debug Console (F12)", "A running log of what the program does."),
    ], first=58)
    g.body("""The two documents are installed with the program, in the docs
        folder beside it. If one is not there, or the computer has no
        program for PDF files, a message says where the file was looked
        for.""")
    g.h2("Release Notes")
    g.figure("release_notes", """The versions on the left; the one that is
        running is marked.""", width=150.0)
    g.h2("About and Third-Party Notices")
    g.figure("about", "Help > About.")
    g.body("""About names the version and the libraries the build uses, the
        graphics driver and the version of Windows it runs on, the folder
        the program is installed in and the file its settings are kept in.
        (The picture was taken by a run that keeps no settings, and shows
        neither of those two.) **Copy** puts those lines on the
        clipboard, to paste into a report of a problem. **Third-Party
        Notices...** lists the libraries the program is built from; pick one
        to read its notice, and **Copy** copies the text shown.""")
    g.figure("notices", "The Third-Party Notices window.", width=150.0)
    g.h2("Debug Console")
    g.figure("debug_console", """The console, opened just after a project
        was.""")
    g.body("""Each line has its time. **Auto-scroll** keeps the newest line
        in view, **Copy all** puts the log on the clipboard, **Clear**
        empties it. The window can stay open while the program is used;
        when something goes wrong, what it says is worth sending with the
        report.""")


@chapter("menus", "Every menu, item by item")
def _menus(g):
    g.body("""Each item with the chapter that explains it. Items that end in
        three dots open a window first.""")
    g.h2("File")
    g.table([
        ("New Project, Open Project..., Open Recent, Save Project, Save "
         "Project As...", ref("projects").capitalize() + "."),
        ("Locate Missing Images..., Remove Missing Images...",
         ref("missing").capitalize() + "."),
        ("Re-seat Labels to Imagery...", ref("reseat").capitalize() + "."),
        ("Open Recovery...", ref("recovery").capitalize() + "."),
        ("Add GeoTIFF..., Add Directory...", ref("adding").capitalize() + "."),
        ("Combine Projects..., Import Ground Truth..., Import Options...",
         ref("importing").capitalize() + "."),
        ("Import Waypoints...", ref("waypoints").capitalize() + "."),
        ("Switch User...", ref("classes").capitalize() + "."),
        ("Exit", ref("projects").capitalize() + "."),
    ], first=88)
    g.h2("Edit")
    g.table([("Undo, Redo", ref("undo").capitalize() + ".")], first=88)
    g.h2("Labels")
    g.figure("labels_menu", "The Labels menu.")
    g.table([
        ("Edit Classes..., Rename Class..., Edit Descriptions..., Edit Mask "
         "Names...", ref("classes").capitalize() + "."),
        ("Warn Before Moving a Label to Another Image, Clear All Labels",
         ref("placing").capitalize() + "."),
        ("Clean Close Labels...", ref("tidy").capitalize() + "."),
    ], first=88)
    g.h2("Mode")
    g.table([
        ("Pan", ref("map").capitalize() + "."),
        ("Label", ref("placing").capitalize() + "."),
        ("Cycle", ref("cycle").capitalize() + "."),
        ("View Cycle, Labeled Cycle", ref("viewcycle").capitalize() + "."),
        ("Object Cycle", ref("objectcycle").capitalize() + "."),
        ("Waterfall", ref("waterfall").capitalize() + "."),
        ("Ruler", ref("ruler").capitalize() + "."),
        ("Chain Link", ref("linking").capitalize() + "."),
    ], first=88)
    g.h2("View")
    g.table([
        ("Go to Coordinates..., Clear Coordinate Marker",
         ref("goto").capitalize() + "."),
        ("Add Waypoint...", ref("waypoints").capitalize() + "."),
        ("Display Settings...", ref("display").capitalize() + "."),
        ("Pixel Values in Status Bar; Hover Snippet (hold Ctrl) > Off, a "
         "size, Oriented as on the map", ref("map").capitalize() + "."),
        ("Label Markers > Every Label; One per Object, the Rest as Dots; "
         "One per Object", ref("linking").capitalize() + "."),
        ("Cycling > Stop at Objects Labelled on Other Images; Link a New "
         "Label to the Stop's Object", ref("stops").capitalize() + "."),
        ("Reset Panel Layout", ref("window").capitalize() + "."),
    ], first=88)
    g.h2("Export")
    g.table([
        ("Ground Truth..., Ground Truth (Labeled Only)..., Labels (KML)..., "
         "Sub-images..., Waypoints (GPX)..., Optimized GeoTIFFs...",
         ref("exporting").capitalize() + "."),
    ], first=88)
    g.h2("Help")
    g.table([
        ("Keyboard Shortcuts..., How-To, ICD, Release Notes, About, Debug "
         "Console", ref("help").capitalize() + "."),
    ], first=88)
    g.h2("Right-click menus")
    g.table([
        ("The map: Add waypoint here, Select layers in view, Unselect layers "
         "outside view, Unselect layer, Hard negative source",
         ref("map").capitalize() + "."),
        ("A label: Link with..., Link by Box..., Unlink, Cycle This Object's "
         "Images", ref("linking").capitalize() + "."),
        ("A label: Move, Description..., Group ID..., Change Class, Toggle "
         "Image Visibility, Remove Label", ref("placing").capitalize() + "."),
        ("A waypoint's marker, or its row: Go to Waypoint, Rename "
         "Waypoint..., Remove Waypoint", ref("waypoints").capitalize() + "."),
        ("Layers panel: New Group, Zoom to Layer, Select all children, "
         "Unselect all children, Expand All, Collapse All, Set Location..., "
         "Display Settings..., Preload Group, Free Group, Turn on layers, "
         "Turn off layers, Remove", ref("layers").capitalize() + "."),
        ("Labeled Images panel: Select all, Unselect all, Zoom to Label, "
         "Zoom to Layer", ref("panels").capitalize() + "."),
        ("Hard Negatives panel: Zoom to Layer, Remove hard negative flag",
         ref("panels").capitalize() + "."),
    ], first=88)
    g.tip("""The right-click menus of the three lists under the Layers panel
        and the lists that drop from the Class and Description boxes are
        not pictured in this guide: the runs that take its pictures cannot
        open them.""", "Note")


shot("shortcuts", "dialog:shortcuts", size=(1600, 1200),
     crop=around("Keyboard Shortcuts", margin=12))


@chapter("keys", "Keyboard shortcuts")
def _keys(g):
    g.body("""**Help > Keyboard Shortcuts...** (F1) is the program's own
        list, pictured here. The single-letter keys and the numbers belong
        to the map: they do nothing while text is being typed in a box, and
        a window that is asking a question has the keyboard to itself.""")
    g.figure("shortcuts", "The Keyboard Shortcuts window.", width=174.0)


# =============================================================================
# The PDF
# =============================================================================

def write_pdf() -> tuple[int, int]:
    """The guide, from the pictures in SHOTS. (pages, figures)."""
    from fpdf.errors import FPDFException
    from PIL import Image

    import pdf as layout

    version = project_version()
    scratch = Path(tempfile.mkdtemp(prefix="geolabeller-howto-pdf-"))
    try:
        icon = None
        if ICON.exists():
            icon = scratch / "icon.png"
            picture = Image.open(ICON)
            # The largest of the sizes the .ico holds.
            picture.size = max(picture.info.get("sizes", {picture.size}))
            picture.convert("RGBA").save(icon)
        pictures = layout.Pictures(scratch)
        # The contents are written last, on pages set aside for them first,
        # and fpdf2 has to be told how many: one, unless they have outgrown
        # it.
        for contents_pages in (1, 2, 3):
            guide = lay_out(layout, version, pictures, icon, contents_pages)
            try:
                guide.output(str(OUT_PDF))
            except FPDFException as problem:
                if "ToC" not in str(problem):
                    raise
                continue
            return guide.pages_count, len(SHOT_LIST)
        fail("the contents do not fit the pages set aside for them")
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def lay_out(layout, version: str, pictures, icon, contents_pages: int):
    """The guide, laid out and not yet written to its file."""
    guide = layout.Guide(version, pictures, "GeoLabeller (C++ draft) - How-To",
                         contents_pages)
    guide.title_page(icon, "How-To for the C++ draft", [
        """Adding imagery, labelling it, linking the labels of one object
        across images, working through a group of images, and sending the
        work to other people.""",
        """Every picture was taken from the running program by the script
        that builds this guide.""",
    ])
    guide.contents()
    page = Page(guide)
    number = 0
    try:
        for item in CONTENT:
            if item[0] == "part":
                guide.part(item[1])
                continue
            number += 1
            guide.chapter(number, item[2])
            item[3](page)
        guide.begin(0)      # a heading with nothing under it is still drawn
    except layout.Unwritable as problem:
        fail(f"chapter {number}: {problem}")
    unused = [item.name for item in SHOT_LIST.values() if not item.used]
    if unused:
        fail("pictures taken and never shown: " + ", ".join(unused))
    return guide


# =============================================================================
# main
# =============================================================================

def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--pdf-only", action="store_true",
                        help="write the PDF from the pictures of the last run")
    parser.add_argument("--only", default="",
                        help="take only these pictures again (a,b,c)")
    parser.add_argument("--keep", action="store_true",
                        help="leave the scratch folder in place and say where")
    parser.add_argument("--carry-on", action="store_true",
                        help="take the other pictures after one fails (the "
                             "run still fails at the end)")
    args = parser.parse_args()
    began = time.perf_counter()

    if not args.pdf_only:
        only = {name for name in args.only.split(",") if name} or None
        if only:
            unknown = only - set(SHOT_LIST)
            if unknown:
                fail("no such picture: " + ", ".join(sorted(unknown)))
        if not EXE.exists():
            fail(f"the program is not built: {EXE}\n"
                 "  build it first (cmake --build --preset dev, in this "
                 "repository)")
        work = Path(tempfile.mkdtemp(prefix="geolabeller-howto-"))
        try:
            print("Making the demonstration...")
            prepare(work)
            print("Taking the pictures...")
            take_pictures(work, only, args.carry_on)
        except Failed as problem:
            fail(str(problem))
        finally:
            if args.keep:
                print("Scratch folder kept:", work)
            else:
                shutil.rmtree(work, ignore_errors=True)

    print("Writing the guide...")
    pages, figures = write_pdf()
    size = OUT_PDF.stat().st_size / (1024 * 1024)
    print(f"{OUT_PDF.name}: {pages} pages, {figures} pictures, {size:.1f} MB")
    print(f"Done in {time.perf_counter() - began:.0f} s")


if __name__ == "__main__":
    main()
