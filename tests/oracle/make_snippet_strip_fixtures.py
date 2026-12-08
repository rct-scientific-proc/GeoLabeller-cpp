"""Expected behaviour of the Snippet Editor's strip, from the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_snippet_strip_fixtures.py

It writes tests/fixtures/snippet_strip/sessions.json. The file is
committed, so a C++ test run needs no Python.

Each session drives the Python app's own SnippetStrip
(app/snippet_editor/strip.py) - its widgets offscreen - through random
steps, as the Snippet Editor window does: labels given (and given again,
some changed, as a re-seat after an undo gives them), the project's
classes, the sections' worklists, One per object, the image the map
shows, a choice in the Class or Show dropdown, a click on a row, select,
Space and Ctrl+Space, an entry edited in place and refreshed, the Grid
taking the snippet out of hand, show_object, and a refill.

After every step it records what the strip shows: the Class dropdown's
items and choice, the Show filter's texts and choice, the rows (label
ids) and their captions, the snippet in hand, the line under the list,
what the strip told its host (entry_picked, rebuilt), and which entries
a value given to the one in hand would go to (stands_for),
and every entry's row key (what the Grid holds its page by). A list the
same as at the step before is null. Entries are written without their
empty fields.
"""
import copy
import json
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from PyQt5.QtWidgets import QApplication                    # noqa: E402

_app = QApplication.instance() or QApplication(sys.argv[:1])

from app.snippet_editor.strip import SnippetStrip             # noqa: E402
from app.snippet_editor.orientation_section import ORIENTATION_WORKLIST  # noqa: E402
from app.snippet_editor.mask_section import MASK_WORKLIST     # noqa: E402
from app.snippet_editor.size_section import SIZE_WORKLIST     # noqa: E402
from app.snippet_editor.confidence_section import CONFIDENCE_WORKLIST  # noqa: E402
from app.snippet_editor.review_section import REVIEW_WORKLIST  # noqa: E402

OUT = CPP / "tests" / "fixtures" / "snippet_strip"

# No thumbnails: the strip's rows are what is compared, and the files of
# these labels are not there to read.
SnippetStrip.request_visible_thumbnails = lambda self: None

# In the window's section order.
WORKLISTS = [("orientation", ORIENTATION_WORKLIST), ("masks", MASK_WORKLIST),
             ("size", SIZE_WORKLIST), ("confidence", CONFIDENCE_WORKLIST),
             ("review", REVIEW_WORKLIST)]

CLASSES = ["boat", "Boat", "ship", "zebra", "\u00d6gat", "plane"]
IMAGES = ["survey_01", "survey_02", "Alpha", "b\u00e9ta", "survey_10"]
GROUPS = ["", "", "coast/north", "harbour"]
REVIEWS = ["", "", "accepted", "rejected", "recheck"]


def random_entry(rng, label_id, objects):
    image = rng.choice(IMAGES)
    roll = rng.random()
    if roll < 0.1:
        object_id = ""
    elif roll < 0.55 and objects:
        object_id = rng.choice(objects)
    else:
        object_id = "%010x" % rng.getrandbits(40)
        objects.append(object_id)
    return {
        "label_id": label_id,
        "image_path": f"C:/imagery/{image}.tif",
        "image_name": image,
        "group": rng.choice(GROUPS),
        "pixel_x": float(rng.randint(0, 500)),
        "pixel_y": float(rng.randint(0, 500)),
        "class_name": rng.choice(CLASSES),
        "linked": False,
        "object_id": object_id,
        "group_id": rng.choice(["", "", "", "convoy A"]),
        "description": "",
        "lon": None,
        "lat": None,
        "orientation_px_rad": rng.choice([None, None, 0.5, -1.25]),
        "orientation_deg": None,
        "orientation_derived": False,
        "confidence": rng.choice([0, 0, 1, 3, 5]),
        "review": rng.choice(REVIEWS),
        "length_m": rng.choice([None, None, 12.25, 3.0]),
        "width_m": rng.choice([None, None, 4.05, 1.0]),
        "masks": [{"name": "hull"}] * rng.choice([0, 0, 1, 2]),
        "image_size": None,
    }


def compact(entries):
    """The entries as the fixture holds them: a field left out is empty
    (an empty text, None, False, 0 or no masks), and the image's path is
    C:/imagery/<image_name>.tif."""
    return [{key: value for key, value in entry.items()
             if key == "label_id" or (key != "image_path" and value not in
                                      ("", None, False, 0, []))}
            for entry in entries]


def fresh_labels(rng):
    objects = []
    count = rng.choice([0, 1, 3, 8, 15, 25, 30])
    ids = rng.sample(range(1, 200), count)
    return [random_entry(rng, label_id, objects) for label_id in ids]


def changed_labels(rng, entries):
    """The same project after an edit elsewhere: some labels gone, some
    new, some given another class or linked or unlinked."""
    entries = copy.deepcopy(entries)
    objects = sorted({e["object_id"] for e in entries if e["object_id"]})
    out = []
    for entry in entries:
        roll = rng.random()
        if roll < 0.12:
            continue                                  # removed
        if roll < 0.24:
            entry["class_name"] = rng.choice(CLASSES)
        elif roll < 0.32 and objects:
            entry["object_id"] = rng.choice(objects)  # linked
        elif roll < 0.38:
            entry["object_id"] = "%010x" % rng.getrandbits(40)
        out.append(entry)
    used = {e["label_id"] for e in out}
    for _ in range(rng.choice([0, 0, 1, 3])):
        label_id = rng.choice([i for i in range(1, 200) if i not in used])
        used.add(label_id)
        out.append(random_entry(rng, label_id, objects))
    rng.shuffle(out)
    return out


def edit(rng, entry):
    """A section's value given to an entry in place."""
    field = rng.choice(["review", "confidence", "masks", "orientation",
                        "size", "class_name"])
    if field == "review":
        entry["review"] = rng.choice(REVIEWS)
    elif field == "confidence":
        entry["confidence"] = rng.choice([0, 2, 4])
    elif field == "masks":
        entry["masks"] = [{"name": "hull"}] * rng.choice([0, 1, 3])
    elif field == "orientation":
        entry["orientation_px_rad"] = rng.choice([None, 1.0])
    elif field == "size":
        entry["length_m"] = rng.choice([None, 7.75])
        entry["width_m"] = rng.choice([None, 2.0])
    else:
        entry["class_name"] = rng.choice(CLASSES)
    return compact([entry])[0]


SAME_AS_BEFORE = ("class_items", "filter_texts", "rows", "captions",
                  "row_keys")


def state(strip, events):
    combo = strip.class_combo
    items = []
    for i in range(combo.count()):
        data = combo.itemData(i)
        items.append([combo.itemText(i), data])
    filters = [strip.filter_combo.itemText(i)
               for i in range(strip.filter_combo.count())]
    rows = [strip.list_widget.item(r).data(SnippetStrip.ID_ROLE)
            for r in range(strip.list_widget.count())]
    captions = [strip.list_widget.item(r).text()
                for r in range(strip.list_widget.count())]
    current = strip.current_entry()
    stands = ([e["label_id"] for e in strip.stands_for(current)]
              if current is not None else [])
    key = strip.row_key()

    def spelled(value):
        # As the C++ spells a row's key: "l<label id>" or "o<object id>".
        if isinstance(value, tuple):
            return f"l{value[1]}"
        if isinstance(value, int):
            return f"l{value}"
        return f"o{value}"

    out = {
        "row_keys": [spelled(key(e)) for e in strip.entries],
        "class_items": items,
        "class_index": combo.currentIndex(),
        "filter_texts": filters,
        "filter_mode": strip.filter_combo.currentIndex(),
        "rows": rows,
        "captions": captions,
        "current": strip._current_id,
        "current_row": strip.list_widget.currentRow(),
        "message": strip.message(),
        "events": list(events),
        "stands_for": stands,
        "shown_class": strip.shown_class(),
        "shown_object": strip.shown_object(),
    }
    events.clear()
    return out


def session(seed):
    rng = random.Random(seed)
    strip = SnippetStrip(None)
    events = []
    strip.entry_picked.connect(
        lambda entry: events.append(
            ["picked", None if entry is None else entry["label_id"]]))
    strip.rebuilt.connect(lambda anew: events.append(["rebuilt", bool(anew)]))
    steps = []

    last = {}

    def record(step):
        # A list the same as at the step before is written as null.
        now = state(strip, events)
        for key in SAME_AS_BEFORE:
            if last.get(key) == now[key]:
                now[key] = None
            else:
                last[key] = now[key]
        step["state"] = now
        steps.append(step)

    keys = [key for key, _w in WORKLISTS]
    chosen = rng.sample(keys, rng.randint(0, len(keys)))
    chosen = [key for key in keys if key in chosen]
    strip.set_worklists([w for key, w in WORKLISTS if key in chosen])
    record({"op": "worklists", "keys": chosen})
    entries = fresh_labels(rng)
    strip.set_known_classes(CLASSES[:4])
    record({"op": "known", "names": CLASSES[:4]})
    strip.set_labels(entries)
    record({"op": "labels", "entries": compact(entries)})

    for _ in range(40):
        roll = rng.random()
        if roll < 0.08:
            entries = (changed_labels(rng, strip.entries)
                       if rng.random() < 0.75 else fresh_labels(rng))
            image = rng.choice([None] + [f"C:/imagery/{n}.tif" for n in IMAGES])
            strip.set_shown_image(image)
            strip.set_labels(entries)
            record({"op": "labels", "shown_image": image,
                    "entries": compact(entries)})
        elif roll < 0.12:
            names = rng.sample(CLASSES, rng.randint(0, 4))
            strip.set_known_classes(names)
            record({"op": "known", "names": names})
        elif roll < 0.18:
            chosen = [key for key in keys if rng.random() < 0.5]
            strip.set_worklists([w for key, w in WORKLISTS if key in chosen])
            record({"op": "worklists", "keys": chosen})
        elif roll < 0.24:
            on = rng.random() < 0.6
            strip.set_one_per_object(on)
            record({"op": "one_per_object", "on": on})
        elif roll < 0.28:
            image = rng.choice([None] + [f"C:/imagery/{n}.tif" for n in IMAGES])
            strip.set_shown_image(image)
            record({"op": "shown_image", "image": image})
        elif roll < 0.38:
            combo = strip.class_combo
            choices = [i for i in range(combo.count())
                       if combo.itemData(i) is not None]
            if not choices:
                continue
            index = rng.choice(choices)
            combo.setCurrentIndex(index)
            record({"op": "class", "index": index})
        elif roll < 0.48:
            mode = rng.randrange(strip.filter_combo.count())
            strip.set_filter_mode(mode)
            record({"op": "filter", "mode": mode})
        elif roll < 0.58:
            count = strip.list_widget.count()
            if not count:
                continue
            row = rng.randrange(count)
            strip.list_widget.setCurrentRow(row)
            record({"op": "row", "row": row})
        elif roll < 0.66:
            if not strip.entries:
                continue
            label_id = rng.choice(strip.entries)["label_id"]
            result = strip.select(label_id)
            record({"op": "select", "label_id": label_id, "result": result})
        elif roll < 0.76:
            delta = rng.choice([1, 1, -1])
            strip.cycle(delta)
            record({"op": "cycle", "delta": delta})
        elif roll < 0.88:
            if not strip.entries:
                continue
            current = strip.current_entry()
            entry = (current if current is not None and rng.random() < 0.6
                     else rng.choice(strip.entries))
            change = edit(rng, entry)
            many = rng.random() < 0.25
            if many:
                strip.refresh_many([entry["label_id"]])
            elif entry is current and rng.random() < 0.5:
                strip.refresh()
            else:
                strip.refresh(entry["label_id"])
            record({"op": "edit", "label_id": entry["label_id"],
                    "entry": change, "many": many})
        elif roll < 0.92:
            in_hand = rng.random() < 0.5
            strip.current_in_hand = in_hand
            record({"op": "in_hand", "on": in_hand})
        elif roll < 0.96:
            objects = sorted({e["object_id"] for e in strip.entries
                              if e["object_id"]})
            object_id = rng.choice(objects + ["no-such-object"])
            result = strip.show_object(object_id)
            record({"op": "show_object", "object_id": object_id,
                    "result": result})
        else:
            strip._rebuild(chosen_anew=False)
            record({"op": "refill"})
    strip.loader.shutdown()
    strip.deleteLater()
    _app.processEvents()
    return {"seed": seed, "steps": steps}


def main():
    sessions = [session(seed) for seed in range(60)]
    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / "sessions.json"
    path.write_text(json.dumps({"sessions": sessions}, ensure_ascii=False,
                               separators=(",", ":")), encoding="utf-8")
    steps = sum(len(s["steps"]) for s in sessions)
    print(f"wrote {path} ({len(sessions)} sessions, {steps} steps, "
          f"{path.stat().st_size // 1024} KB)")


if __name__ == "__main__":
    main()
