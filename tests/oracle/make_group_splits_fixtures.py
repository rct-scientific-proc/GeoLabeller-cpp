"""Expected results for the train / validate / test sets of groups, written
by the Python app (app/group_splits.py).

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_group_splits_fixtures.py

It writes tests/fixtures/group_splits/rules.json. What a group is given
decides what both programs write under "group_splits" in a project file,
so the rules are the Python app's, case by case:

  resolve    [entries, group path, [what it is given, the group that
             gives it], the set its images are for]
  set        a run of choices from some entries: each step is [group path,
             the word picked, whether anything changed, the entries after]
  read       ["group_splits" as a file may hold it, the entries read]
  describe   [group path, the word picked, the status line]

The project files that carry the field are tests/fixtures/project's
(make_project_fixtures.py).
"""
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

from app import group_splits as G                           # noqa: E402

OUT = CPP / "tests" / "fixtures" / "group_splits"
OUT.mkdir(parents=True, exist_ok=True)

ENTRIES = [
    {},
    {"survey": "train"},
    {"survey": "train", "survey/day2": "validate", "area": "test"},
    {"survey": "test", "survey/day2": "none"},
    {"survey/day2": "validate"},
    {"survey/day2/am": "train", "survey": "validate"},
    {"\u00c5land": "test", "\u00c5land/s\u00f8r": "none"},
    # Entries no file reader lets through, looked past all the same.
    {"survey": "train", "survey/day2": "holdout"},
]
PATHS = ["survey", "survey/day2", "survey/day2/am", "survey/day3", "area",
         "area/x/y", "surveyor", "surve", "", "/", "/survey/", "survey/day2/",
         "//survey//day2//", "\u00c5land", "\u00c5land/s\u00f8r/dyp", "nowhere"]

resolve = []
for entries in ENTRIES:
    for path in PATHS:
        given = G.resolve(entries, path)
        resolve.append([entries, path, list(given),
                        G.split_of(entries, path)])

WORDS = list(G.CHOICES) + ["", "holdout", "Train"]
SET_PATHS = ["survey", "survey/day2", "survey/day2/am", "area", "",
             "/survey/"]


def run(start: dict, steps: list) -> dict:
    entries = dict(start)
    out = []
    for path, word in steps:
        changed = G.set_split(entries, path, word)
        out.append([path, word, changed, dict(sorted(entries.items()))])
    return {"start": start, "steps": out}


sets = []
# Every single choice, from every starting point.
for start in ENTRIES[:-1]:
    for path in SET_PATHS:
        for word in WORDS:
            sets.append(run(start, [(path, word)]))
# And runs of them, as a person clicking about makes.
rng = random.Random(20261219)
for _ in range(120):
    steps = [(rng.choice(SET_PATHS[:4]), rng.choice(WORDS[:5]))
             for _ in range(8)]
    sets.append(run(rng.choice(ENTRIES[:-1]), steps))

READ = [
    None, [], "train", 3, True, ["survey"], {},
    {"a": "train", "b": "validate", "c": "test", "d": "none"},
    {"z/y": "test", "a": "train", "b": "Train", "c": 3, "d": None,
     "e": "none", "f": ["test"], "g": "", "h": "validate",
     "i": {"set": "train"}, "j": True, "k": "holdout", "l": 1.5},
    {"": "train", "/": "test", "survey/": "validate"},
    {"\u00c5land": "test", "a": "train", "Z": "none"},
]
read = [[data, dict(sorted(G.from_project_data(data).items()))]
        for data in READ]

describe = [[path, word, G.describe(path, word)]
            for path in ("survey", "survey/day 2", "\u00c5land")
            for word in G.CHOICES]

rules = {
    "splits": list(G.SPLITS),
    "choices": list(G.CHOICES),
    "titles": [G.TITLES[choice] for choice in G.CHOICES],
    "resolve": resolve,
    "set": sets,
    "read": read,
    "describe": describe,
}
(OUT / "rules.json").write_text(json.dumps(rules, indent=1), encoding="utf-8")
print("resolve:", len(resolve), "| set runs:", len(sets), "| read:",
      len(read), "| describe:", len(describe))
