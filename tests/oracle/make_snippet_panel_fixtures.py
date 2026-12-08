"""Expected behaviour of the Snippet Panel, from the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_snippet_panel_fixtures.py

It writes tests/fixtures/snippet_panel/sessions.json. The file is
committed, so a C++ test run needs no Python.

Each session drives the Python app's own SnippetPanel (app/snippet_panel.py)
offscreen through random steps: the project's labels fed again (classes,
Group IDs and links changed, labels gone and come), a label placed or
removed one at a time as the main window hands it on, the filter, the
linked object, and the size. After every step it records the filter's
choices and which is chosen, the second box's (whether shown), and the
tiles listed: their labels, captions and tooltips. No picture is read:
the panel's reader is stopped, so no caption is marked unreadable.
"""
import json
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

from PyQt5.QtWidgets import QApplication                         # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv[:1])

from app.snippet_panel import SnippetPanel                       # noqa: E402

OUT = CPP / "tests" / "fixtures" / "snippet_panel"
CLASSES = ["boat", "barge", "buoy", "bôat", "Zodiac", "aircraft carrier"]
GROUP_IDS = ["", "", "", "Aurora", "aurora", "Zeta", "ébène", "Éclair", "G-1",
             "Straße"]
IMAGES = ["pass_1", "pass_2", "Pass 3", "überflug"]


def make_labels(rng, next_id, objects):
    """One project's labels, image by image, as the main window feeds
    them; ``objects`` are the object ids met so far, some kept."""
    entries = []
    for image in IMAGES:
        for _ in range(rng.randint(0, 5)):
            if objects and rng.random() < 0.5:
                object_id = rng.choice(objects)
            else:
                object_id = "%032x" % rng.getrandbits(128)
                objects.append(object_id)
            entries.append({
                "label_id": next_id[0], "image_path": f"C:/imagery/{image}.tif",
                "image_name": image, "pixel_x": float(rng.randint(0, 999)),
                "pixel_y": float(rng.randint(0, 999)),
                "class_name": rng.choice(CLASSES), "object_id": object_id,
                "group_id": rng.choice(GROUP_IDS), "linked": False,
            })
            next_id[0] += 1
    return linked(entries)


def linked(entries):
    counts = {}
    for entry in entries:
        counts[entry["object_id"]] = counts.get(entry["object_id"], 0) + 1
    for entry in entries:
        entry["linked"] = counts[entry["object_id"]] > 1
    return entries


def state(panel):
    filters = panel.filter_combo
    groups = panel.group_combo
    rows = [panel.list.item(r) for r in range(panel.list.count())]
    return {
        "filters": [filters.itemText(i) for i in range(filters.count())],
        "filter": filters.currentIndex(),
        "groups_shown": not groups.isHidden(),
        "groups": [[groups.itemText(i), groups.itemData(i)]
                   for i in range(groups.count())],
        "group": groups.currentIndex(),
        "size": panel.size_spin.value(),
        "tiles": [item.data(panel._ID_ROLE) for item in rows],
        "captions": [item.text() for item in rows],
        "tooltips": [item.toolTip() for item in rows],
    }


def compact(entry):
    return {key: value for key, value in entry.items()
            if value not in ("", False) or key in ("pixel_x", "pixel_y")}


def session(seed):
    rng = random.Random(seed)
    panel = SnippetPanel()
    # No picture is read: a caption marked unreadable would be the reader's.
    panel._loader.request_many = lambda *args, **kwargs: None
    panel._loader.request = lambda *args, **kwargs: None
    next_id = [1]
    objects = []
    entries = []
    steps = []

    def record(step):
        step["state"] = state(panel)
        steps.append(step)

    for _ in range(50):
        roll = rng.random()
        if roll < 0.15 or not entries:
            if entries and rng.random() < 0.5:
                # The same project, edited: classes, names and links changed,
                # some labels gone.
                entries = [dict(e) for e in entries if rng.random() < 0.85]
                for entry in entries:
                    if rng.random() < 0.2:
                        entry["class_name"] = rng.choice(CLASSES)
                    if rng.random() < 0.2:
                        entry["group_id"] = rng.choice(GROUP_IDS)
                    if rng.random() < 0.1 and objects:
                        entry["object_id"] = rng.choice(objects)
                entries = linked(entries)
            else:
                entries = make_labels(rng, next_id, objects)
            panel.set_labels([dict(e) for e in entries])
            record({"op": "labels", "entries": [compact(e) for e in entries]})
        elif roll < 0.30:
            # A label placed on the map: on its own, the last of its image,
            # handed on as the main window does when the panel holds them all.
            image = rng.choice(IMAGES)
            index = 0
            for i, entry in enumerate(entries):
                if IMAGES.index(entry["image_name"]) <= IMAGES.index(image):
                    index = i + 1
            object_id = "%032x" % rng.getrandbits(128)
            entry = {
                "label_id": next_id[0], "image_path": f"C:/imagery/{image}.tif",
                "image_name": image, "pixel_x": 1.0, "pixel_y": 2.0,
                "class_name": rng.choice(CLASSES), "object_id": object_id,
                "group_id": "", "linked": False,
            }
            next_id[0] += 1
            entries.insert(index, entry)
            panel.insert_label(index, dict(entry))
            record({"op": "labels", "entries": [compact(e) for e in entries]})
        elif roll < 0.42:
            # A label removed on the map: on its own, the panel lets go of
            # its tile; a linked one, and every label is fed again.
            entry = rng.choice(entries)
            entries = [e for e in entries if e is not entry]
            if not panel.remove_label(entry["label_id"]):
                entries = linked(entries)
                panel.set_labels([dict(e) for e in entries])
            record({"op": "labels", "entries": [compact(e) for e in entries]})
        elif roll < 0.65:
            index = rng.randrange(panel.filter_combo.count())
            panel.filter_combo.setCurrentIndex(index)
            record({"op": "filter", "index": index})
        elif roll < 0.85:
            index = rng.randrange(panel.group_combo.count())
            panel.group_combo.setCurrentIndex(index)
            record({"op": "group", "index": index})
        else:
            size = rng.choice([16, 32, 64, 100, 128, 256, 300, 512, 600])
            panel.size_spin.setValue(size)
            record({"op": "size", "size": size})
    panel.shutdown()
    panel.deleteLater()
    _app.processEvents()
    return {"seed": seed, "steps": steps}


def main():
    sessions = [session(seed) for seed in range(30)]
    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / "sessions.json"
    path.write_text(json.dumps({"sessions": sessions}, ensure_ascii=False,
                               separators=(",", ":")), encoding="utf-8")
    steps = sum(len(s["steps"]) for s in sessions)
    print(f"wrote {path} ({len(sessions)} sessions, {steps} steps, "
          f"{path.stat().st_size // 1024} KB)")


if __name__ == "__main__":
    main()
