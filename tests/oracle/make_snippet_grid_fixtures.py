"""Expected behaviour of the Snippet Editor's Grid view, from the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_snippet_grid_fixtures.py

It writes tests/fixtures/snippet_grid/sessions.json. The file is
committed, so a C++ test run needs no Python.

Each session drives the Python app's own OrientationEditor
(app/snippet_editor/orientation_section.py) - its widgets offscreen -
beside its SnippetStrip, through random steps: the strip's own (labels
given again, a choice in the Class or Show dropdown, One per object,
select), the Grid shown and hidden as the window's view buttons do, pages
turned, snippets picked (click, Ctrl+click, Shift+click, the page, none),
classes and a typed class, Change class, Orient and Review mode, the
Review and Orientation sections on and off, the Grid's keys, a click and
a right-click in Review mode, a double-click, the waiting reject stored,
the page accepted, and a review changed elsewhere. No timer runs: a
reject waits until something stores it.

After every step it records the page (its cells, number, text and
buttons), the pick and its line, whether Change class can be pressed,
each cell's caption and what it wears in Review mode, the mode, the
reject waiting, and what the Grid told its host. A list the same as at
the step before (cells, captions, reviews, the strip's rows) is null.
"""
import json
import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_snippet_strip_fixtures as base                      # noqa: E402

from PyQt5.QtCore import Qt                                      # noqa: E402

from app import snippets as _snippets                            # noqa: E402
from app.snippet_editor import orientation_section as _grid      # noqa: E402

OUT = base.CPP / "tests" / "fixtures" / "snippet_grid"

# No pictures: the files of these labels are not there to read.
_snippets.SnippetLoader.request = lambda self, *args, **kwargs: None


def state(grid, strip, events):
    cells = list(grid._cells)
    out = {
        "cells": cells,
        "page": grid._page,
        "page_text": grid.page_label.text(),
        "back": grid.prev_button.isEnabled(),
        "on": grid.next_button.isEnabled(),
        "selected": grid.selected(),
        "selected_text": grid.selected_label.text(),
        "can_change": grid.change_class_button.isEnabled(),
        "captions": [grid._captions[i].text() for i in cells],
        "reviews": [grid._cells[i].review() for i in cells],
        "mode": grid.mode(),
        "pending": (list(grid._pending_review)
                    if grid._pending_review is not None else None),
        "rows": [strip.list_widget.item(r).data(strip.ID_ROLE)
                 for r in range(strip.list_widget.count())],
        "current": strip._current_id,
        "events": list(events),
    }
    events.clear()
    return out


def session(seed, review_run=False, refill_run=False):
    # ``review_run``: a long list worked through in Review mode, page by
    # page - Accept the rest of the page going on to the next.
    # ``refill_run``: a long list filled again while a later page is shown
    # - the page kept by what it showed, or the first page for a class
    # chosen anew.
    rng = random.Random(seed)
    strip = base.SnippetStrip(None)
    grid = _grid.OrientationEditor(strip)
    events = []
    grid.review_marked.connect(
        lambda i, s: events.append(["review_marked", [i], s]))
    grid.reviews_marked.connect(
        lambda ids, s: events.append(["reviews_marked", list(ids), s]))
    grid.classes_requested.connect(
        lambda ids, name: events.append(["classes", list(ids), name]))
    grid.open_requested.connect(lambda i: events.append(["open", [i], ""]))
    steps = []

    last = {}

    def record(step):
        # A list the same as at the step before is written as null.
        now = state(grid, strip, events)
        for key in ("cells", "captions", "reviews", "rows"):
            if last.get(key) == now[key]:
                now[key] = None
            else:
                last[key] = now[key]
        step["state"] = now
        steps.append(step)

    keys = [key for key, _w in base.WORKLISTS]
    chosen = [key for key in keys if rng.random() < 0.5]
    strip.set_worklists([w for key, w in base.WORKLISTS if key in chosen])
    record({"op": "worklists", "keys": chosen})
    single = rng.random() < 0.3
    grid.set_active(not single)
    strip.current_in_hand = single
    record({"op": "view", "single": single})
    # Enough labels for pages: up to 150.
    objects = []
    count = rng.choice([90, 150] if review_run else [0, 5, 61, 90, 150])
    if refill_run:
        count = 300
    ids = rng.sample(range(1, 400 if count < 300 else 800), count)
    entries = [base.random_entry(rng, i, objects) for i in ids]
    # Written as given: a reject stored by the refill changes the dicts.
    given = base.compact(entries)
    strip.set_labels(entries)
    record({"op": "labels", "entries": given})
    if review_run:
        if single:
            grid.set_active(True)
            strip.current_in_hand = False
            record({"op": "view", "single": False})
        grid.set_mode("review")
        record({"op": "mode", "mode": "review"})
        grid.set_review_shown(True)
        record({"op": "review_shown", "on": True})
    if refill_run:
        if single:
            grid.set_active(True)
            strip.current_in_hand = False
            record({"op": "view", "single": False})
        refills(rng, grid, strip, record)
        return finish(seed, steps, grid, strip)

    for _ in range(45):
        if review_run and rng.random() < 0.3:
            grid.accept_page()
            record({"op": "accept_page"})
            continue
        if (review_run and grid._pending_review is not None
                and rng.random() < 0.3):
            # The Single view's keys on the snippet a click is still
            # waiting on: its cell keeps the click.
            label_id = grid._pending_review[0]
            entry = next(e for e in strip.entries
                         if e["label_id"] == label_id)
            entry["review"] = rng.choice(base.REVIEWS)
            grid.refresh_review(label_id)
            record({"op": "refresh_review", "label_id": label_id,
                    "review": entry["review"]})
            continue
        roll = rng.random()
        cells = list(grid._cells)
        if roll < 0.05:
            entries = base.changed_labels(rng, strip.entries)
            given = base.compact(entries)
            strip.set_labels(entries)
            record({"op": "labels", "entries": given})
        elif roll < 0.09:
            combo = strip.class_combo
            choices = [i for i in range(combo.count())
                       if combo.itemData(i) is not None]
            index = rng.choice(choices)
            combo.setCurrentIndex(index)
            record({"op": "class", "index": index})
        elif roll < 0.12:
            mode = rng.randrange(strip.filter_combo.count())
            strip.set_filter_mode(mode)
            record({"op": "filter", "mode": mode})
        elif roll < 0.15:
            on = rng.random() < 0.6
            strip.set_one_per_object(on)
            record({"op": "one_per_object", "on": on})
        elif roll < 0.18:
            if not strip.entries:
                continue
            label_id = rng.choice(strip.entries)["label_id"]
            result = strip.select(label_id)
            record({"op": "select", "label_id": label_id, "result": result})
        elif roll < 0.22:
            single = rng.random() < 0.35
            grid.set_active(not single)
            strip.current_in_hand = single
            record({"op": "view", "single": single})
        elif roll < 0.30:
            delta = rng.choice([1, 1, -1, 3])
            grid._step_page(delta)
            record({"op": "page", "delta": delta})
        elif roll < 0.44:
            if not cells:
                continue
            label_id = (rng.choice(cells) if rng.random() < 0.95
                        else 9999)
            mods = rng.choice([0, 0, int(Qt.ControlModifier),
                               int(Qt.ShiftModifier),
                               int(Qt.ControlModifier | Qt.ShiftModifier)])
            grid._on_select_clicked(label_id, mods)
            record({"op": "pick", "label_id": label_id,
                    "ctrl": bool(mods & int(Qt.ControlModifier)),
                    "shift": bool(mods & int(Qt.ShiftModifier))})
        elif roll < 0.47:
            grid.select_all()
            record({"op": "select_all"})
        elif roll < 0.49:
            result = grid.select_none()
            record({"op": "select_none", "result": result})
        elif roll < 0.51:
            names = rng.sample(base.CLASSES, rng.randint(0, 4))
            grid.set_classes(names)
            record({"op": "classes", "names": names})
        elif roll < 0.55:
            text = rng.choice(["boat", " ship ", "", "  ", "new kind",
                               "Ögat"])
            grid.pick_class_combo.setEditText(text)
            record({"op": "class_text", "text": text})
        elif roll < 0.60:
            grid.apply_class()
            record({"op": "apply_class"})
        elif roll < 0.65:
            mode = rng.choice(["orient", "review", "review", ""])
            grid.set_mode(mode)
            record({"op": "mode", "mode": mode})
        elif roll < 0.67:
            shown = rng.random() < 0.7
            grid.set_review_shown(shown)
            record({"op": "review_shown", "on": shown})
        elif roll < 0.69:
            shown = rng.random() < 0.7
            grid.set_orientation_shown(shown)
            record({"op": "orientation_shown", "on": shown})
        elif roll < 0.73:
            key = rng.choice(["A", "A", "Escape", "B"])
            qt_key = {"A": Qt.Key_A, "Escape": Qt.Key_Escape,
                      "B": Qt.Key_B}[key]
            result = grid.key_pressed(qt_key)
            record({"op": "key", "key": key, "result": result})
        elif roll < 0.83:
            if not cells:
                continue
            label_id = rng.choice(cells)
            asked = rng.choice(["rejected", "rejected", "recheck"])
            grid._on_review_clicked(label_id, asked)
            record({"op": "review_click", "label_id": label_id,
                    "asked": asked})
        elif roll < 0.87:
            if not cells:
                continue
            label_id = rng.choice(cells)
            grid._on_open_requested(label_id)
            record({"op": "open", "label_id": label_id})
        elif roll < 0.91:
            grid.flush_review()
            record({"op": "flush"})
        elif roll < 0.95:
            grid.accept_page()
            record({"op": "accept_page"})
        else:
            if not strip.entries:
                continue
            entry = rng.choice(strip.entries)
            entry["review"] = rng.choice(base.REVIEWS)
            grid.refresh_review(entry["label_id"])
            record({"op": "refresh_review", "label_id": entry["label_id"],
                    "review": entry["review"]})
    return finish(seed, steps, grid, strip)


def finish(seed, steps, grid, strip):
    grid.deleteLater()
    strip.deleteLater()
    base._app.processEvents()
    return {"seed": seed, "steps": steps}


def refills(rng, grid, strip, record):
    """The refills that keep a page: a class chosen anew (the first
    page), the page's snippets gone (the first after them), the page's
    snippets gone but their objects still listed under other views (one
    per object: found under the object's row)."""
    combo = strip.class_combo

    def choose(kind):
        options = [i for i in range(combo.count())
                   if str(combo.itemData(i) or "").startswith(kind + ":")
                   and i != combo.currentIndex()]
        if not options:
            return
        index = rng.choice(options)
        combo.setCurrentIndex(index)
        record({"op": "class", "index": index})

    def turn(delta):
        grid._step_page(delta)
        record({"op": "page", "delta": delta})

    def without(ids):
        entries = [dict(e) for e in strip.entries if e["label_id"] not in ids]
        given = base.compact(entries)
        strip.set_labels(entries)
        record({"op": "labels", "entries": given})

    for _ in range(10):
        if len(strip.entries) < 160:
            objects = []
            ids = rng.sample(range(1, 800), 300)
            entries = [base.random_entry(rng, i, objects) for i in ids]
            given = base.compact(entries)
            strip.set_labels(entries)
            record({"op": "labels", "entries": given})
        what = rng.choice(["anew", "gone", "objects"])
        if what == "anew":
            choose("class")
            turn(3)
            choose("all")
        elif what == "gone":
            on = rng.random() < 0.5
            strip.set_one_per_object(on)
            record({"op": "one_per_object", "on": on})
            turn(rng.choice([1, 3]))
            without(set(grid._cells))
        else:
            strip.set_one_per_object(True)
            record({"op": "one_per_object", "on": True})
            turn(1)
            without(set(grid._cells))


def main():
    sessions = [session(seed) for seed in range(40)]
    sessions += [session(seed, review_run=True) for seed in range(40, 46)]
    sessions += [session(seed, refill_run=True) for seed in range(46, 52)]
    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / "sessions.json"
    path.write_text(json.dumps({"sessions": sessions}, ensure_ascii=False,
                               separators=(",", ":")), encoding="utf-8")
    steps = sum(len(s["steps"]) for s in sessions)
    print(f"wrote {path} ({len(sessions)} sessions, {steps} steps, "
          f"{path.stat().st_size // 1024} KB)")


if __name__ == "__main__":
    main()
