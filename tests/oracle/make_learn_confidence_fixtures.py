"""Expected results for the C++ confidence rules (core/confidence_rules.h)
and the Suggest Confidence Ratings report (learn/confidence_trainer.h),
written by the Python app's app/confidence_review/ratings.py and
window.py.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_learn_confidence_fixtures.py

It writes tests/fixtures/learn_confidence/. The files are committed, so a
C++ test run needs no Python; run this again only when those modules
change.

What it writes:
  rules.json    over saved projects, with corrections: examples(),
                unrated(), plans() (every field and reason()),
                readiness(), prepare() (the views waiting, n_examples, or
                the refusal); still_open() for views as made and changed
  *.geolabel    the projects rules.json names
  pieces.json   capped(), Suggestion.describe(), ClassResult.within_one(),
                Outcome.summary(), valid_rating(), and the window's report
                table (SuggestWindow._show_report) cell by cell with each
                cell's alignment
"""
import json
import math
import os
import random
import sys
import tempfile
from collections import Counter
from pathlib import Path
from types import SimpleNamespace

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app, beside this repository (or beside the checkout a
# worktree under .worktrees/ belongs to).
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import app  # noqa: E402,F401 - the C++ runtime before PyQt5
from PyQt5.QtCore import Qt                                 # noqa: E402
from PyQt5.QtWidgets import QApplication, QTableWidget      # noqa: E402

_qt = QApplication.instance() or QApplication(sys.argv)

from app import labels as L                                 # noqa: E402
from app.confidence_review import ratings                   # noqa: E402
from app.confidence_review.window import SuggestWindow      # noqa: E402

OUT = CPP / "tests" / "fixtures" / "learn_confidence"
OUT.mkdir(parents=True, exist_ok=True)

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid


def num(value):
    value = float(value)
    if math.isnan(value):
        return "nan"
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    return value


def write(name, data):
    (OUT / name).write_text(json.dumps(data, indent=1) + "\n",
                            encoding="utf-8")


def saved(project, name):
    """The project as its file gives it back (positions are kept as
    fractions of the image)."""
    path = OUT / f"{name}.geolabel"
    project.save(path)
    return L.LabelProject.load(path)


A, B, C = "D:/survey/a.tif", "D:/survey/b.tif", "D:/survey/c.tif"


def view_out(view):
    return [view.label_id, view.image_path, num(view.pixel_x),
            num(view.pixel_y), view.class_name]


def plan_out(plan):
    return {"class": plan.class_name,
            "counts": [[r, n] for r, n in sorted(plan.counts.items())],
            "unrated": plan.unrated, "rated": plan.rated,
            "learnable": plan.learnable,
            "left_out": [[r, n] for r, n in plan.left_out.items()],
            "reason": plan.reason()}


def rules_case(name, project_name, project, corrections):
    rated = ratings.examples(project, corrections)
    waiting = ratings.unrated(project, corrections)
    plans = ratings.plans(rated, waiting)
    case = {"name": name, "project": f"{project_name}.geolabel",
            "corrections": [[k, v] for k, v in corrections.items()],
            "examples": [[cls, [view_out(v) + [r] for v, r in items]]
                         for cls, items in rated.items()],
            "unrated": [[cls, [view_out(v) for v in items]]
                        for cls, items in waiting.items()],
            "plans": [plan_out(p) for p in plans.values()],
            "readiness": ratings.readiness(plans)}
    try:
        prepared = ratings.prepare(project, corrections)
    except ValueError as exc:
        case["prepared"] = {"refused": str(exc)}
    else:
        case["prepared"] = {"views": list(prepared.views()),
                            "n_examples": prepared.n_examples()}
    return case


def project_of(classes):
    project = L.LabelProject()
    project.classes = list(classes)
    for path in (A, B, C):
        project.add_image(path, Path(path).stem, "survey", 512, 512)
    return project


def add(project, cls, x, y, path, confidence=0, review="", suggested=False,
        other=False):
    label = project.add_label(cls, float(x), float(y), 0.0, 0.0,
                              Path(path).stem, "survey", path)
    label.confidence = confidence
    label.review = review
    if suggested:
        label.attribution[ratings.SUGGESTED_KEY] = {
            "by": "model", "at": "2026-11-24T10:00:00"}
    if other:
        label.attribution["confidence"] = {"by": "ruth",
                                           "at": "2026-11-24T09:00:00"}
    return label


def rules_cases():
    cases = []
    still = []

    # The suggestions tests' own layout (confidence_fixture.LABELS): vessel
    # 20 rated 5, 15 rated 2, 3 rated 3 and 16 unrated; buoy 6 rated 4 and
    # 4 unrated.
    layout = ([("vessel", 5)] * 20 + [("vessel", 2)] * 15
              + [("vessel", 3)] * 3 + [("vessel", 0)] * 16
              + [("buoy", 4)] * 6 + [("buoy", 0)] * 4)
    project = project_of(["vessel", "buoy"])
    for i, (cls, rating) in enumerate(layout):
        add(project, cls, 16 + (i % 10) * 48, 16 + (i // 10) * 48, A,
            confidence=rating)
    project = saved(project, "conf_layout")
    cases.append(rules_case("layout", "conf_layout", project, {}))
    vessel_unrated = [v.label_id for v in ratings.unrated(project)["vessel"]]
    cases.append(rules_case("layout corrected", "conf_layout", project,
                            {vessel_unrated[0]: 3, vessel_unrated[1]: 3,
                             vessel_unrated[2]: 4}))

    # Every kind of label, at random: rated, unrated, rejected, accepted
    # from a suggestion, other attribution; places on halves.
    rng = random.Random(20261208)
    project = project_of(["vessel", "rock", "shadow", "buoy", "wake"])
    for cls, n, rated_share in (("rock", 70, 0.8), ("shadow", 44, 0.9),
                                ("vessel", 25, 0.5), ("buoy", 40, 0.95),
                                ("wake", 9, 0.4)):
        for _ in range(n):
            path = rng.choice((A, B, C))
            x = rng.choice((rng.randint(0, 400) + 0.5,
                            round(rng.uniform(0, 511), 3)))
            y = rng.choice((rng.randint(0, 400) + 0.5,
                            round(rng.uniform(0, 511), 3)))
            rating = 0
            if rng.random() < rated_share:
                # buoy: mostly one rating, so it cannot be learned.
                rating = (rng.choice((4, 4, 4, 4, 4, 4, 4, 4, 2))
                          if cls == "buoy"
                          else rng.choice((1, 2, 2, 3, 4, 5, 5)))
            add(project, cls, x, y, path, confidence=rating,
                review=rng.choice(("", "", "", "accepted", "recheck",
                                   L.REVIEW_REJECTED)),
                suggested=rating != 0 and rng.random() < 0.15,
                other=rng.random() < 0.3)
    project = saved(project, "conf_random")
    labels = [label for image in project.images.values()
              for label in image.labels]
    cases.append(rules_case("random", "conf_random", project, {}))
    for seed in (1, 2, 3):
        pick = random.Random(seed)
        chosen = pick.sample(labels, 25)
        corrections = {label.id: pick.randint(1, 5) for label in chosen}
        cases.append(rules_case(f"random corrected {seed}", "conf_random",
                                project, corrections))
    # Corrections that make a class learnable, and one on every rejected.
    rejected = {label.id: 5 for label in labels
                if label.review == L.REVIEW_REJECTED}
    cases.append(rules_case("rejected corrected", "conf_random", project,
                            rejected))
    buoys = [label for label in labels if label.class_name == "buoy"
             and label.review != L.REVIEW_REJECTED]
    cases.append(rules_case("buoy made learnable", "conf_random", project,
                            {label.id: 1 + i % 2
                             for i, label in enumerate(buoys)}))

    # Nothing learnable: each reason.
    project = project_of(["vessel", "rock"])
    for i in range(29):
        add(project, "vessel", 10 + i * 10, 20, A, confidence=1 + i % 5)
    for i in range(31):
        add(project, "rock", 10 + i * 10, 60, B, confidence=4)
    add(project, "rock", 33.5, 99.5, B, confidence=2)
    add(project, "shadow", 40, 40, C, confidence=0)
    project = saved(project, "conf_none")
    cases.append(rules_case("nothing learnable", "conf_none", project, {}))
    project = project_of(["vessel"])
    add(project, "vessel", 1, 1, A, confidence=5)
    project = saved(project, "conf_one")
    cases.append(rules_case("one rated label", "conf_one", project, {}))
    project = project_of(["vessel"])
    project = saved(project, "conf_empty")
    cases.append(rules_case("no labels", "conf_empty", project, {}))
    project = project_of(["vessel"])
    add(project, "vessel", 1, 1, A, review=L.REVIEW_REJECTED)
    project = saved(project, "conf_rejected")
    cases.append(rules_case("only rejected", "conf_rejected", project, {}))

    # still_open, on the random project.
    project = L.LabelProject.load(OUT / "conf_random.geolabel")
    labels = [label for image in project.images.values()
              for label in image.labels]
    for label in labels:
        image, _ = project.get_label_by_id(label.id)
        base = ratings.View(label.id, image.path, label.pixel_x,
                            label.pixel_y, label.class_name)
        views = [base,
                 ratings.View(label.id, image.path, label.pixel_x + 0.4,
                              label.pixel_y, label.class_name),
                 ratings.View(label.id, image.path, label.pixel_x,
                              label.pixel_y - 0.6, label.class_name),
                 ratings.View(label.id, image.path, label.pixel_x + 1.0,
                              label.pixel_y, label.class_name),
                 ratings.View(label.id, image.path, label.pixel_x,
                              label.pixel_y, "someone else")]
        for view in views[: 5 if len(still) < 400 else 1]:
            still.append([view_out(view), ratings.still_open(project, view)])
    still.append([[99999, A, 1.0, 1.0, "rock"],
                  ratings.still_open(project, ratings.View(
                      99999, A, 1.0, 1.0, "rock"))])
    return cases, {"project": "conf_random.geolabel", "views": still}


# -- the pieces ------------------------------------------------------------------

def capped_cases():
    out = []
    rng = random.Random(77)
    lists = [[(n, 5) for n in range(100)] + [(n, 2) for n in range(7)]]
    for size in (0, 1, 13, 60, 501, 1203):
        lists.append([(n, rng.randint(1, 5)) for n in range(size)])
    for items in lists:
        # Each example by its place in the list.
        items = [(i, r) for i, (_n, r) in enumerate(items)]
        for limit in (0, 1, 3, 7, 10, 500):     # 0 keeps none (3.0.0)
            kept = ratings.capped(items, limit)
            out.append({"ratings": [r for _n, r in items], "limit": limit,
                        "kept": [n for n, _r in kept]})
    return out


def describe_cases():
    out = []
    for rating, certainty, probabilities in (
            (4, 0.62, {4: 0.62, 3: 0.30, 5: 0.08}),
            (2, 0.5, {2: 0.5, 5: 0.5}),
            (5, 0.335, {1: 0.335, 2: 0.33, 5: 0.335}),
            (1, 1.0, {1: 1.0}),
            (3, 0.125, {1: 0.125, 2: 0.125, 3: 0.125, 4: 0.625}),
            (5, 0.994999, {5: 0.994999, 1: 0.005001}),
            (2, 0.675, {5: 0.2, 2: 0.675, 1: 0.125})):
        s = ratings.Suggestion(rating, certainty, probabilities)
        out.append({"rating": rating, "certainty": certainty,
                    "probabilities": [[r, p] for r, p
                                      in probabilities.items()],
                    "text": s.describe()})
    return out


def fake_report(classes, held_out, accuracy, confusion):
    return SimpleNamespace(classes=list(classes), held_out=held_out,
                           accuracy=accuracy, confusion=dict(confusion))


def report_out(report):
    if report is None:
        return None
    return {"classes": report.classes, "held_out": report.held_out,
            "accuracy": num(report.accuracy),
            "confusion": [[t, s, n] for (t, s), n
                          in report.confusion.items()]}


def within_cases():
    out = []
    for report in (
            None,
            fake_report(["2", "5"], 0, math.nan, {}),
            fake_report(["2", "5"], 7, 5 / 7,
                        {("2", "2"): 3, ("5", "5"): 2, ("2", "5"): 1,
                         ("5", "2"): 1}),
            fake_report(["1", "2", "3", "5"], 9, 4 / 9,
                        {("1", "1"): 2, ("1", "2"): 2, ("3", "5"): 1,
                         ("5", "3"): 1, ("2", "3"): 1, ("5", "5"): 2})):
        result = ratings.ClassResult(ratings.ClassPlan("x", Counter()),
                                     report)
        out.append({"report": report_out(report),
                    "within_one": num(result.within_one())})
    return out


def plan_of(name, counts, unrated):
    return ratings.ClassPlan(name, Counter(dict(counts)), unrated)


def outcome_out(outcome):
    results = []
    for result in outcome.results.values():
        plan = result.plan
        results.append({"class": plan.class_name,
                        "counts": [[r, n] for r, n in plan.counts.items()],
                        "unrated": plan.unrated,
                        "report": report_out(result.report),
                        "failed": result.failed,
                        "suggested": result.suggested})
    return {"results": results, "suggestions": len(outcome.suggestions)}


def table_of(outcome):
    fake = SimpleNamespace(report=QTableWidget(0, 8))
    SuggestWindow._show_report(fake, outcome)
    table = fake.report
    rows = []
    for row in range(table.rowCount()):
        cells = []
        for column in range(table.columnCount()):
            item = table.item(row, column)
            cells.append([item.text(),
                          int(item.textAlignment()) == int(Qt.AlignCenter)])
        rows.append(cells)
    return rows


def outcome_cases():
    out = []
    o = ratings.Outcome()
    out.append(o)
    # The layout as trained: vessel learned (3 left out), buoy not.
    o = ratings.Outcome()
    o.results["buoy"] = ratings.ClassResult(plan_of("buoy", {4: 6}, 4))
    o.results["vessel"] = ratings.ClassResult(
        plan_of("vessel", {5: 20, 2: 15, 3: 3}, 16),
        fake_report(["2", "5"], 7, 6 / 7,
                    {("2", "2"): 3, ("5", "5"): 3, ("2", "5"): 1}),
        suggested=16)
    o.suggestions = {i: None for i in range(16)}
    out.append(o)
    # One class, one suggestion; a failed class; nothing held out; every
    # rating with one example left out.
    o = ratings.Outcome()
    o.results["a"] = ratings.ClassResult(
        plan_of("a", {1: 1, 2: 10, 3: 20, 4: 1}, 1),
        fake_report(["2", "3"], 0, math.nan, {}), suggested=1)
    o.results["b"] = ratings.ClassResult(
        plan_of("b", {1: 15, 5: 15}, 3),
        failed="Not enough chips could be read to learn from: 0 of 15 1, "
               "15 of 15 5.")
    o.results["c"] = ratings.ClassResult(plan_of("c", {}, 12))
    o.results["d"] = ratings.ClassResult(
        plan_of("d", {1: 30, 3: 4}, 0),
        fake_report(["1"], 0, math.nan, {}))
    o.suggestions = {5: None}
    out.append(o)
    # Accuracy on a rounding edge: 0.125 -> 12%, 0.625 -> 62%, 0.875.
    o = ratings.Outcome()
    o.results["e"] = ratings.ClassResult(
        plan_of("e", {1: 20, 5: 20}, 2),
        fake_report(["1", "5"], 8, 0.125, {("1", "5"): 7, ("1", "1"): 1}),
        suggested=2)
    o.results["f"] = ratings.ClassResult(
        plan_of("f", {2: 20, 3: 20}, 0),
        fake_report(["2", "3"], 8, 0.625,
                    {("2", "3"): 3, ("2", "2"): 5}))
    o.results["g"] = ratings.ClassResult(
        plan_of("g", {4: 40, 5: 40}, 0),
        fake_report(["4", "5"], 16, 0.875,
                    {("4", "4"): 7, ("5", "5"): 7, ("4", "5"): 2}))
    o.suggestions = {1: None, 2: None}
    out.append(o)
    return [{"outcome": outcome_out(o), "summary": o.summary(),
             "table": table_of(o)} for o in out]


def valid_rating_cases():
    values = [1, 2, 3, 4, 5, 0, 6, -1, True, False, 2.0, "3", None, [3],
              2 ** 40, 4.5]
    return [[v, ratings.valid_rating(v)] for v in values]


def main():
    cases, still = rules_cases()
    write("rules.json", {"min_rated": ratings.MIN_RATED,
                         "min_per_rating": ratings.MIN_PER_RATING,
                         "min_ratings": ratings.MIN_RATINGS,
                         "chip_px": ratings.CHIP_PX,
                         "examples_per_rating": ratings.EXAMPLES_PER_RATING,
                         "suggest_batch": ratings.SUGGEST_BATCH,
                         "cases": cases, "still_open": still})
    write("pieces.json", {"capped": capped_cases(),
                          "describe": describe_cases(),
                          "within_one": within_cases(),
                          "outcomes": outcome_cases(),
                          "valid_rating": valid_rating_cases()})
    print("wrote", OUT)


if __name__ == "__main__":
    main()
