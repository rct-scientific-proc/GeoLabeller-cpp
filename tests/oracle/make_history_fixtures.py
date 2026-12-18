"""Expected results for the C++ edit history, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_history_fixtures.py

It writes tests/fixtures/history/. The files are committed, so a C++
test run needs no Python; run this again only when app/history.py or the
project model changes.

A session is a list of operations as data - an edit recorded by the
history (its name, what it says it touches, and the changes it makes to
the project), an edit made outside the history, undo, redo, images
forgotten, the history cleared - and, after EVERY operation, what the
Python app's LabelProject and EditHistory then hold: the project as Save
would write it, can_undo, can_redo, the names, position(), len(history),
how often a listener was told, and what the step on top of each stack
names. The C++ test replays the operations on its own Project and
EditHistory and compares after every one.

What it writes:
  scenarios.json      short sessions, most of them a test of the Python
                      app's own suite (tests/test_history.py,
                      test_hunt_2102_history.py, test_audit_undo_side_
                      channels.py, test_audit_2101_scale.py,
                      test_remove_missing.py, test_audit_label_ids.py)
  random_*.json       long sessions made by a seeded generator

Every project in a session is written once: a file holds each distinct
label and image entry in a pool, and a project names them by number.

The identifiers the Python app makes at random are counted up here, so a
regenerated fixture differs only when the behaviour does. The C++ test
does not need them to be the same as its own: it checks that its
identifiers and these correspond, one to one, through the whole session.

Where two labels are recorded at one place of an image's list, the Python
history returns them in the order a set of their ids happens to be walked
in. The C++ history walks ids in ascending order. Each session is run a
second time here with the history's sets walked in ascending order, and
must come out the same: the fixtures hold only what does not hang on that
order.
"""
import copy
import json
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from app import history as H                                # noqa: E402
from app import labels as L                                 # noqa: E402

FIXTURES = CPP / "tests" / "fixtures"
OUT = FIXTURES / "history"
OUT.mkdir(parents=True, exist_ok=True)

# Short, to keep the files small, and not the pattern of
# make_project_fixtures.py: a session that starts from one of its projects
# must not make an identifier that project holds.
_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"id-{_uuid_count[0]}"


L.uuid.uuid4 = uid          # labels.py asks uuid.uuid4() for new ids


class Ascending(set):
    """A set walked in ascending order, whatever its hashes say."""

    def __iter__(self):
        return iter(sorted(set.__iter__(self)))

    def __or__(self, other):
        return Ascending(set.__or__(self, other))

    def __sub__(self, other):
        return Ascending(set.__sub__(self, other))


class Failed(RuntimeError):
    """An edit that goes wrong part-way."""


# -- the changes an operation makes to the project ---------------------------------

def act(project, a: dict):
    do = a["do"]
    if do == "add_image":
        project.add_image(a["path"], a["name"], a["group"], a["width"],
                          a["height"])
    elif do == "remove_image":
        project.remove_image(a["path"])
    elif do == "set_image":
        image = project.images.get(a["path"])
        if image is not None:
            setattr(image, a["field"], copy.deepcopy(a["value"]))
    elif do == "add_label":
        project.add_label(a["class_name"], a["x"], a["y"], a["lon"],
                          a["lat"], a["name"], a["group"], a["path"],
                          description=a["description"])
    elif do == "put_label":
        # A label that arrives with its id, as an import brings one: not
        # numbered by the counter.
        image = project.images[a["path"]]
        label = L.PointLabel(a["id"], a["class_name"], a["x"], a["y"],
                             a["lon"], a["lat"], unique_id=a["unique_id"],
                             object_id=a["object_id"])
        image.labels.append(label)
        project._index_label(label, image.path)
        project._next_id = max(project._next_id, label.id + 1)
    elif do == "remove_label":
        project.remove_label(a["id"])
    elif do == "move_label":
        project.move_label(a["id"], a["x"], a["y"], a["lon"], a["lat"],
                           image_path=a["path"], image_name=a["name"],
                           image_group=a["group"])
    elif do == "set_label":
        _image, label = project.get_label_by_id(a["id"])
        if label is not None:
            setattr(label, a["field"], copy.deepcopy(a["value"]))
    elif do == "mask_rle_append":
        _image, label = project.get_label_by_id(a["id"])
        label.masks[0]["rle"].append(a["value"])
    elif do == "link":
        project.link_labels(a["first"], a["second"])
    elif do == "unlink":
        project.unlink_label(a["id"])
    elif do == "set_group_id":
        project.set_group_id(a["id"], a["text"])
    elif do == "add_class":
        project.add_class(a["name"])
    elif do == "remove_class":
        project.remove_class(a["name"])
    elif do == "rename_class":
        project.rename_class(a["old"], a["new"])
    elif do == "set_classes":
        project.classes = list(a["values"])
    elif do == "set_descriptions":
        project.descriptions = list(a["values"])
    elif do == "set_mask_names":
        project.mask_names = list(a["values"])
    elif do == "add_waypoint":
        project.add_waypoint(a["lat"], a["lon"], a["name"])
    elif do == "remove_waypoint":
        project.remove_waypoint(a["id"])
    elif do == "rename_waypoint":
        project.rename_waypoint(a["id"], a["name"])
    elif do == "clear_labels":
        project.clear()
    elif do == "reverse_labels":
        project.images[a["path"]].labels.reverse()
    elif do == "fail":
        raise Failed
    else:
        raise SystemExit(f"no such change: {do}")


def add_image(path, width=100, height=100, group="g") -> dict:
    return {"do": "add_image", "path": path, "name": Path(path).stem,
            "group": group, "width": width, "height": height}


def remove_image(path) -> dict:
    return {"do": "remove_image", "path": path}


def set_image(path, field, value) -> dict:
    return {"do": "set_image", "path": path, "field": field, "value": value}


def add_label(path, cls="car", x=10.0, y=10.0, lon=-75.0, lat=40.0,
              description="", group="g") -> dict:
    return {"do": "add_label", "class_name": cls, "x": float(x),
            "y": float(y), "lon": lon, "lat": lat, "name": Path(path).stem,
            "group": group, "path": path, "description": description}


def put_label(path, label_id, cls="car", x=10.0, y=10.0, lon=-75.0,
              lat=40.0) -> dict:
    return {"do": "put_label", "path": path, "id": label_id,
            "class_name": cls, "x": float(x), "y": float(y), "lon": lon,
            "lat": lat, "unique_id": f"brought-{label_id}",
            "object_id": f"object-{label_id}"}


def remove_label(label_id) -> dict:
    return {"do": "remove_label", "id": label_id}


def move_label(label_id, x, y, lon=-75.0, lat=40.0, path="",
               group="g") -> dict:
    return {"do": "move_label", "id": label_id, "x": float(x), "y": float(y),
            "lon": lon, "lat": lat, "path": path,
            "name": Path(path).stem if path else "", "group": group}


def set_label(label_id, field, value) -> dict:
    return {"do": "set_label", "id": label_id, "field": field,
            "value": value}


def a_mask(name="hull", runs="5000,10,4990", size=100) -> dict:
    return {"name": name, "x0": 0, "y0": 0, "width": size, "height": size,
            "rle": runs, "by": "ruth", "at": "2026-11-01T10:05:00Z"}


# -- a session ----------------------------------------------------------------------

def summary(step) -> dict:
    """What a step names, as the C++ step can say it too."""
    lists = (set(step.lists_before) | set(step.lists_after)) - {
        "model_review"}
    images = set(step.images_before) | set(step.images_after)
    return {"name": step.name, "serial": step.serial,
            "labels": sorted(step.label_ids()),
            "images": sorted({L.canonical_path(path) for path in images}),
            "lists": sorted(lists),
            "order": step.image_order_before is not None,
            "next_id": [step.next_id_before, step.next_id_after]}


class Session:
    """A project, a history, and the operations run on them."""

    def __init__(self, name: str, about: str, limit: int = H.DEFAULT_LIMIT,
                 start: str = "", stacks: bool = True):
        _uuid_count[0] = 0
        self.name, self.about, self.limit = name, about, limit
        self.start, self.stacks = start, stacks
        self.p = (L.LabelProject.load(FIXTURES / start) if start
                  else L.LabelProject())
        self.h = H.EditHistory(limit)
        self.heard = 0
        self.h.on_change(self._hear)
        self.ops: list = []
        self.expect: list = []
        self.turn = 0

    def _hear(self):
        self.heard += 1

    # -- running ---------------------------------------------------------------

    def run(self, op: dict):
        op = json.loads(json.dumps(op))     # as the C++ test will read it
        kind = op["op"]
        serial = self.h._serial
        extra = {}
        if kind == "edit":
            try:
                with self.h.edit(self.p, op["name"], labels=op["labels"],
                                 images=op["images"],
                                 lists=tuple(op["lists"]),
                                 all_labels=op["all_labels"],
                                 coalesce=op["coalesce"]):
                    for change in op["actions"]:
                        act(self.p, change)
            except Failed:
                pass
            extra["recorded"] = self.h._serial != serial
        elif kind == "outside":
            for change in op["actions"]:
                act(self.p, change)
        elif kind == "undo":
            step = self.h.undo(self.p)
            extra["returned"] = step.name if step is not None else None
        elif kind == "redo":
            step = self.h.redo(self.p)
            extra["returned"] = step.name if step is not None else None
        elif kind == "forget":
            self.h.forget_images(op["paths"])
        elif kind == "clear":
            self.h.clear()
        elif kind == "push_order":
            self.h.push(H.Step(op["name"],
                               image_order_before=tuple(op["before"]),
                               image_order_after=tuple(op["after"])))
        else:
            raise SystemExit(f"no such operation: {kind}")
        self.ops.append(op)
        self.expect.append({**self.state(), **extra})

    def state(self) -> dict:
        h = self.h
        state = {
            "project": self.p.to_dict(),
            "can_undo": h.can_undo(), "can_redo": h.can_redo(),
            "undo_name": h.undo_name(), "redo_name": h.redo_name(),
            "position": list(h.position()), "length": len(h),
            "heard": self.heard,
            "top": summary(h._undo[-1]) if h._undo else None,
            "next": summary(h._redo[-1]) if h._redo else None}
        if self.stacks:
            state["undo_names"] = [step.name for step in h._undo]
            state["redo_names"] = [step.name for step in h._redo]
        return json.loads(json.dumps(state))

    # -- the operations ----------------------------------------------------------

    def edit(self, name, actions, labels=(), images=(), lists=(),
             all_labels=False, coalesce=None):
        self.run({"op": "edit", "name": name, "labels": sorted(labels),
                  "images": list(images), "lists": list(lists),
                  "all_labels": all_labels, "coalesce": coalesce,
                  "actions": list(actions)})

    def outside(self, *actions):
        self.run({"op": "outside", "actions": list(actions)})

    def undo(self):
        self.run({"op": "undo"})
        return self.expect[-1]["returned"]

    def redo(self):
        self.run({"op": "redo"})
        return self.expect[-1]["returned"]

    def forget(self, *paths):
        self.run({"op": "forget", "paths": list(paths)})

    def clear(self):
        self.run({"op": "clear"})

    def push_order(self, name, before, after):
        self.run({"op": "push_order", "name": name, "before": list(before),
                  "after": list(after)})

    # -- asking ------------------------------------------------------------------

    def label(self, label_id):
        return self.p.get_label_by_id(label_id)[1]

    def ids(self, path) -> list:
        return [lab.id for lab in self.p.images[path].labels]

    def all_ids(self) -> list:
        return [lab.id for _image, lab in self.p.get_all_labels()]

    def names(self) -> tuple:
        """(what Ctrl+Z would undo, newest last; what Ctrl+Y would redo,
        next first)."""
        return ([step.name for step in self.h._undo],
                [step.name for step in reversed(self.h._redo)])

    def object_ids(self, *label_ids) -> list:
        ids = set(label_ids)
        for label_id in label_ids:
            ids.update(lab.id for _img, lab
                       in self.p.get_linked_labels(label_id))
        return sorted(ids)

    def new_turn(self) -> int:
        self.turn += 1
        return self.turn

    # -- the window's edits, with the arguments MainWindow gives them -------------

    def place(self, path, cls="car", x=10.0, y=10.0, description=""):
        label_id = self.p._next_id
        self.edit("Place label", [add_label(path, cls, x, y,
                                            description=description)])
        return label_id

    def remove(self, label_id, coalesce=None):
        self.edit("Remove label", [remove_label(label_id)],
                  labels=[label_id], coalesce=coalesce)

    def move(self, label_id, path, x=50.0, y=20.0):
        new_entry = path not in self.p.images
        self.edit("Move label",
                  [move_label(label_id, x, y, path=path),
                   set_label(label_id, "masks", [])],
                  labels=[label_id], images=[path] if new_entry else [])

    def describe(self, label_id, text):
        self.edit("Describe label",
                  [set_label(label_id, "description", text)],
                  labels=[label_id])

    def link(self, one, two, coalesce=None):
        self.edit("Link labels", [{"do": "link", "first": one,
                                   "second": two}],
                  labels=self.object_ids(one, two),
                  coalesce=coalesce or self.new_turn())

    def unlink(self, label_id, coalesce=None):
        self.edit("Unlink label", [{"do": "unlink", "id": label_id}],
                  labels=self.object_ids(label_id),
                  coalesce=coalesce or self.new_turn())

    def group(self, label_id, text):
        self.edit("Set group ID", [{"do": "set_group_id", "id": label_id,
                                    "text": text}],
                  labels=self.object_ids(label_id))

    def reclass(self, label_id, cls):
        """Change class, the whole object, a class typed new."""
        ids = self.object_ids(label_id)
        new = cls not in self.p.classes
        actions = [{"do": "add_class", "name": cls}] if new else []
        actions += [set_label(other, "class_name", cls) for other in ids]
        self.edit("Change class", actions, labels=ids,
                  lists=["classes"] if new else [])

    def edit_classes(self, classes):
        removed = sorted(set(self.p.classes) - set(classes))
        self.edit("Edit classes",
                  [{"do": "remove_class", "name": name} for name in removed]
                  + [{"do": "set_classes", "values": list(classes)}],
                  all_labels=True, lists=["classes"])

    def rename(self, old, new):
        ids = [lab.id for _img, lab in self.p.get_all_labels()
               if lab.class_name == old]
        # As the window records it. The C++ project has no model_review
        # list; its test passes over the name.
        self.edit("Rename class", [{"do": "rename_class", "old": old,
                                    "new": new}],
                  labels=ids, lists=["classes", "model_review"])

    def review(self, label_ids, status):
        self.edit("Review labels",
                  [set_label(label_id, "review", status)
                   for label_id in label_ids], labels=list(label_ids))

    def locate(self, paths, text):
        self.edit("Set location",
                  [set_image(path, "location", text) for path in paths],
                  images=list(paths))

    def flag(self, path, make=None):
        """Flag Hard Negative; ``make`` = the entry is made for it."""
        actions = [make] if make else []
        flagged = (not self.p.images[path].hard_negative_source
                   if path in self.p.images else True)
        actions.append(set_image(path, "hard_negative_source", flagged))
        self.edit("Flag hard negative", actions, images=[path])

    def remove_missing(self, *paths):
        images = [self.p.images[path] for path in paths]
        ids = [lab.id for image in images for lab in image.labels]
        self.edit("Remove missing images",
                  [remove_image(image.path) for image in images],
                  labels=ids, images=[image.path for image in images])

    def remove_image(self, *paths):
        """The layer panel's Remove: not undoable."""
        images = [self.p.images[path] for path in paths]
        self.forget(*[image.path for image in images])
        self.outside(*[remove_image(image.path) for image in images])

    def round_trip(self) -> list:
        """Undo as far as it goes, redo the same number of times: the
        project comes back."""
        start = self.p.content_digest()
        undone = []
        while self.h.can_undo():
            undone.append(self.undo())
        for _ in undone:
            self.redo()
        assert self.p.content_digest() == start, (self.name, undone)
        return undone


# -- sessions after the Python app's own tests ---------------------------------------

A, B, X = "C:/u/a.tif", "C:/u/b.tif", "C:/u/x.tif"
sessions: list = []


def session(about: str, limit: int = H.DEFAULT_LIMIT, stacks: bool = True):
    """Registers the function below as a session named after it."""
    def register(build):
        s = Session(build.__name__.replace("_", " "), about, limit,
                    stacks=stacks)
        build(s)
        sessions.append(s)
        return build
    return register


def small(s: Session):
    """test_history.py's project: three cars on A, a boat on B."""
    s.outside({"do": "set_classes", "values": ["car", "boat"]},
              add_image(A), add_image(B),
              *[add_label(A, "car", 10 + i, 10) for i in range(3)],
              add_label(B, "boat", 50, 50))


def three(s: Session):
    """test_hunt_2102_history.py's project: three images, no labels."""
    s.outside({"do": "set_classes", "values": ["car", "boat"]},
              add_image(A), add_image(B), add_image(X))


def do_undo_redo(s: Session, do):
    """An edit, undone and redone: the digests each way."""
    before = s.p.content_digest()
    do()
    after = s.p.content_digest()
    assert before != after, (s.name, "the change changed nothing")
    s.undo()
    assert s.p.content_digest() == before, s.name
    s.redo()
    assert s.p.content_digest() == after, s.name


@session("test_history.py LabelEditsTest: place, remove, link, every field "
         "of a label")
def label_edits(s):
    small(s)
    do_undo_redo(s, lambda: s.place(A, "boat", 5, 5))
    do_undo_redo(s, lambda: s.remove(2))
    s.undo()
    assert s.ids(A) == [1, 2, 3, 5]
    s.redo()
    do_undo_redo(s, lambda: s.edit(
        "Link labels", [{"do": "link", "first": 1, "second": 4}],
        labels=[1, 4]))
    s.undo()
    assert s.p.get_linked_labels(1) == []
    do_undo_redo(s, lambda: s.edit("Edit label", [
        set_label(1, "description", "wake"), set_label(1, "confidence", 4),
        set_label(1, "masks", [a_mask()]),
        set_label(1, "orientation_px_rad", 0.5),
        set_label(1, "orientation_deg", 30.0),
        set_label(1, "orientation_derived", True),
        set_label(1, "length_m", 12.0), set_label(1, "width_m", 3.0),
        set_label(1, "review", "accepted"),
        set_label(1, "attribution", {
            "size": {"by": "ana", "at": "2026-11-02T09:30:00Z"},
            "created": {"by": "ruth", "at": "2026-11-01T10:00:00Z"}}),
    ], labels=[1]))


@session("test_history.py: a mask list is copied, not shared")
def a_mask_list_is_copied_not_shared(s):
    small(s)
    s.outside(set_label(1, "masks", [{"name": "a", "rle": [1]}]))
    s.edit("Paint", [{"do": "mask_rle_append", "id": 1, "value": 9}],
           labels=[1])
    s.undo()
    assert s.label(1).masks == [{"name": "a", "rle": [1]}]
    s.redo()
    s.outside({"do": "mask_rle_append", "id": 1, "value": 7})
    s.undo()
    s.redo()
    assert s.label(1).masks[0]["rle"] == [1, 9]


@session("test_history.py SweepingEditsTest: clear all, a class and its "
         "labels, image flags and an entry made for one, project lists")
def sweeping_edits(s):
    small(s)
    do_undo_redo(s, lambda: s.edit("Clear all labels",
                                   [{"do": "clear_labels"}],
                                   all_labels=True))
    s.undo()
    assert s.p._next_id == 5 and s.ids(A) == [1, 2, 3]
    do_undo_redo(s, lambda: s.edit(
        "Edit classes", [{"do": "remove_class", "name": "car"},
                         {"do": "set_classes", "values": ["boat"]}],
        all_labels=True, lists=["classes"]))
    s.undo()
    new = "C:/u/c.tif"
    do_undo_redo(s, lambda: s.edit(
        "Flag image", [add_image(new, 10, 10),
                       set_image(new, "hard_negative_source", True),
                       set_image(A, "location", "Harbour")],
        images=[new, A]))
    s.undo()
    assert new not in s.p.images
    do_undo_redo(s, lambda: s.edit(
        "Presets", [{"do": "set_descriptions", "values": ["spring"]},
                    {"do": "set_mask_names", "values": ["hull"]},
                    {"do": "add_waypoint", "lat": 40.0, "lon": -75.0,
                     "name": "Dock"}],
        lists=["descriptions", "mask_names", "waypoints",
               "_next_waypoint_id"]))
    s.undo()
    assert s.p._next_waypoint_id == 1
    # Every label, whatever else the edit names.
    s.edit("Clear all labels", [{"do": "clear_labels"}], labels=[1],
           all_labels=True)
    s.undo()
    assert s.all_ids() == [1, 2, 3, 4]


@session("test_history.py StackTest: nothing changed, a failed edit, a new "
         "edit clears redo, undo and redo in order and past both ends")
def the_stack(s):
    small(s)
    s.edit("Describe", [set_label(1, "description", "")], labels=[1])
    assert not s.h.can_undo()
    s.edit("Oops", [set_label(1, "description", "half done"),
                    {"do": "fail"}], labels=[1])
    assert not s.h.can_undo() and s.label(1).description == "half done"
    s.describe(1, "1")
    s.undo()
    assert s.h.can_redo()
    s.describe(1, "2")
    assert not s.h.can_redo()
    s.clear()
    for i in range(5):
        s.edit(f"Step {i}", [set_label(1, "description", str(i))],
               labels=[1])
    for _ in range(5):
        s.undo()
    assert s.undo() is None
    for _ in range(5):
        s.redo()
    assert s.redo() is None
    s.clear()
    s.clear()                       # nothing left: no one is told


@session("test_history.py: the depth is limited", limit=3)
def the_depth_is_limited(s):
    small(s)
    for i in range(5):
        s.edit(f"Step {i}", [set_label(1, "description", str(i))],
               labels=[1])
    assert len(s.h) == 3 and s.h.undo_name() == "Step 4"
    for _ in range(4):
        s.undo()
    assert s.label(1).description == "1"


@session("The default depth: 205 steps, 200 kept", stacks=False)
def the_default_depth(s):
    for i in range(205):
        s.edit("Edit mask names", [{"do": "set_mask_names",
                                    "values": [str(i)]}],
               lists=["mask_names"])
    assert len(s.h) == 200
    for _ in range(201):
        s.undo()
    assert s.p.mask_names == ["4"]


@session("test_history.py: one gesture reported several times is one "
         "step; another turn is another step")
def coalescing(s):
    small(s)
    before = s.p.content_digest()
    for other in (2, 3, 4):
        s.edit("Link labels", [{"do": "link", "first": 1, "second": other}],
               labels=[1, other], coalesce=1)
    assert len(s.h) == 1
    s.undo()
    assert s.p.content_digest() == before
    s.redo()
    s.undo()
    for token, other in ((2, 2), (3, 3)):
        s.edit("Link labels", [{"do": "link", "first": 1, "second": other}],
               labels=[1, other], coalesce=token)
    assert len(s.h) == 2
    # One token, another name: another step. And the same name again,
    # with a step in between: not joined either.
    s.edit("Unlink label", [{"do": "unlink", "id": 2}],
           labels=s.object_ids(2), coalesce=3)
    s.edit("Link labels", [{"do": "link", "first": 1, "second": 4}],
           labels=s.object_ids(1, 4), coalesce=3)
    assert len(s.h) == 4
    # A step joined after a redo of the step it joins.
    s.undo()
    s.redo()
    s.edit("Link labels", [{"do": "link", "first": 1, "second": 2}],
           labels=s.object_ids(1, 2), coalesce=3)
    assert len(s.h) == 4
    s.round_trip()


@session("A gesture's steps join their lists, their images and the image "
         "order as well as their labels")
def coalescing_lists_and_images(s):
    small(s)
    new = "C:/u/c.tif"
    s.edit("Batch", [{"do": "add_class", "name": "tug"}], lists=["classes"],
           coalesce=7)
    s.edit("Batch", [set_image(A, "location", "Bay")], images=[A],
           coalesce=7)
    s.edit("Batch", [{"do": "set_descriptions", "values": ["spring"]},
                     {"do": "add_class", "name": "barge"}],
           lists=["descriptions", "classes"], coalesce=7)
    s.edit("Batch", [add_image(new, 10, 10),
                     set_image(new, "hard_negative_source", True),
                     set_image(A, "location", "Harbour")],
           images=[new, A], coalesce=7)
    s.edit("Batch", [remove_image(B)], labels=[4], images=[B], coalesce=7)
    s.edit("Batch", [add_label(A, "tug", 70, 70)], coalesce=7)
    assert len(s.h) == 1
    s.round_trip()
    s.undo()
    assert list(s.p.images) == [A, B] and s.p.classes == ["car", "boat"]


@session("A gesture's steps each change the image order: the joined step "
         "has the order from before the first and after the last")
def coalescing_the_image_order(s):
    three(s)
    s.place(A)
    s.place(B)
    s.clear()
    for path in (A, B):
        s.edit("Remove missing images", [remove_image(path)],
               labels=s.ids(path), images=[path], coalesce=4)
    assert len(s.h) == 1 and list(s.p.images) == [X]
    s.undo()
    assert list(s.p.images) == [A, B, X] and s.all_ids() == [1, 2]
    s.redo()
    assert list(s.p.images) == [X]
    s.undo()
    # The first report leaves the order alone, the second does not.
    s.edit("Tidy", [set_image(X, "location", "Bay")], images=[X], coalesce=5)
    s.edit("Tidy", [remove_image(A)], labels=s.ids(A), images=[A],
           coalesce=5)
    s.undo()
    assert list(s.p.images) == [A, B, X]
    s.redo()
    s.round_trip()


@session("Labels that come with their own ids: a sweeping edit finds them "
         "though the counter did not number them; a plain edit must name "
         "them")
def labels_that_come_with_their_ids(s):
    small(s)
    s.outside(remove_label(2))
    s.edit("Import ground truth",
           [put_label(A, 2, "boat", 30, 30), add_label(B, "car", 5, 5)],
           all_labels=True)
    assert s.all_ids() == [1, 3, 2, 4, 5]
    s.undo()
    assert s.all_ids() == [1, 3, 4]
    s.redo()
    assert s.all_ids() == [1, 3, 2, 4, 5]
    s.undo()
    # Named: there was no such label before, and there is none after undo.
    s.edit("Restore label", [put_label(A, 2, "car", 31, 31)], labels=[2])
    s.undo()
    assert s.label(2) is None
    s.redo()
    assert s.ids(A) == [1, 3, 2]
    # Not named and not numbered by the counter: the step does not know
    # of it, and undo leaves it. As the Python app does it.
    s.outside(remove_label(3))
    s.edit("Restore and describe",
           [put_label(A, 3, "car", 32, 32), set_label(1, "description", "x")],
           labels=[1])
    s.undo()
    assert s.label(3) is not None and s.label(1).description == ""
    s.redo()
    assert s.ids(A) == [1, 2, 3] and s.label(1).description == "x"


@session("test_history.py: listeners hear every change; forgetting an "
         "image drops the steps on it")
def listeners_and_forgetting(s):
    small(s)
    s.describe(1, "1")
    s.undo()
    s.redo()
    s.clear()
    assert s.heard == 4
    s.edit("On A", [set_label(1, "description", "a")], labels=[1])
    s.edit("On B", [set_label(4, "description", "b")], labels=[4])
    s.forget(A)
    assert len(s.h) == 1 and s.h.undo_name() == "On B"


@session("test_audit_label_ids.py: an undone label does not give its id "
         "back")
def the_id_counter_only_rises(s):
    s.outside({"do": "set_classes", "values": ["ship"]}, add_image(A))
    s.place(A, "ship", 1, 1)
    s.undo()
    assert s.p._next_id == 2
    s.outside(add_label(A, "ship", 5, 5))
    assert s.all_ids() == [2]
    s.redo()
    assert s.all_ids() == [1, 2] and s.p._next_id == 3
    # A label made and removed within one edit: the step is the counter
    # alone, and is kept.
    s.edit("Place and remove", [add_label(A, "ship", 7, 7), remove_label(3)])
    assert s.h.undo_name() == "Place and remove"
    s.undo()
    s.redo()


@session("test_audit_undo_side_channels.py HistoryFieldsTest: a step puts "
         "back only the image fields it changed")
def image_fields(s):
    paths = [f"C:/imgs/img{i}.tif" for i in range(3)]
    s.outside({"do": "set_classes", "values": ["ship"]},
              *[add_image(path) for path in paths])
    s.edit("Import ground truth", [add_label(paths[0], "ship", 5, 5, 0.0,
                                             0.0)],
           all_labels=True, images=paths, lists=["classes"])
    s.outside(*[set_image(path, "location", "Port") for path in paths])
    s.place(paths[1], "ship", 7, 7)
    s.undo()
    s.undo()
    assert [i.location for i in s.p.images.values()] == ["Port"] * 3
    assert s.p.label_count == 0
    s.redo()
    assert [i.location for i in s.p.images.values()] == ["Port"] * 3
    s.redo()
    s.clear()
    # Undoing a flag keeps its neighbours' tags, and a header read since.
    s.outside(set_image(paths[1], "original_width", 0),
              set_image(paths[1], "original_height", 0))
    s.flag(paths[1])
    s.outside(set_image(paths[1], "original_width", 180),
              set_image(paths[1], "original_height", 200),
              set_image(paths[1], "location", "Quay"))
    s.undo()
    image = s.p.images[paths[1]]
    assert (image.original_width, image.original_height, image.location,
            image.hard_negative_source) == (180, 200, "Quay", False)
    s.redo()
    s.clear()
    # A step that changed a field still restores it.
    s.outside(set_image(paths[0], "location", "A"),
              set_image(paths[1], "location", ""),
              set_image(paths[2], "location", ""))
    s.locate(paths, "B")
    s.outside(set_image(paths[1], "location", "C"))
    s.undo()
    assert [i.location for i in s.p.images.values()] == ["A", "", ""]
    s.redo()
    assert [i.location for i in s.p.images.values()] == ["B", "B", "B"]


@session("Re-seat labels: the recorded size and georeferencing of an image "
         "are put back with its labels")
def image_geometry(s):
    s.outside({"do": "set_classes", "values": ["ship"]},
              add_image(A, 200, 200), add_image(B, 200, 200),
              set_image(A, "affine_coeffs",
                        [0.5, 0.0, 500000.0, 0.0, -0.5, 5000000.0]),
              set_image(A, "crs_epsg", 32633),
              add_label(A, "ship", 50, 50, 14.9, 45.1),
              add_label(A, "ship", 150, 60, None, None))
    s.edit("Re-seat labels", [
        set_image(A, "original_width", 180),
        set_image(A, "affine_coeffs",
                  [0.5, 0.0, 500010.0, 0.0, -0.5, 5000000.0]),
        move_label(1, 30, 50, 14.9, 45.1), move_label(2, 130, 60, None, None),
    ], labels=[1, 2], images=[A], lists=["model_review"])
    s.undo()
    image = s.p.images[A]
    assert (image.original_width, image.affine_coeffs[2]) == (200, 500000.0)
    s.redo()
    assert (image.original_width, image.affine_coeffs[2]) == (180, 500010.0)
    # The georeferencing taken away and given, the CRS as text (the
    # survey project's local grid).
    survey = json.loads((FIXTURES / "project" / "written"
                         / "survey.geolabel").read_text(encoding="utf-8"))
    grid = next(image for image in survey["images"] if "crs_wkt" in image)
    s.edit("Georeference", [set_image(A, "affine_coeffs", None),
                            set_image(A, "crs_epsg", None),
                            set_image(B, "affine_coeffs",
                                      grid["affine_coeffs"]),
                            set_image(B, "crs_wkt", grid["crs_wkt"])],
           images=[A, B])
    s.round_trip()


@session("test_remove_missing.py HistoryTest: removed images return with "
         "their labels, in their places")
def removing_images(s):
    paths = ["x:/a.tif", "x:/b.tif", "x:/c.tif"]
    s.outside({"do": "set_classes", "values": ["ship"]},
              *[add_image(path) for path in paths],
              add_label(paths[0], "ship", 1, 1), add_label(paths[0], "ship",
                                                           2, 2),
              *[add_label(paths[1], "ship", i, i) for i in range(3)],
              add_label(paths[2], "ship", 9, 9),
              {"do": "link", "first": 1, "second": 3})
    before = s.p.content_digest()
    s.remove_missing(paths[1])
    assert s.p.label_count == 3
    s.undo()
    assert s.p.label_count == 6 and s.p.content_digest() == before
    s.remove_missing(paths[0], paths[1])
    assert list(s.p.images) == [paths[2]]
    s.undo()
    assert list(s.p.images) == paths
    s.redo()
    assert list(s.p.images) == [paths[2]]
    s.undo()
    s.flag(paths[0])
    assert s.h._undo[-1].image_order_before is None


@session("test_audit_2101_scale.py HistoryPlacesTest: sweeps over the "
         "labels of one image, and where they return to")
def places_in_a_list(s):
    s.outside({"do": "set_classes", "values": ["car", "auto"]},
              add_image(A, 4000, 3000),
              *[add_label(A, "car", i * 7 % 4000, i, 0.0, 0.0)
                for i in range(40)])
    ids = s.ids(A)
    s.edit("Describe", [set_label(i, "description", "x") for i in ids],
           labels=ids)
    do_undo_redo(s, lambda: s.edit(
        "Rename", [{"do": "rename_class", "old": "car", "new": "auto"}],
        labels=ids, lists=["classes"]))
    s.undo()
    run = ids[10:25]
    s.edit("Remove", [remove_label(i) for i in run], labels=run)
    s.undo()
    assert s.ids(A) == ids
    # Places need not follow the ids.
    s.outside({"do": "reverse_labels", "path": A})
    order = s.ids(A)
    s.edit("Rename", [{"do": "rename_class", "old": "car", "new": "auto"}],
           labels=ids, lists=["classes"])
    s.undo()
    assert s.ids(A) == order
    s.edit("Remove", [remove_label(i) for i in order[5:12]],
           labels=order[5:12])
    s.undo()
    assert s.ids(A) == order
    # Neighbours taken out in one turn return in their order.
    depth = len(s.h)
    for label_id in (order[3], order[4]):
        s.remove(label_id, coalesce=5)
    assert len(s.h) == depth + 1
    s.undo()
    assert s.ids(A) == order
    s.redo()
    s.undo()
    # Not neighbours, the one nearer the front first: the second is
    # recorded at the place it had once the first was gone, and the joined
    # step takes that place back through the first removal, so both
    # return to their own places (2.11.7; 2.11.6 put the second one place
    # early).
    for label_id in (order[3], order[20]):
        s.remove(label_id, coalesce=6)
    s.undo()
    assert s.ids(A) == order
    s.redo()
    s.undo()
    # A label the edit named and left alone, moved up one place by the
    # one that went: redo puts it at the place it had afterwards.
    order = s.ids(A)
    s.edit("Clean close labels", [remove_label(order[3])],
           labels=[order[3], order[8]])
    s.undo()
    assert s.ids(A) == order
    s.redo()
    assert s.ids(A) == order[:3] + order[4:]
    s.undo()
    # Places alone are a change: nothing of any label differs.
    s.edit("Sort labels", [{"do": "reverse_labels", "path": A}], labels=ids)
    assert s.h.undo_name() == "Sort labels" and s.ids(A) == order[::-1]
    s.undo()
    assert s.ids(A) == order
    s.redo()
    # And so is the image alone: a label taken to the same place of
    # another image's list, as it is.
    s.outside(add_image(B, 4000, 3000))
    first = s.ids(A)[0]
    label = s.label(first)
    s.edit("Move label", [move_label(first, label.pixel_x, label.pixel_y,
                                     label.lon, label.lat, path=B)],
           labels=[first])
    assert s.h.undo_name() == "Move label" and s.ids(B) == [first]
    s.undo()
    assert s.ids(A)[0] == first and s.ids(B) == []
    s.redo()
    assert s.ids(B) == [first]


# test_hunt_2102_history.py, ForgetImagesTest

@session("H3: a step across images stays without the removed image")
def a_step_across_images_stays(s):
    three(s)
    on_a, on_x = s.place(A), s.place(X)
    s.edit_classes(["boat"])
    s.remove_image(X)
    assert s.h.undo_name() == "Edit classes"
    assert s.undo() == "Edit classes"
    assert s.p.classes == ["car", "boat"] and s.ids(A) == [on_a]
    assert s.label(on_x) is None and X not in s.p.images
    assert s.redo() == "Edit classes"
    assert (s.p.classes, s.ids(A)) == (["boat"], [])


@session("H3: an older step no longer writes a lost class back")
def an_older_step_and_a_lost_class(s):
    three(s)
    one = s.place(A)
    s.place(X)
    s.describe(one, "moored")
    s.rename("car", "van")
    s.remove_image(X)
    assert s.undo() == "Rename class"
    assert (s.label(one).class_name, s.p.classes) == ("car", ["car", "boat"])
    assert s.undo() == "Describe label"
    assert s.redo() == "Describe label"
    assert s.redo() == "Rename class"
    assert (s.label(one).class_name, s.label(one).description,
            s.p.classes) == ("van", "moored", ["van", "boat"])


@session("H3: the redo line keeps its steps in their order")
def the_redo_line_keeps_its_order(s):
    three(s)
    s.place(X)
    s.rename("car", "van")
    two = s.place(A, cls="van")
    s.undo()
    s.undo()
    s.remove_image(X)
    assert s.names() == ([], ["Rename class", "Place label"])
    assert s.redo() == "Rename class"
    assert s.redo() == "Place label"
    assert s.label(two).class_name == "van"


@session("H3: undo then redo of what is left returns the project; an "
         "object keeps one Group ID")
def what_is_left_round_trips(s):
    three(s)
    one, two, three_ = s.place(A), s.place(X), s.place(B)
    s.describe(three_, "stern view")
    s.link(three_, one)
    s.link(two, three_)
    s.group(one, "convoy lead")
    s.reclass(one, "tanker")
    s.review([one, two, three_], "accepted")
    s.edit_classes(["tanker", "car"])
    s.remove_image(X)
    assert s.round_trip() == [
        "Edit classes", "Review labels", "Change class", "Set group ID",
        "Link labels", "Link labels", "Describe label", "Place label",
        "Place label"]
    for name in ("Edit classes", "Review labels", "Change class",
                 "Set group ID", "Link labels", "Link labels"):
        assert s.undo() == name
    assert s.label(one).object_id != s.label(three_).object_id


@session("H3: only a step with nothing left goes, and the order stays")
def only_a_step_with_nothing_left_goes(s):
    three(s)
    one, two = s.place(A), s.place(X)
    s.describe(one, "a")
    s.describe(two, "x")
    s.review([one, two], "accepted")
    s.describe(one, "b")
    s.describe(two, "y")
    s.undo()
    s.undo()
    s.remove_image(X)
    assert s.names() == (["Place label", "Describe label", "Review labels"],
                         ["Describe label"])
    assert s.redo() == "Describe label"
    assert s.label(one).description == "b"


@session("H3: the id counter alone does not keep a step; a step whose "
         "remaining states do not differ goes")
def steps_that_do_nothing_any_more(s):
    three(s)
    s.place(X)
    s.remove_image(X)
    assert not s.h.can_undo()
    s.outside(add_image(X))
    one, two = s.place(A), s.place(X)
    s.review([one], "accepted")
    s.review([one, two], "accepted")
    s.link(one, two)
    s.remove_image(X)
    assert s.names()[0] == ["Place label", "Review labels"]


@session("H3: image states of the removed image go, the others stay; an "
         "entry a step made is not made again")
def image_states_of_the_removed_image(s):
    three(s)
    s.locate([A, X], "Bay")
    s.remove_image(X)
    assert s.undo() == "Set location"
    assert s.p.images[A].location == ""
    assert s.redo() == "Set location"
    assert X not in s.p.images
    new = "C:/u/c.tif"
    s.edit("Flag image", [add_image(new, 10, 10),
                          set_image(new, "hard_negative_source", True),
                          set_image(A, "location", "Harbour")],
           images=[new, A])
    assert s.h._undo[-1].image_order_after is not None
    s.remove_image(new)
    assert s.h._undo[-1].image_order_before is None
    s.round_trip()
    assert s.undo() == "Flag image"
    assert s.p.images[A].location == "Bay" and new not in s.p.images


@session("H3: the order of the images is restored for those that remain")
def the_order_of_the_images_that_remain(s):
    three(s)
    on_b, on_x = s.place(B), s.place(X)
    s.remove_missing(B, X)
    s.undo()
    assert list(s.p.images) == [A, B, X]
    s.remove_image(X)
    assert s.names() == (["Place label"], ["Remove missing images"])
    assert s.redo() == "Remove missing images"
    assert list(s.p.images) == [A]
    s.outside(add_image("C:/u/later.tif", 10, 10))
    assert s.undo() == "Remove missing images"
    assert list(s.p.images) == [A, B, "C:/u/later.tif"]
    assert s.ids(B) == [on_b] and s.label(on_x) is None


@session("H3: paths are compared as the project keys them, whichever "
         "spelling a label, an edit or the removal gave")
def paths_in_other_spellings(s):
    three(s)
    spelled = "C:/u/sub/../x.tif"
    s.edit("Place label", [add_label(spelled, "car", 5, 5)])
    s.locate([spelled], "Bay")
    s.remove_image(X)
    assert s.names() == ([], [])
    s.outside(add_image(X))
    s.place(B)
    s.forget("C:/u/sub/../b.tif")
    assert not s.h.can_undo()
    # An image named twice by one edit, in two spellings.
    s.edit("Set location", [set_image(A, "location", "Quay")],
           images=["C:\\u\\a.tif", A])
    s.undo()
    assert s.p.images[A].location == ""
    s.redo()
    s.forget("C:\\u\\.\\a.tif")
    assert not s.h.can_undo()


@session("H3: a step that only made the removed entry is dropped, also "
         "when the image order is the only place it names it")
def a_step_that_only_made_the_removed_entry(s):
    three(s)
    new = "C:/u/c.tif"
    s.flag(new, make=add_image(new, 10, 10))
    assert s.names()[0] == ["Flag hard negative"]
    s.remove_image(new)
    assert s.names() == ([], [])
    s.push_order("Reorder", (A, B, X), (A, B))
    assert s.names()[0] == ["Reorder"]
    s.forget(X)
    assert s.names() == ([], [])
    # A step of the order alone, undone and redone.
    s.push_order("Reorder", (X, B, A), (A, B, X))
    s.undo()
    assert list(s.p.images) == [X, B, A]
    s.redo()
    assert list(s.p.images) == [A, B, X]
    s.forget(B)
    assert s.names()[0] == ["Reorder"]
    s.undo()
    assert list(s.p.images) == [X, A, B]


@session("H3: listeners hear a step dropped, and nothing when every step "
         "is kept")
def listeners_and_a_step_dropped(s):
    three(s)
    one, two = s.place(A), s.place(X)
    s.review([one, two], "accepted")
    s.place(B)
    heard = s.heard
    s.remove_image(B)
    assert s.heard == heard + 1 and s.h.undo_name() == "Review labels"
    s.remove_image(X)
    assert s.heard == heard + 2
    assert s.names()[0] == ["Place label", "Review labels"]
    s.outside(add_image(X), add_image(B))
    three_, four = s.place(A), s.place(A)
    s.link(three_, four)
    s.move(four, X)
    heard, position = s.heard, s.h.position()
    s.remove_image(X)
    assert s.heard == heard and s.h.position() == position
    s.remove_image(B)
    s.forget()
    assert s.heard == heard


@session("H3: a step that names no removed image is untouched")
def steps_that_name_no_removed_image(s):
    three(s)
    one = s.place(A)
    s.place(X)
    s.describe(one, "moored")
    s.locate([A, B], "Bay")
    s.edit_classes(["car", "boat", "van"])
    s.remove_image(X)
    assert [step.name for step in s.h._undo] == [
        "Place label", "Describe label", "Set location", "Edit classes"]
    s.round_trip()


# test_hunt_2102_history.py, MovedLabelTest

@session("H3: moved onto the removed image, undo returns it")
def moved_onto_the_removed_image(s):
    three(s)
    one = s.place(A)
    s.describe(one, "moored")
    s.move(one, X)
    s.remove_image(X)
    assert s.label(one) is None
    assert s.undo() == "Move label"
    assert (s.ids(A), s.label(one).description, s.label(one).pixel_x) == (
        [one], "moored", 10.0)
    assert s.redo() == "Move label"
    assert s.label(one) is None and s.ids(A) == []


@session("H3: moved off the removed image, undo takes it away")
def moved_off_the_removed_image(s):
    three(s)
    one = s.place(X)
    s.reclass(one, "tug")
    s.move(one, A)
    s.remove_image(X)
    assert s.names()[0] == ["Change class", "Move label"]
    assert s.undo() == "Move label"
    assert s.label(one) is None
    assert s.undo() == "Change class"
    assert s.p.classes == ["car", "boat"]
    assert s.redo() == "Change class"
    assert s.redo() == "Move label"
    assert (s.ids(A), s.label(one).class_name, s.label(one).pixel_x) == (
        [one], "tug", 50.0)


@session("H3: moved there and back, the round trip returns the project")
def moved_there_and_back(s):
    three(s)
    one = s.place(A)
    s.move(one, X, x=50.0)
    s.move(one, A, x=90.0)
    s.remove_image(X)
    assert s.round_trip() == ["Move label", "Move label", "Place label"]
    assert s.undo() == "Move label"
    assert s.label(one) is None
    assert s.undo() == "Move label"
    assert s.label(one).pixel_x == 10.0


@session("H3: the redo line of a moved label")
def the_redo_line_of_a_moved_label(s):
    three(s)
    one = s.place(X)
    s.move(one, A)
    s.describe(one, "moored")
    for _ in range(3):
        s.undo()
    s.remove_image(X)
    assert s.names() == ([], ["Move label", "Describe label"])
    assert s.redo() == "Move label"
    assert s.ids(A) == [one]
    assert s.redo() == "Describe label"
    s.round_trip()


@session("H3: a returning label takes the place it had before the move")
def a_returning_label_takes_its_place(s):
    three(s)
    first, moved, third, fourth = (s.place(A, x=float(x))
                                   for x in (10, 20, 30, 40))
    s.move(moved, X)
    fifth = s.place(A, x=50.0)
    s.remove(third)
    assert s.ids(A) == [first, fourth, fifth]
    s.remove_image(X)
    assert s.undo() == "Remove label"
    assert s.undo() == "Place label"
    assert s.ids(A) == [first, third, fourth]
    assert s.undo() == "Move label"
    assert s.ids(A) == [first, moved, third, fourth]
    for name in ("Move label", "Place label", "Remove label"):
        assert s.redo() == name
    assert s.ids(A) == [first, fourth, fifth]
    s.round_trip()


@session("H3: a linked pair whose moved view went with the image")
def a_linked_pair_moved_onto_the_removed_image(s):
    three(s)
    stays, moves = s.place(A), s.place(B)
    s.link(stays, moves)
    s.group(stays, "tow-7")
    s.move(moves, X)
    s.remove_image(X)
    assert s.p.get_linked_labels(stays) == []
    assert s.undo() == "Move label"
    assert s.label(moves).object_id == s.label(stays).object_id
    assert s.undo() == "Set group ID"
    assert s.undo() == "Link labels"
    assert s.label(moves).object_id != s.label(stays).object_id
    for name in ("Link labels", "Set group ID", "Move label"):
        assert s.redo() == name
    assert s.label(moves) is None and s.label(stays).group_id == "tow-7"


@session("H3: a linked pair whose view moved off the removed image")
def a_linked_pair_moved_off_the_removed_image(s):
    three(s)
    stays, moves = s.place(A), s.place(X)
    s.link(moves, stays)
    s.group(stays, "tow-7")
    s.move(moves, B)
    s.remove_image(X)
    shared = s.label(stays).object_id
    assert s.undo() == "Move label"
    assert s.label(moves) is None
    assert s.undo() == "Set group ID"
    assert s.undo() == "Link labels"
    assert s.label(stays).object_id != shared
    for name in ("Link labels", "Set group ID", "Move label"):
        assert s.redo() == name
    assert (s.label(stays).object_id, s.label(moves).object_id) == (
        shared, shared)
    assert s.ids(B) == [moves]


@session("H3: a move that made the entry of the image removed; both "
         "images of a move removed")
def a_move_that_made_the_entry(s):
    three(s)
    new = "C:/u/new.tif"
    one = s.place(A)
    s.move(one, new)
    assert list(s.h._undo[-1].images_after) == [new]
    s.remove_image(new)
    assert s.undo() == "Move label"
    assert s.ids(A) == [one] and new not in s.p.images
    assert s.redo() == "Move label"
    assert new not in s.p.images and s.label(one) is None
    s.undo()
    s.move(one, X)
    s.describe(one, "moored")
    s.remove_image(A)
    assert s.names()[0] == ["Move label", "Describe label"]
    s.remove_image(X)
    assert s.names() == ([], [])


@session("An edit outside the history between steps: the label it removed "
         "returns with an older step, the one it added stays")
def edits_outside_the_history(s):
    small(s)
    s.describe(2, "first")
    s.outside(remove_label(2), add_label(A, "boat", 60, 60),
              set_label(1, "description", "by a script"))
    s.describe(1, "second")
    s.undo()
    assert s.label(1).description == "by a script"
    s.undo()
    assert s.label(2).description == "" and s.ids(A) == [1, 2, 3, 5]
    s.redo()
    s.redo()
    # An image taken away without a word to the history: what its steps
    # hold of it has nowhere to return to.
    s.describe(4, "on b")
    s.outside(remove_image(B))
    s.undo()
    assert s.label(4) is None
    s.redo()
    s.round_trip()


@session("An attribution or a mask with its fields in another order is "
         "the same label: no step")
def fields_in_another_order(s):
    small(s)
    ruth = {"by": "ruth", "at": "2026-11-01T10:00:00Z"}
    ana = {"at": "2026-11-02T09:30:00Z", "by": "ana"}
    mask = a_mask()
    s.outside(set_label(1, "attribution", {"created": ruth, "class": ana}),
              set_label(1, "masks", [mask, a_mask("shadow")]))
    turned = {"class": {"by": "ana", "at": "2026-11-02T09:30:00Z"},
              "created": ruth}
    s.edit("Stamp", [set_label(1, "attribution", turned),
                     set_label(1, "masks", [dict(reversed(mask.items())),
                                            a_mask("shadow")])],
           labels=[1])
    assert not s.h.can_undo()
    # With something else changed as well, it is a step like any other,
    # and each side keeps the order it had.
    s.edit("Stamp", [set_label(1, "attribution",
                               {"created": ruth, "class": ana}),
                     set_label(1, "masks", [mask, a_mask("shadow")]),
                     set_label(1, "confidence", 3)], labels=[1])
    assert s.h.undo_name() == "Stamp"
    s.undo()
    s.redo()
    # The masks in another order are other masks.
    s.edit("Stamp", [set_label(1, "masks", [a_mask("shadow"), mask])],
           labels=[1])
    assert len(s.h) == 2


@session("A gesture that goes on after an image was forgotten, and after "
         "its step was undone and redone")
def a_gesture_goes_on(s):
    three(s)
    ids = [s.place(path, x=float(x)) for x, path in
           enumerate((A, A, X, X, B, A))]
    s.clear()
    for label_id in (ids[2], ids[0], ids[1]):
        s.edit("Review labels", [set_label(label_id, "review", "accepted")],
               labels=[label_id], coalesce=9)
    s.remove_image(X)
    for label_id in (ids[4], ids[0], ids[5]):
        s.edit("Review labels", [set_label(label_id, "review", "rejected")],
               labels=[label_id], coalesce=9)
    assert len(s.h) == 1
    s.undo()
    assert [s.label(i).review for i in (ids[0], ids[1], ids[4])] == [""] * 3
    s.redo()
    assert [s.label(i).review for i in (ids[0], ids[1], ids[4])] == [
        "rejected", "accepted", "rejected"]
    s.edit("Review labels", [set_label(ids[1], "review", "recheck")],
           labels=[ids[1]], coalesce=9)
    s.undo()
    s.describe(ids[0], "another line")
    s.edit("Review labels", [set_label(ids[1], "review", "recheck")],
           labels=[ids[1]], coalesce=9)
    s.edit("Review labels", [set_label(ids[0], "review", "recheck")],
           labels=[ids[0]], coalesce=9)
    assert s.names()[0] == ["Describe label", "Review labels"]
    s.round_trip()


@session("test_history.py CoalescedPlacesTest (2.11.7): edits joined into "
         "one step put every label back in its place, undone or redone")
def joined_edits_keep_places(s):
    s.outside({"do": "set_classes", "values": ["car"]},
              add_image(A), add_image(B),
              *[add_label(A, "car", 10 + i, 10) for i in range(4)],
              add_label(B, "car", 50, 50))
    order = s.ids(A)
    a, b, c, d = order
    # Two removals apart, either one first.
    for first, second in ((a, c), (c, a), (a, d), (b, c), (c, b)):
        depth = len(s.h)
        token = s.new_turn()
        s.remove(first, coalesce=token)
        s.remove(second, coalesce=token)
        assert len(s.h) == depth + 1
        after = s.ids(A)
        s.undo()
        assert s.ids(A) == order
        s.redo()
        assert s.ids(A) == after
        s.undo()
    # Three in one turn.
    token = s.new_turn()
    for label_id in (b, d, a):
        s.remove(label_id, coalesce=token)
    assert s.ids(A) == [c]
    s.undo()
    assert s.ids(A) == order
    # An edit, then a removal in front of the edited label: the edited
    # label's place was recorded before that removal, and redo puts it
    # where it was left, not a place too far.
    token = s.new_turn()
    s.edit("Edit", [set_label(c, "description", "wake")], labels=[c],
           coalesce=token)
    s.edit("Edit", [remove_label(a)], labels=[a], coalesce=token)
    after = s.ids(A)
    s.undo()
    assert s.ids(A) == order
    s.redo()
    assert s.ids(A) == after
    s.round_trip()


@session("test_history.py CoalescedPlacesTest, any run: removing, placing, "
         "describing and moving labels between two images, joined into "
         "one step, undone and redone (2.11.7)")
def any_run_of_joined_edits(s):
    s.outside({"do": "set_classes", "values": ["car"]},
              add_image(A), add_image(B),
              *[add_label(A, "car", 10 + i, 10) for i in range(4)],
              add_label(B, "car", 50, 50))
    rng = random.Random(2117)
    for trial in range(60):
        start = (s.ids(A), s.ids(B), s.p.content_digest())
        depth = len(s.h)
        token = s.new_turn()
        for _ in range(rng.randint(2, 6)):
            ids = s.all_ids()
            kind = rng.choice(("remove", "place", "describe", "move")
                              if ids else ("place",))
            target = rng.choice(ids) if ids else None
            named = [target] if target is not None else []
            if kind == "remove":
                actions = [remove_label(target)]
            elif kind == "place":
                actions = [add_label(rng.choice((A, B)), "car", 1, 1)]
            elif kind == "describe":
                actions = [set_label(target, "description", f"d{trial}")]
            else:
                other = B if target in s.ids(A) else A
                actions = [move_label(target, 2, 2, path=other)]
            s.edit("Edit", actions, labels=named, coalesce=token)
        after = (s.ids(A), s.ids(B), s.p.content_digest())
        if len(s.h) != depth + 1:
            continue
        s.undo()
        assert (s.ids(A), s.ids(B), s.p.content_digest()) == start, trial
        s.redo()
        assert (s.ids(A), s.ids(B), s.p.content_digest()) == after, trial
        s.undo()


@session("What the Python history does at its edges, kept as it is")
def at_the_edges(s):
    small(s)
    new = "C:/u/c.tif"
    # An image named by a step while the project had no entry for it:
    # undo takes away an entry made since, when it has no labels.
    s.edit("Set location", [set_image(A, "location", "Bay")],
           images=[A, new])
    s.outside(add_image(new, 10, 10))
    s.undo()
    assert new not in s.p.images
    s.redo()
    # ...and leaves one that has labels.
    s.outside(add_image(new, 10, 10), add_label(new, "car", 1, 1))
    s.undo()
    assert new in s.p.images
    s.redo()
    # An image's group and name are compared, and not put back.
    s.edit("Regroup", [set_image(A, "group", "elsewhere")], images=[A])
    assert s.h.undo_name() == "Regroup"
    s.undo()
    assert s.p.images[A].group == "elsewhere"
    s.redo()
    # An image removed by an edit that did not name its labels returns
    # without them.
    s.edit("Remove", [remove_image(B)], images=[B])
    s.undo()
    assert s.p.images[B].labels == [] and s.label(4) is None
    s.redo()
    s.undo()
    # A label the edit did not name, removed by it: undo does not know.
    s.edit("Remove label", [remove_label(1), remove_label(2)], labels=[1])
    s.undo()
    assert s.ids(A) == [1, 3]
    s.redo()
    assert s.ids(A) == [3]
    # Labels named that the project does not have, and one made and
    # moved within one edit.
    s.edit("Place label", [add_label(A, "boat", 3, 3),
                           move_label(s.p._next_id, 4, 4, path=new)],
           labels=[97, 98])
    s.undo()
    s.redo()
    s.round_trip()


# -- long sessions by a seeded generator ----------------------------------------------

GEO = [0.5, 0.0, 500000.0, 0.0, -0.5, 5000000.0]
CLASSES = ["car", "boat", "tug", "barge", "buoy", "wreck"]
TEXTS = ["", "moored", "stern view", "wake", "spring pass", "under way"]
GROUPS = ["", "tow-7", " convoy lead ", "HULL-77"]
REVIEWS = ["", "accepted", "rejected", "recheck"]


class Generated(Session):
    """A session whose operations a seeded generator picks, each from what
    the project then holds."""

    def __init__(self, name, about, seed, limit=H.DEFAULT_LIMIT, start=""):
        super().__init__(name, about, limit, start, stacks=False)
        self.rng = random.Random(seed)
        self.made = 0               # images made so far
        self.stamp = 0

    def begin(self):
        paths = [f"C:/r/img{i}.tif" for i in range(5)]
        self.made = len(paths)
        rng = self.rng
        self.outside(
            {"do": "set_classes", "values": CLASSES[:3]},
            *[add_image(path, 400, 300) for path in paths[:4]],
            add_image(paths[4], 0, 0),       # a size not known yet
            set_image(paths[0], "affine_coeffs", GEO),
            set_image(paths[0], "crs_epsg", 32633),
            *[add_label(rng.choice(paths), rng.choice(CLASSES[:3]),
                        *self.pixel(), *self.ground()) for _ in range(14)],
            {"do": "link", "first": 1, "second": 2},
            {"do": "link", "first": 2, "second": 5},
            {"do": "link", "first": 7, "second": 8},
            {"do": "set_group_id", "id": 1, "text": "tow-7"},
            {"do": "add_waypoint", "lat": 40.5, "lon": -74.25, "name": ""})

    # -- picking -----------------------------------------------------------------

    def pixel(self) -> tuple:
        return (round(self.rng.uniform(0, 400), 2),
                round(self.rng.uniform(0, 300), 2))

    def ground(self) -> tuple:
        if self.rng.random() < 0.1:
            return None, None
        return (round(self.rng.uniform(14.0, 15.0), 6),
                round(self.rng.uniform(44.0, 45.0), 6))

    def paths(self) -> list:
        return list(self.p.images)

    def a_label(self):
        ids = self.all_ids()
        return self.rng.choice(ids) if ids else None

    def some_labels(self, most=5) -> list:
        ids = self.all_ids()
        self.rng.shuffle(ids)
        return sorted(ids[:self.rng.randint(1, most)])

    def a_path(self):
        paths = self.paths()
        return self.rng.choice(paths) if paths else None

    def new_path(self) -> str:
        self.made += 1
        return f"C:/r/new{self.made}.tif"

    def by(self) -> dict:
        self.stamp += 1
        return {"by": self.rng.choice(["ruth", "ana"]),
                "at": f"2026-12-01T10:{self.stamp // 60 % 60:02d}:"
                      f"{self.stamp % 60:02d}Z"}

    def stamped(self, label_id, field) -> dict:
        attribution = copy.deepcopy(self.label(label_id).attribution)
        attribution[field] = self.by()
        return set_label(label_id, "attribution", attribution)

    # -- the edits -----------------------------------------------------------------

    def do_place(self):
        rng = self.rng
        path = (self.new_path() if rng.random() < 0.08 or not self.paths()
                else self.a_path())
        classes = self.p.classes or ["car"]
        label_id = self.p._next_id
        actions = [add_label(path, rng.choice(classes), *self.pixel(),
                             *self.ground(),
                             description=rng.choice(TEXTS[:3]))]
        if rng.random() < 0.5:
            actions.append(set_label(label_id, "attribution",
                                     {"created": self.by()}))
        self.edit("Place label", actions)

    def do_remove(self):
        if (label_id := self.a_label()) is not None:
            self.remove(label_id, coalesce=self.new_turn())

    def do_remove_box(self):
        """Several labels deleted in one gesture, each reported alone."""
        token = self.new_turn()
        for label_id in self.some_labels(6):
            self.remove(label_id, coalesce=token)

    def do_move(self):
        if (label_id := self.a_label()) is None:
            return
        self.edit("Move label", [move_label(label_id, *self.pixel(),
                                            *self.ground())],
                  labels=[label_id])

    def do_move_across(self):
        if (label_id := self.a_label()) is None:
            return
        rng = self.rng
        path = self.new_path() if rng.random() < 0.3 else self.a_path()
        new_entry = path not in self.p.images
        own = self.p.get_label_by_id(label_id)[0].path
        actions = [move_label(label_id, *self.pixel(), *self.ground(),
                              path=path)]
        if path != own:
            actions += [set_label(label_id, "masks", []),
                        set_label(label_id, "orientation_px_rad", None),
                        set_label(label_id, "orientation_derived", False),
                        set_label(label_id, "orientation_deg", None)]
        self.edit("Move label", actions, labels=[label_id],
                  images=[path] if new_entry else [])

    def do_describe(self):
        if (label_id := self.a_label()) is not None:
            self.describe(label_id, self.rng.choice(TEXTS))

    def do_link(self):
        ids = self.all_ids()
        if len(ids) >= 2:
            one, two = self.rng.sample(ids, 2)
            self.link(one, two)

    def do_link_box(self):
        """Box Link: one link per label, one gesture."""
        ids = self.all_ids()
        if len(ids) < 3:
            return
        chosen = self.rng.sample(ids, min(len(ids), self.rng.randint(3, 5)))
        token = self.new_turn()
        for other in chosen[1:]:
            self.link(chosen[0], other, coalesce=token)

    def do_unlink(self):
        linked = [i for i in self.all_ids() if self.p.get_linked_labels(i)]
        if not linked:
            return
        token = self.new_turn()
        for label_id in self.rng.sample(linked, min(len(linked),
                                                    self.rng.randint(1, 2))):
            self.unlink(label_id, coalesce=token)

    def do_group(self):
        if (label_id := self.a_label()) is not None:
            self.group(label_id, self.rng.choice(GROUPS))

    def do_reclass(self):
        if (label_id := self.a_label()) is None:
            return
        cls = self.rng.choice(CLASSES)
        ids = self.object_ids(label_id)
        new = cls not in self.p.classes
        actions = [{"do": "add_class", "name": cls}] if new else []
        for other in ids:
            if self.label(other).class_name != cls:
                actions += [set_label(other, "class_name", cls),
                            self.stamped(other, "class")]
        self.edit("Change class", actions, labels=ids,
                  lists=["classes"] if new else [])

    def do_review(self):
        ids = self.some_labels()
        if ids:
            self.review(ids, self.rng.choice(REVIEWS))

    def do_rate(self):
        ids = self.some_labels(3)
        if not ids:
            return
        value = self.rng.randint(0, 5)
        actions = []
        for label_id in ids:
            if self.label(label_id).confidence != value:
                actions += [set_label(label_id, "confidence", value),
                            self.stamped(label_id, "confidence")]
        self.edit("Rate confidence", actions, labels=ids)

    def do_size(self):
        """A size typed digit by digit, the linked views following."""
        if (label_id := self.a_label()) is None:
            return
        ids = self.object_ids(label_id)
        token = self.new_turn()
        for _ in range(self.rng.randint(1, 3)):
            length = round(self.rng.uniform(5, 300), 1)
            width = None if self.rng.random() < 0.2 else round(length / 6, 2)
            actions = []
            for other in ids:
                actions += [set_label(other, "length_m", length),
                            set_label(other, "width_m", width)]
            self.edit("Set size", actions, labels=[label_id] if len(ids) == 1
                      else ids, coalesce=token)

    def do_orient(self):
        if (label_id := self.a_label()) is None:
            return
        angle = round(self.rng.uniform(-3.14, 3.14), 4)
        self.edit("Set orientation", [
            set_label(label_id, "orientation_px_rad", angle),
            set_label(label_id, "orientation_deg",
                      round(self.rng.uniform(0, 359.9), 2)),
            set_label(label_id, "orientation_derived", False)],
            labels=[label_id], coalesce=self.new_turn())

    def do_mask(self):
        if (label_id := self.a_label()) is None:
            return
        rng = self.rng
        masks = copy.deepcopy(self.label(label_id).masks)
        if masks and rng.random() < 0.3:
            masks.pop(rng.randrange(len(masks)))
        else:
            start = rng.randint(0, 9000)
            masks.append(a_mask(rng.choice(["hull", "shadow", "wake"]),
                                f"{start},{rng.randint(1, 500)},"
                                f"{rng.randint(1, 400)}"))
        self.edit("Paint mask", [set_label(label_id, "masks", masks)],
                  labels=[label_id])

    def do_edit_classes(self):
        rng = self.rng
        classes = list(self.p.classes)
        if classes and rng.random() < 0.6:
            classes.remove(rng.choice(classes))
        if rng.random() < 0.5:
            extra = rng.choice(CLASSES)
            if extra not in classes:
                classes.append(extra)
        rng.shuffle(classes)
        self.edit_classes(classes)

    def do_rename(self):
        if not self.p.classes:
            return
        old = self.rng.choice(self.p.classes)
        self.rename(old, self.rng.choice(CLASSES + ["van", old]))

    def do_add_class(self):
        name = self.rng.choice(CLASSES)
        if name not in self.p.classes:
            self.edit("Add class", [{"do": "add_class", "name": name}],
                      lists=["classes"])

    def do_presets(self):
        rng = self.rng
        if rng.random() < 0.5:
            values = rng.sample(TEXTS[1:], rng.randint(0, 3))
            self.edit("Edit description presets",
                      [{"do": "set_descriptions", "values": values}],
                      lists=["descriptions"])
        else:
            values = rng.sample(["hull", "shadow", "wake"], rng.randint(0, 3))
            self.edit("Edit mask names",
                      [{"do": "set_mask_names", "values": values}],
                      lists=["mask_names"])

    def do_waypoint(self):
        rng = self.rng
        lists = ["waypoints", "_next_waypoint_id"]
        points = self.p.waypoints
        choice = rng.random()
        if not points or choice < 0.5:
            self.edit("Add waypoint", [{
                "do": "add_waypoint", "lat": round(rng.uniform(-60, 60), 5),
                "lon": round(rng.uniform(-179, 179), 5),
                "name": rng.choice(["", "  Dock ", "anchorage"])}],
                lists=lists)
        elif choice < 0.75:
            self.edit("Rename waypoint", [{
                "do": "rename_waypoint", "id": rng.choice(points).id,
                "name": rng.choice(["pier", "  ", "quay 4"])}], lists=lists)
        else:
            self.edit("Remove waypoint", [{
                "do": "remove_waypoint", "id": rng.choice(points).id}],
                lists=lists)

    def do_flag(self):
        if self.rng.random() < 0.2:
            path = self.new_path()
            self.flag(path, make=add_image(path, 400, 300))
        elif (path := self.a_path()) is not None:
            self.flag(path)

    def do_locate(self):
        paths = self.paths()
        if paths:
            chosen = self.rng.sample(paths, self.rng.randint(1, len(paths)))
            self.locate(chosen, self.rng.choice(["", "Bay", "New York Area"]))

    def do_remove_missing(self):
        paths = self.paths()
        if len(paths) > 3:
            self.remove_missing(*self.rng.sample(paths,
                                                 self.rng.randint(1, 2)))

    def do_reseat(self):
        """The file was cropped: the record follows, the labels shift."""
        if (path := self.a_path()) is None:
            return
        image = self.p.images[path]
        ids = [lab.id for lab in image.labels]
        if not ids:
            return
        shift = float(self.rng.randint(1, 40))
        actions = [set_image(path, "original_width",
                             max(image.original_width - int(shift), 1)),
                   set_image(path, "original_height",
                             max(image.original_height, 1))]
        if image.affine_coeffs is not None:
            moved = list(image.affine_coeffs)
            moved[2] += shift * moved[0]
            actions.append(set_image(path, "affine_coeffs", moved))
        for lab in image.labels:
            actions.append(move_label(lab.id, lab.pixel_x - shift,
                                      lab.pixel_y, lab.lon, lab.lat))
        self.edit("Re-seat labels", actions, labels=ids, images=[path],
                  lists=["model_review"])

    def do_clear_labels(self):
        self.edit("Clear all labels", [{"do": "clear_labels"}],
                  all_labels=True)

    def do_import(self):
        """Import Ground Truth: labels onto some images, a class, presets."""
        rng = self.rng
        paths = self.paths()
        if not paths:
            return
        matched = rng.sample(paths, min(len(paths), rng.randint(1, 3)))
        cls = rng.choice(CLASSES)
        actions = [{"do": "add_class", "name": cls}]
        for path in matched:
            for _ in range(rng.randint(0, 3)):
                actions.append(add_label(path, cls, *self.pixel(),
                                         *self.ground(),
                                         description="imported"))
        if rng.random() < 0.5:
            actions.append({"do": "set_descriptions",
                            "values": self.p.descriptions + ["imported"]})
        self.edit("Import ground truth", actions, all_labels=True,
                  images=matched,
                  lists=["classes", "descriptions", "mask_names"])

    def do_nothing(self):
        """A dialog cancelled, a value set to what it was."""
        if (label_id := self.a_label()) is not None:
            self.describe(label_id, self.label(label_id).description)

    def do_fail(self):
        if (label_id := self.a_label()) is not None:
            self.edit("Oops", [set_label(label_id, "description", "half"),
                               {"do": "fail"}], labels=[label_id])

    def do_outside(self):
        """What reaches the project without the history: a header read, a
        script, an older build."""
        rng = self.rng
        choice = rng.random()
        path = self.a_path()
        if path is None:
            self.outside(add_image(self.new_path(), 400, 300))
        elif choice < 0.25:
            self.outside(set_image(path, "location",
                                   rng.choice(["", "Port", "Quay"])))
        elif choice < 0.45:
            self.outside(set_image(path, "original_width",
                                   rng.choice([400, 380, 512])),
                         set_image(path, "original_height",
                                   rng.choice([300, 256])))
        elif choice < 0.55:
            self.outside(set_image(
                path, "hard_negative_source",
                not self.p.images[path].hard_negative_source))
        elif choice < 0.7:
            if (label_id := self.a_label()) is not None:
                self.outside(set_label(label_id, "description",
                                       rng.choice(TEXTS)))
        elif choice < 0.85:
            self.outside(add_label(path, rng.choice(self.p.classes
                                                    or ["car"]),
                                   *self.pixel(), *self.ground()))
        elif choice < 0.93:
            if (label_id := self.a_label()) is not None:
                self.outside(remove_label(label_id))
        elif choice < 0.97:
            self.outside(add_image(self.new_path(), 400, 300))
        elif len(self.paths()) > 3:
            self.outside(remove_image(path))

    def do_undo(self):
        self.undo()

    def do_redo(self):
        self.redo()

    def do_undo_burst(self):
        count = self.rng.randint(2, 9)
        for _ in range(count):
            self.undo()
        for _ in range(self.rng.randint(0, count)):
            self.redo()

    def do_forget(self):
        paths = self.paths()
        if len(paths) > 3:
            self.remove_image(*self.rng.sample(paths, self.rng.randint(1, 2)))

    def do_clear(self):
        self.clear()

    WEIGHTS = (
        ("place", 16), ("remove", 4), ("remove_box", 1.5), ("move", 4),
        ("move_across", 5), ("describe", 5), ("link", 5), ("link_box", 2),
        ("unlink", 3), ("group", 3), ("reclass", 4), ("review", 3),
        ("rate", 3), ("size", 3), ("orient", 2), ("mask", 3),
        ("edit_classes", 1.5), ("rename", 2), ("add_class", 1),
        ("presets", 1.5), ("waypoint", 3), ("flag", 3), ("locate", 2),
        ("remove_missing", 1), ("reseat", 1), ("clear_labels", 0.4),
        ("import", 1.5), ("nothing", 1), ("fail", 0.5), ("outside", 4),
        ("undo", 16), ("redo", 9), ("undo_burst", 2), ("forget", 0.8),
        ("clear", 0.15))
    # What takes labels away.
    THINNING = ("remove", "remove_box", "edit_classes", "remove_missing",
                "clear_labels", "forget")

    def go(self, count: int):
        names = [name for name, _weight in self.WEIGHTS]
        weights = [weight for _name, weight in self.WEIGHTS]
        rng = self.rng
        while len(self.ops) < count:
            name = rng.choices(names, weights)[0]
            # Between a dozen labels and thirty, on at most nine images:
            # enough for an edit to have neighbours, and a small fixture.
            held = len(self.all_ids())
            if held < 12 and name in self.THINNING and rng.random() < 0.7:
                name = "place"
            if held > 30 and name in ("place", "import"):
                name = "remove_box"
            if len(self.paths()) > 9 and rng.random() < 0.3:
                name = "forget"
            getattr(self, f"do_{name}")()


def generated(name, about, seed, count, **kwargs) -> Generated:
    s = Generated(name, about, seed, **kwargs)
    if not kwargs.get("start"):
        s.begin()
    s.go(count)
    return s


# -- checking, and writing ------------------------------------------------------------

def replayed_ascending(s: Session) -> list:
    """The session's operations again, the history's sets walked in
    ascending order: what the C++ history, which walks ids so, must give."""
    H.set = Ascending
    try:
        again = Session(s.name, s.about, s.limit, s.start, s.stacks)
        for op in s.ops:
            again.run(op)
    finally:
        del H.set
    return again.expect


def check(s: Session):
    again = replayed_ascending(s)
    for number, (op, real, sorted_) in enumerate(zip(s.ops, s.expect, again)):
        if real != sorted_:
            raise SystemExit(
                f"{s.name}: operation {number} ({op.get('name', op['op'])}) "
                "comes out differently when label ids are walked in "
                "ascending order; the session cannot be a fixture")


def line(value) -> str:
    return json.dumps(value, separators=(",", ":"))


# The parts of a saved project that a pool holds once, besides its images
# and their labels.
POOLED = ("classes", "waypoints", "descriptions", "mask_names",
          "display_settings")


def write(file_name: str, group: list):
    """One session after the other. Most of what a session expects is
    expected many times over - a label an edit did not touch, a project an
    undo returns to - so each session has a pool of the distinct values,
    and names them by their number in it: an image's labels, a project's
    images and lists, and each operation's project and step summaries."""
    parts = []
    for s in group:
        pool: dict = {}

        def pooled(value) -> int:
            return pool.setdefault(line(value), len(pool))

        steps = []
        for op, expect in zip(s.ops, s.expect):
            expect = dict(expect)
            project = dict(expect["project"])
            images = []
            for image in project["images"]:
                image = dict(image)
                image["labels"] = [pooled(label) for label in image["labels"]]
                images.append(pooled(image))
            project["images"] = images
            for key in POOLED:
                if key in project:
                    project[key] = pooled(project[key])
            expect["project"] = pooled(project)
            for key in ("top", "next"):
                if expect[key] is not None:
                    expect[key] = pooled(expect[key])
            steps.append(line({"op": op, "expect": expect}))
        head = line({"name": s.name, "about": s.about, "limit": s.limit,
                     "start": s.start})
        parts.append(
            head[:-1] + ',\n"pool":[\n' + ",\n".join(pool)
            + '\n],\n"steps":[\n' + ",\n".join(steps) + "\n]}")
    text = "[\n" + ",\n".join(parts) + "\n]\n"
    json.loads(text)                # it is JSON
    (OUT / file_name).write_text(text, encoding="utf-8", newline="\n")
    return len(text)


long_sessions = [
    ("random_1.json", generated(
        "generated 1", "Every kind of edit, undo and redo, at the default "
        "depth", seed=20261207, count=500)),
    ("random_2.json", generated(
        "generated 2", "A history six steps deep: steps fall off the end "
        "all the time", seed=4242, count=400, limit=6)),
    ("random_3.json", generated(
        "generated 3", "On a project that uses every field the format has, "
        "georeferenced images among them", seed=77, count=350,
        start="project/written/survey.geolabel")),
]

for s in sessions + [s for _file, s in long_sessions]:
    check(s)

sizes = {"scenarios.json": write("scenarios.json", sessions)}
for file_name, s in long_sessions:
    sizes[file_name] = write(file_name, [s])

print("sessions:", len(sessions), "+", len(long_sessions), "generated |",
      "operations:", sum(len(s.ops) for s in sessions),
      "+", sum(len(s.ops) for _f, s in long_sessions))
for file_name, size in sizes.items():
    print(f"  {file_name}: {size / 1024:.0f} KB")
for _file, s in long_sessions:
    recorded = sum(1 for e in s.expect if e.get("recorded"))
    undone = sum(1 for op, e in zip(s.ops, s.expect)
                 if op["op"] in ("undo", "redo") and e["returned"])
    held = [sum(len(image["labels"]) for image in e["project"]["images"])
            for e in s.expect]
    print(f"  {s.name}: {recorded} steps recorded, {undone} undone or "
          f"redone, {sum(held) / len(held):.0f} labels on average, "
          f"{max(held)} at most, history {max(e['length'] for e in s.expect)}"
          " deep at most")
