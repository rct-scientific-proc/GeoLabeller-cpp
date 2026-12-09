"""Expected results for the C++ Model Review import as one undo step
(Session::import_model_review, view/session.h), written by the Python app:
MainWindow._import_model_review run for real on a stand-in window, with
the Import Options policy and distance set, and the duplicate window
answered (or not).

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_review_import_step_fixtures.py

It writes tests/fixtures/review_import/step.json. The file is committed,
so a C++ test run needs no Python; run this again only when
app/main_window.py's _import_model_review, app/duplicates.py or
app/model_review/importer.py change.

It starts every case from the committed tests/fixtures/review_import/
survey.geolabel (made by make_review_import_fixtures.py) and does not
write that file. Each case holds the chips (every field), the policy,
the distance, the answers given to the duplicate window (a keep per pair,
in turn) or false, the stamp ("Tester" at a fixed time, or none), what
the step recorded, the pairs asked, apply_verdicts' result, the labels
removed as duplicates and the clause, the notes as the import leaves them
("noted": a chip whose new label went as a duplicate names the label kept,
3.0.0), the status bar's message, and the project after as its file holds
it.
"""
import json
import os
import random
import sys
import tempfile
from contextlib import contextmanager
from pathlib import Path
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
# Nothing of the user's own is read or written.
os.environ["APPDATA"] = tempfile.mkdtemp()

sys.path.insert(0, str(Path(__file__).resolve().parent))
# Its fixed stamp, label identifiers and helpers; its main is guarded.
import make_review_import_fixtures as R                     # noqa: E402

from PyQt5.QtWidgets import QApplication                    # noqa: E402

from app import duplicates                                  # noqa: E402
from app import labels as L                                 # noqa: E402
from app import main_window as mw                           # noqa: E402
from app.model_review import importer, labelled             # noqa: E402

TMP = Path(tempfile.mkdtemp())
SOURCE = "round3.json"
rng = random.Random(20261209)


def survey():
    """The committed survey, as its file gives it."""
    return L.LabelProject.load(R.OUT / "survey.geolabel")


def chips_for(project):
    labels = [(path, lab) for path, image in project.images.items()
              for lab in image.labels]
    chips = []
    for key in range(rng.randint(1, 30)):
        path, lab = rng.choice(labels)
        spread = rng.choice([2.0, 8.0, 15.0, 40.0])
        x = lab.pixel_x + rng.uniform(-spread, spread)
        y = lab.pixel_y + rng.uniform(-spread, spread)
        if rng.random() < 0.15:     # somewhere with no label about
            x, y = rng.uniform(0, 590), rng.uniform(0, 390)
        chip = R.plain_chip(key, rng.choice([path] * 6 + [R.GONE]), x, y,
                            rng.choice(["vessel", "buoy"]))
        chip.verdict = rng.choice([None, "vessel", "vessel", "buoy", "rock",
                                   "ignore", "kelp"])
        chip.description = rng.choice(["", "", "wake", "Wake", "no wake"])
        roll = rng.random()
        if roll < 0.3:
            chip.earlier = R.earlier(chip, rng.choice(
                ["vessel", "buoy", "ignore"]), rng.choice(
                [None, lab.id, lab.id, rng.choice(labels)[1].id, 5000]))
            chip.label_gone = rng.random() < 0.1
            if rng.random() < 0.4:  # re-centred since
                chip.pixel_x += rng.choice([0.0, 2.5, -6.0])
        elif roll < 0.6:
            chip.near = labelled.near_labels(project, chip.image_path,
                                             chip.pixel_x, chip.pixel_y,
                                             20.0)
            chip.as_new = rng.random() < 0.3
        chips.append(chip)
    return chips


def run_case(index):
    project = survey()
    chips = chips_for(project)
    policy = rng.choice([duplicates.KEEP_OLD, duplicates.KEEP_NEW,
                         duplicates.KEEP_BOTH, duplicates.ASK,
                         duplicates.ASK])
    distance = rng.choice([0.0, 4.0, 10.0, 25.0])
    answers = None
    if policy == duplicates.ASK:
        answers = rng.choice([False, [
            rng.choice([duplicates.KEEP_OLD, duplicates.KEEP_NEW,
                        duplicates.KEEP_BOTH])
            for _ in range(rng.randint(1, 3))]])
    stamp = rng.choice([R.STAMP, R.STAMP, None])
    R._stamp[0] = stamp
    duplicates.set_policy(policy)
    duplicates.set_distance_px(distance)
    before = [R.chip_out(c) for c in chips]

    seen = {"asked": None, "removed": None, "clause": None}
    window = mock.MagicMock()
    window.project = project
    window._model_review = None

    @contextmanager
    def recorded(name, labels=(), images=(), lists=(), all_labels=False,
                 coalesce=False):
        assert not images and not all_labels and not coalesce
        seen["recorded"] = {"name": name, "labels": sorted(labels),
                            "lists": list(lists)}
        yield

    def review(overlaps, old_name, new_name):
        seen["asked"] = [old_name, new_name,
                         [[o.image_path, o.old.id, o.new.id]
                          for o in overlaps]]
        if answers is False:
            return False
        for i, overlap in enumerate(overlaps):
            overlap.keep = answers[i % len(answers)]
        return True

    def settle(*args, **kwargs):
        removed_old, removed_new, clause = mw.MainWindow._settle_duplicates(
            window, *args, **kwargs)
        seen["removed"] = [list(removed_old), list(removed_new)]
        seen["clause"] = clause
        return removed_old, removed_new, clause

    def apply(project_, chips_, source_):
        result = importer.apply_verdicts(project_, chips_, source_)
        seen["result"] = R.result_out(result)
        seen["made"] = result
        return result

    window._recorded = recorded
    window._review_duplicates = review
    window._settle_duplicates = settle
    with mock.patch.object(mw, "apply_verdicts", apply):
        mw.MainWindow._import_model_review(window, chips, SOURCE)
    saved = TMP / f"step{index}.geolabel"
    project.save(saved)
    return {
        "chips": before, "policy": policy, "distance": distance,
        "answers": answers, "stamp": stamp,
        "recorded": seen["recorded"], "asked": seen["asked"],
        "result": seen["result"], "removed": seen["removed"],
        "clause": seen["clause"],
        "noted": R.result_out(seen["made"])["outcomes"],
        "message": window.statusBar.showMessage.call_args[0][0],
        "after": json.loads(saved.read_text(encoding="utf-8"))}


def main():
    app = QApplication.instance() or QApplication([])  # noqa: F841
    cases = [run_case(i) for i in range(28)]
    # Every way through the step is taken at least once.
    asked = [c for c in cases if c["asked"]]
    assert any(c["answers"] is False for c in asked)
    assert any(c["answers"] for c in asked)
    assert any(c["removed"] and c["removed"][0] for c in cases)
    assert any(c["removed"] and c["removed"][1] for c in cases)
    assert any(c["result"]["as_new_ids"] for c in cases)
    assert any(c["result"]["changed_ids"] for c in cases)
    assert any(c["result"]["removed_ids"] for c in cases)
    # A note renamed to the label kept, by a standing answer and by the
    # window's (3.0.0).
    renamed = [c for c in cases if c["noted"] != c["result"]["outcomes"]]
    assert any(c["policy"] == duplicates.KEEP_OLD for c in renamed)
    assert any(c["answers"] for c in renamed)
    out = R.OUT / "step.json"
    out.write_text(json.dumps({"source": SOURCE, "project": "survey.geolabel",
                               "cases": cases}, separators=(",", ":")),
                   encoding="utf-8")
    print(f"{len(cases)} cases, {len(asked)} asked, "
          f"{out.stat().st_size // 1024} KB -> {out}")


if __name__ == "__main__":
    main()
