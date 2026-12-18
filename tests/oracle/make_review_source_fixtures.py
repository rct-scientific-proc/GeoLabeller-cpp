"""Expected results for the C++ Model Review file reading
(core/review_ledger.h, core/review_source.h), written by the Python app's
app/model_review/ledger.py and source.py.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_review_source_fixtures.py

It writes tests/fixtures/review_source/. The files are committed, so a C++
test run needs no Python; run this again only when those modules change.

What it writes:
  ledger.json     Verdict.from_dict, outcome_from_record, outcome_to_dict,
                  image_key, verdicts_from_project_data and LedgerIndex
                  lookups (candidates in order, with their goodness)
  parse.json      parse_candidates on decoded JSON (the input as JSON text,
                  NaN and Infinity included), and read_candidates on files
                  (their bytes in hex) - the candidates, or the exception
  match.json      match_candidates of a file's candidates onto projects:
                  every chip field, the report and its summary, the sizes
                  read and recorded, called() and by_class()
  *.geolabel      the projects match.json names

Inputs go in as JSON text (json.dumps with allow_nan), which the C++ test
reads with python_json_load, as the app reads a review file. A number in
an answer is its repr as a JSON float: read back exactly.
"""
import json
import math
import os
import random
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
# The Python app, beside this repository (or beside the checkout a
# worktree under .worktrees/ belongs to).
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

from app import labels as L                                 # noqa: E402
from app.model_review import ledger, source                 # noqa: E402

OUT = CPP / "tests" / "fixtures" / "review_source"
OUT.mkdir(parents=True, exist_ok=True)

_uuid_count = [0]


def uid() -> str:
    _uuid_count[0] += 1
    return f"00000000-0000-4000-8000-{_uuid_count[0]:012d}"


L.uuid.uuid4 = uid

rng = random.Random(20261208)
INT64 = (-(2 ** 63), 2 ** 63 - 1)


def num(value):
    """A float for an answer: itself, or "nan" / "inf" / "-inf"."""
    value = float(value)
    if math.isnan(value):
        return "nan"
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    return value


def whole(value):
    """An int for an answer: itself, or "big" for one beyond 64 bits (the
    C++ keeps none there)."""
    if value is None:
        return None
    if INT64[0] <= value <= INT64[1]:
        return value
    return "big"


def text_of(value) -> str:
    return json.dumps(value, allow_nan=True, ensure_ascii=False)


def verdict_out(v):
    if v is None:
        return None
    return {"image": v.image, "pixel_x": num(v.pixel_x),
            "pixel_y": num(v.pixel_y), "predicted": v.predicted,
            "score": num(v.score), "became": v.became, "source": v.source,
            "label_id": whole(v.label_id), "by": v.by, "at": v.at,
            "group": v.group,
            "label_x": None if v.label_x is None else num(v.label_x),
            "label_y": None if v.label_y is None else num(v.label_y)}


def note_out(note):
    if note is None:
        return None
    out = {"became": note["became"], "label_id": whole(note["label_id"]),
           "by": note["by"], "at": note["at"], "source": note["source"]}
    if "label_x" in note:
        out["label_x"] = num(note["label_x"])
        out["label_y"] = num(note["label_y"])
    return out


def attempt(fn, *args):
    """{"value": fn(*args)} or {"error": [type, text]}."""
    try:
        return {"value": fn(*args)}
    except Exception as exc:            # noqa: BLE001 - recorded
        return {"error": [type(exc).__name__, str(exc)]}


# -- ledger ------------------------------------------------------------------------

def ledger_cases():
    base = {"image": "scene_01.tif", "x": 120.5, "y": 64.25,
            "predicted": "vessel", "score": 0.875, "became": "vessel",
            "source": "round3.json", "label_id": 12, "by": "Ruth",
            "at": "2026-10-27T10:00:00Z", "group": "north"}
    records = [base, {**base, "label_x": 1.0, "label_y": 2.0}]
    for key in ("image", "x", "y", "predicted", "became"):
        records.append({k: v for k, v in base.items() if k != key})
    numbers = ["12.5", " 12.5 ", "1e3", "inf", "-Infinity", "nan", "1_000",
               "0x10", "", "  ", "1__0", "_1", "\u0661\u0662.5", True, False,
               None, [], {}, 0, -0.0, 1e308, 7]
    for value in numbers:
        records.append({**base, "x": value})
        records.append({**base, "y": value})
        records.append({**base, "score": value})
    for value in [5, True, None, "", " ", [1, 2], {"a": 1}, 2.5, -0.0,
                  1e16, 1e-05, "ok", "\u00c9t\u00e9"]:
        records.append({**base, "image": value})
        records.append({**base, "predicted": value})
        records.append({**base, "became": value})
    for value in [12, 12.7, -12.7, "12", "12.5", " 12 ", "1_2", True, -5,
                  1e30, float("nan"), 2 ** 63, 2 ** 63 - 1, -(2 ** 63),
                  "\u0661\u0662", "", None, [], 0, "0x1f", "+7", "-0"]:
        records.append({**base, "label_id": value})
    for value in [0, "x", 5, [], [1], False, True, None, 0.0, "  "]:
        for key in ("source", "by", "at", "group"):
            records.append({**base, key: value})
    records += [[1, 2], "text", None, 5, {}]
    from_dict = []
    for record in records:
        from_dict.append({"record": text_of(record),
                          **_wrap(attempt(ledger.Verdict.from_dict, record),
                                  verdict_out)})
    # An infinite label id: int() raises OverflowError, as the project's
    # reader and the review file's reader meet it.
    for value in [float("inf"), float("-inf")]:
        record = {**base, "label_id": value}
        from_dict.append({"record": text_of(record),
                          **_wrap(attempt(ledger.Verdict.from_dict, record),
                                  verdict_out)})
    # An integer beyond a float (3.0.0): no centre, a score of none, as
    # an infinite one - the C++ reads it as one.
    for key in ("x", "y", "score"):
        for value in (10 ** 400, -(10 ** 400)):
            record = {**base, key: value}
            from_dict.append({"record": text_of(record),
                              **_wrap(attempt(ledger.Verdict.from_dict,
                                              record), verdict_out)})

    note = {"became": "vessel", "label_id": 7, "by": "Ruth",
            "at": "2026-10-27T10:00:00Z", "label_x": 10.5, "label_y": 20.25}
    notes = [note, {**note, "became": " buoy "}, {**note, "became": "  "},
             {**note, "became": 5}, {**note, "became": None},
             {k: v for k, v in note.items() if k != "label_x"},
             {k: v for k, v in note.items() if k != "label_y"},
             {**note, "label_x": "1.5"}, {**note, "label_x": True},
             {**note, "label_x": None}, {**note, "label_x": float("inf")},
             {**note, "label_y": float("nan")}, {**note, "label_x": "x"},
             {**note, "label_x": [1]}, {**note, "by": None, "at": 0},
             {**note, "by": 5, "at": [2]}, {"became": "ignore"},
             {**note, "extra": {"kept": True}},
             # The file a moved note was given in (3.0.0).
             {**note, "source": "round0.json"}, {**note, "source": 5},
             {**note, "source": None}, {**note, "source": ""},
             {**note, "source": [1]}, {**note, "source": "  "},
             {"became": "ignore", "source": "r\u00e9.json"},
             # Places beyond a float: none (3.0.0).
             {**note, "label_x": 10 ** 400},
             {**note, "label_y": -(10 ** 400)}]
    for value in [12, 12.9, "12", "x", None, True, 1e30, float("nan"), [],
                  2 ** 64, "\u0663"]:
        notes.append({**note, "label_id": value})
    outcome_records = [{"review": n} for n in notes]
    outcome_records += [{"review": "vessel"}, {"review": None}, {}, [1],
                        "x", None, {"review": []}]
    outcomes = []
    for record in outcome_records:
        outcomes.append({"record": text_of(record),
                         **_wrap(attempt(ledger.outcome_from_record, record),
                                 note_out)})
    for value in [float("inf"), float("-inf")]:
        record = {"review": {**note, "label_id": value}}
        outcomes.append({"record": text_of(record),
                         **_wrap(attempt(ledger.outcome_from_record, record),
                                 note_out)})

    to_dict = []
    variants = [
        dict(), dict(label_id=None), dict(by=""), dict(at=""),
        dict(by="", at="2026"), dict(label_x=None), dict(label_y=None),
        dict(label_x=3.5, label_y=-0.0), dict(source=""), dict(group=""),
        dict(label_id=0, label_x=0.0, label_y=1e-07),
        dict(pixel_x=1e16, pixel_y=-0.0, score=1e-05),
        dict(became="ignore", label_id=None),
        dict(image="\u00c9t\u00e9.tif", by="Zo\u00eb"),
        dict(by="", source="r\u00e9.json"), dict(source="", by="Ann")]
    for change in variants:
        v = ledger.Verdict(image="scene_01.tif", pixel_x=120.5,
                           pixel_y=64.25, predicted="vessel", score=0.875,
                           became="vessel", source="round3.json",
                           label_id=12, by="Ruth",
                           at="2026-10-27T10:00:00Z", group="north",
                           label_x=10.5, label_y=20.25)
        for key, value in change.items():
            setattr(v, key, value)
        to_dict.append({"verdict": verdict_out(v),
                        "note": json.dumps(ledger.outcome_to_dict(v)),
                        "entry": json.dumps(v.to_dict())})

    keys = ["D:\\Dir\\File.TIF", "/a/b/", "a/b/.", "", "..", "a/..", "C:",
            "file", "\u00c4BC.tif", "\u0130.tif", "\u1e9e.TIF", "//x",
            "/", "a\\b\\", "C:\\x\\y.TIF", "dir/.hidden", "a/b/c.tar.GZ",
            "\u03a3\u0391\u03a3.tif", "x/ ", "x/y ", "x/./y"]
    image_keys = [[k, ledger.image_key(k)] for k in keys]

    project_data = [
        None, 5, "x", {}, [],
        [{"image": "a.tif", "x": 1, "y": 2, "predicted": "p",
          "became": "q"}, 5, {"image": ""},
         {"image": "b.tif", "x": "3", "y": 4.5, "predicted": "p",
          "became": "ignore", "label_id": "9", "group": "g"}]]
    from_project = []
    for data in project_data:
        found = attempt(ledger.verdicts_from_project_data, data)
        if "value" in found:
            found = {"value": [verdict_out(v) for v in found["value"]]}
        from_project.append({"data": text_of(data), **found})

    return {"from_dict": from_dict, "outcome_from_record": outcomes,
            "outcome_to_dict": to_dict, "image_key": image_keys,
            "from_project": from_project, "index": index_cases()}


def _wrap(found, out):
    if "value" in found:
        return {"value": out(found["value"])}
    return found


def index_cases():
    names = ["D:/a/Survey_01.TIF", "survey_01.tif", "C:\\x\\survey_01.tif",
             "other.tif", "D:/b/\u00c9t\u00e9.tif", "\u00e9t\u00e9.TIF"]
    groups = ["", "north", "south"]
    classes = ["vessel", "buoy", "rock"]
    cases = []
    for tolerance in (8.0, 0.0, 0.5, 3.7, 25.0, 1e-07):
        cell = max(tolerance, 1e-6)
        verdicts = []
        for i in range(120):
            # Centres on and about bucket edges, below zero too.
            k = rng.randint(-6, 30)
            base = k * cell
            jitter = rng.choice([0.0, 0.0, 1e-9, -1e-9, cell / 2,
                                 rng.uniform(-cell, cell),
                                 rng.uniform(-2 * tolerance - 1,
                                             2 * tolerance + 1)])
            x = base + jitter
            y = rng.choice([x, rng.randint(-3, 10) * cell + jitter,
                            rng.uniform(-20, 200)])
            verdicts.append(ledger.Verdict(
                image=rng.choice(names), pixel_x=x, pixel_y=y,
                predicted=rng.choice(classes), score=rng.random(),
                became=rng.choice(classes + ["ignore"]),
                group=rng.choice(groups)))
        # Some at one centre: equal distances keep the order met.
        for i in range(12):
            verdicts.append(ledger.Verdict(
                image="survey_01.tif", pixel_x=40.0, pixel_y=40.0,
                predicted=classes[i % 3], score=0.5, became="vessel",
                group=groups[i % 3]))
        index = ledger.LedgerIndex(verdicts, tolerance)
        where = {id(v): i for i, v in enumerate(verdicts)}
        queries = []
        for q in range(150):
            near = rng.choice(verdicts)
            x = near.pixel_x + rng.uniform(-tolerance * 1.2 - 1e-6,
                                           tolerance * 1.2 + 1e-6)
            y = near.pixel_y + rng.uniform(-tolerance * 1.2 - 1e-6,
                                           tolerance * 1.2 + 1e-6)
            if q % 7 == 0:
                x, y = near.pixel_x, near.pixel_y
            if q % 11 == 0:
                x, y = 40.0, 40.0 + rng.choice([0.0, tolerance, -tolerance])
            image = rng.choice(names + [near.image, "nothing.tif"])
            predicted = rng.choice([None, None] + classes + ["kelp"])
            group = rng.choice([None, None, ""] + groups + ["east"])
            found = index.candidates(image, x, y, predicted, group)
            best = index.find(image, x, y, predicted, group)
            queries.append({
                "image": image, "x": x, "y": y, "predicted": predicted,
                "group": group,
                "found": [[key[0], bool(key[1]), key[2], where[id(v)]]
                          for key, v in found],
                "find": None if best is None else where[id(best)]})
        cases.append({"tolerance": tolerance, "size": len(index),
                      "verdicts": [verdict_out(v) for v in verdicts],
                      "queries": queries,
                      "find_verdict": [
                          None if (b := ledger.find_verdict(
                              verdicts, q["image"], q["x"], q["y"],
                              tolerance)) is None else where[id(b)]
                          for q in queries[:40]]})
    return cases


# -- parsing ----------------------------------------------------------------------

def candidate_out(c):
    return {"index": c.index, "image": c.image, "x": num(c.x), "y": num(c.y),
            "image_width": None if c.image_width is None else
            num(c.image_width),
            "image_height": None if c.image_height is None else
            num(c.image_height),
            "predicted": c.predicted, "score": num(c.score),
            "review": note_out(c.review), "description": c.description,
            "name": c.name}


def parsed_out(found):
    if "value" in found:
        candidates, malformed = found["value"]
        return {"value": {"candidates": [candidate_out(c)
                                         for c in candidates],
                          "malformed": malformed}}
    return found


def parse_cases():
    good = {"image": "scene_01.tif", "image_width": 8192,
            "image_height": 6144, "x": 1812.4, "y": 640.9,
            "class": "vessel", "score": 0.97}
    datas = [[], [good], {"chips": [good]}, {"items": "x", "records": [good]},
             {"chips": {}}, {"mistakes": [good], "chips": None},
             {"predictions": [good, 5]}, {"other": [good]}, "text", 5, None,
             True, {"chips": [good], "items": [good, good]}]
    aliases = [
        {"file": "a.tif", "pixel_x": 1, "pixel_y": 2, "predicted": "vessel"},
        {"filename": "b.tif", "col": "3", "row": " 4 ",
         "class_name": "vessel", "confidence": "0.5"},
        {"path": "c/d.tif", "column": 5.5, "y": 6, "label": "buoy",
         "probability": 0.25},
        {"image_path": "e\\f.tif", "x": 7, "y": 8, "prediction": "rock",
         "prob": 1, "p": 0.1},
        {"image": 5, "file": "g.tif", "x": 1, "y": 1, "class": "vessel"},
        {"image": "  h.tif  ", "x": 1, "y": 1, "class": "  vessel  ",
         "p": "nan"},
        {"image": "i.tif", "x": 1, "y": 1, "class": "vessel",
         "score": None, "confidence": 0.9},
        {"image": "j.tif", "x": float("inf"), "y": 1, "class": "vessel"},
        {"image": "k.tif", "x": float("nan"), "y": 1, "class": "vessel"},
        {"image": "l.tif", "x": "1e400", "y": 1, "class": "vessel"},
        {"image": "  ", "x": 1, "y": 1, "class": "vessel"},
        {"image": "m.tif", "x": 1, "y": 1, "class": "  "},
        {"image": "n.tif", "x": 1, "y": 1, "class": 5},
        {"image": "o.tif", "x": 1, "y": 1},
        {"image": "p.tif", "x": True, "y": False, "class": "vessel"},
        {"image": "q.tif", "x": [], "y": 1, "class": "vessel"},
        {"image": "r.tif", "x": 1, "y": 1, "class": "vessel",
         "description": None, "note": "  ", "comment": " look here ",
         "reason": "no"},
        {"image": "s.tif", "x": 1, "y": 1, "class": "vessel",
         "description": 5, "reason": "why"},
        {"image": "t.tif", "x": 1, "y": 1, "class": "vessel",
         "review": {"became": " buoy ", "label_id": "4", "by": "Zo\u00eb",
                    "label_x": 2.5, "label_y": "3"}},
        {"image": "u.tif", "x": 1, "y": 1, "class": "vessel",
         "review": {"became": ""}},
        {"image": "C:\\data\\v.TIF", "x": -3, "y": 1e300, "class": "vessel"},
        {"image": "w/x/", "x": 1, "y": 1, "class": "vessel"},
        {"image": "a:b.tif", "x": 1, "y": 1, "class": "vessel"},
        {"image": "C:", "x": 1, "y": 1, "class": "vessel"},
        "not a record", None, [1]]
    widths = [0, 0.4, 0.5, 1.5, 2.5, 3.5, "100", " 7.5 ", -5, True, False,
              1e300, "inf", None, "x", 2 ** 70, 1e-300]
    for w in widths:
        aliases.append({"image": "z.tif", "x": 1, "y": 1, "class": "vessel",
                        "image_width": w, "h": w})
        aliases.append({"image": "z.tif", "x": 1, "y": 1, "class": "vessel",
                        "width": w, "w": 9})
    datas.append(aliases)
    parse = []
    for data in datas:
        parse.append({"text": text_of(data),
                      **parsed_out(attempt(source.parse_candidates, data))})
    # A note's infinite label id: OverflowError, out of the reader.
    for value in (float("inf"), float("-inf")):
        data = [{"image": "a.tif", "x": 1, "y": 1, "class": "vessel",
                 "review": {"became": "vessel", "label_id": value}}]
        parse.append({"text": text_of(data),
                      **parsed_out(attempt(source.parse_candidates, data))})
    # Raw texts: a key twice (the last value, in the first place), big
    # integers, escapes.
    raw = [
        '[{"image": "a.tif", "x": 1, "x": 2, "y": 3, "class": "vessel"}]',
        '[{"image": "a.tif", "x": 123456789012345678901234567890, "y": 3,'
        ' "class": "vessel", "w": 18446744073709551616}]',
        '[{"image": "\\u00e9t\\u00e9.tif", "x": 1, "y": 2,'
        ' "class": "vessel", "note": "line\\nbreak"}]',
        '{"chips": [{"image": "a.tif", "x": 1, "y": 2, "class": "vessel"}],'
        ' "chips": 5}',
        '[{"image": "a.tif", "x": -0, "y": 2.50, "class": "vessel"}]',
        # Integers beyond a float (3.0.0: OverflowError escaped): no
        # centre, no score, no size, no place - as infinite numbers.
        '[{"image": "a.tif", "x": 1' + "0" * 400 + ', "y": 3,'
        ' "class": "vessel"}, {"image": "a.tif", "x": 1, "y": -1'
        + "0" * 400 + ', "class": "vessel"}, {"image": "a.tif", "x": 1,'
        ' "y": 2, "class": "vessel", "score": 1' + "0" * 400 + ','
        ' "image_width": 1' + "0" * 400 + ', "h": -1' + "0" * 400 + ','
        ' "review": {"became": "rock", "label_id": 3, "label_x": 1'
        + "0" * 400 + ', "label_y": 4, "source": "r0.json"}}]',
    ]
    for text in raw:
        data = json.loads(text)
        parse.append({"text": text,
                      **parsed_out(attempt(source.parse_candidates, data))})

    files = []
    contents = [
        json.dumps([good]).encode("utf-8"),
        b"\xef\xbb\xbf" + json.dumps([good]).encode("utf-8"),
        b"",
        b"[1, 2,",
        b"\xff\xfe[]",
        b'[{"image": "\xe9.tif"}]',
        b'[\r\n {"image": "a.tif",\r\n  "x": 1,\r\n  "y": 2\r\n  "class": 3}]',
        b'[\r {"image": "a.tif",\r  "x": 1\r  ]',
        b'["a\r\nb"]',
        b'["a\tb"]',
        json.dumps({"chips": "none"}).encode("utf-8"),
        json.dumps([{"image": "\u00e9t\u00e9.tif", "x": 1, "y": 2,
                     "class": "vessel"}], ensure_ascii=False
                   ).encode("utf-8"),
        b'[{"image": "a.tif", "x": 1, "y": 2, "class": "vessel"}]   \r\n',
        b'[NaN, Infinity, -Infinity]',
        b'{"a": 1} {"b": 2}',
        b"[" + b"1" * 4301 + b"]",
        b'["\\ud800"]',
        # A note's infinite label id: the file's fault, said (3.0.0).
        b'[{"image": "a.tif", "x": 1, "y": 2, "class": "vessel",'
        b' "review": {"became": "rock", "label_id": Infinity}}]',
        b'[{"image": "a.tif", "x": 1' + b"0" * 400 + b', "y": 2,'
        b' "class": "vessel"}]',
    ]
    folder = Path(tempfile.mkdtemp())
    for i, content in enumerate(contents):
        path = folder / f"file_{i}.json"
        path.write_bytes(content)
        files.append({"hex": content.hex(),
                      **parsed_out(attempt(source.read_candidates, path))})
    missing = attempt(source.read_candidates, folder / "missing.json")
    return {"parse": parse, "files": files,
            "missing_type": missing["error"][0]}


# -- matching ---------------------------------------------------------------------

def chip_out(c):
    return {"key": c.key, "image_path": c.image_path,
            "image_name": c.image_name, "group": c.group,
            "pixel_x": num(c.pixel_x), "pixel_y": num(c.pixel_y),
            "predicted": c.predicted, "score": num(c.score),
            "rescaled": c.rescaled, "verdict": c.verdict,
            "earlier": verdict_out(c.earlier), "label_gone": c.label_gone,
            "as_new": c.as_new, "image_width": c.image_width,
            "image_height": c.image_height, "source_x": num(c.source_x),
            "source_y": num(c.source_y), "file_x": num(c.file_x),
            "file_y": num(c.file_y), "description": c.description,
            "anchor_x": num(c.anchor_x), "anchor_y": num(c.anchor_y),
            "held": c.held, "called": source.called(c)}


def report_out(r):
    return {"total": r.total, "malformed": r.malformed,
            "matched": r.matched, "duplicates": r.duplicates,
            "unknown_class": dict(sorted(r.unknown_class.items())),
            "no_image": dict(sorted(r.no_image.items())),
            "ambiguous": dict(sorted(r.ambiguous.items())),
            "unreadable": dict(sorted(r.unreadable.items())),
            "rejected": r.rejected, "dropped": r.dropped,
            "summary": r.summary()}


def survey_project():
    project = L.LabelProject()
    project.classes = ["vessel", "buoy", "rock", "\u00e9pave"]
    project.add_image("D:/survey/a/scene_01.tif", "scene_01.tif", "north",
                      1000, 800)
    project.add_image("D:/survey/b/Scene_01.TIF", "Scene_01.TIF", "south",
                      1000, 800)
    project.add_image("D:/survey/c/Other.TIF", "Other.TIF", "", 0, 0)
    project.add_image("D:/survey/d/unread.tif", "unread.tif", "east", 0, 0)
    project.add_image("D:/survey/e/half.tif", "half.tif", "west", 500, 400)
    project.add_image("D:/x/a/twin.tif", "twin.tif", "", 300, 300)
    project.add_image("D:/y/a/twin.tif", "twin.tif", "", 300, 300)
    project.add_image("D:/survey/f/\u00c9t\u00e9.tif", "\u00c9t\u00e9.tif",
                      "", 640, 480)
    project.add_image("D:/survey/g/wide.tif", "wide.tif", "", 0, 900)
    return project


SIZES = {"D:/survey/c/Other.TIF": [2000, 1600],
         "D:/survey/d/unread.tif": None,
         "D:/survey/g/wide.tif": [1200, 900]}


def match_records():
    r = []

    def add(image, x, y, cls="vessel", **more):
        r.append({"image": image, "x": x, "y": y, "class": cls,
                  "score": round(rng.random(), 3), **more})

    add("scene_01.tif", 10, 20)                       # ambiguous: two images
    add("x/a/scene_01.tif", 10.04, 20)               # the a/ one by its folder
    add("Y\\B\\scene_01.tif", 10, 20)                 # the b/ one, any case
    add("q/scene_01.tif", 1, 2)                       # no folder shared
    add("x/a/SCENE_01.TIF", 10.0, 20.04)              # a duplicate of the 2nd
    add("x/a/scene_01.tif", 10.05, 20)                # round(10.05, 1) = 10.1
    add("x/a/scene_01.tif", 10.15, 20)                # round(10.15, 1) = 10.2
    add("x/a/scene_01.tif", 10.25, 20)                # 10.2
    add("x/a/scene_01.tif", 10.35, 20)                # 10.3
    add("x/a/scene_01.tif", 10.0, 20.0, "buoy")       # another class: not
    add("half.tif", 250, 200, image_width=1000, image_height=800)
    add("half.tif", 250, 200, image_width=500, image_height=400)
    add("half.tif", 250, 200, image_width=1000)       # one side: no rescale
    add("half.tif", -5, 900)                          # clamped
    add("half.tif", 499.9999999, 399.99999999)
    add("half.tif", 1e9, -1e9, image_width=3, image_height=3)
    add("Other.tif", 1000, 800)                       # size read: 2000x1600
    add("c/other.TIF", 1000, 800, "buoy")
    add("unread.tif", 1, 1)
    add("unread.tif", 2, 2)
    add("missing_a.tif", 1, 1)
    add("missing_b.tif", 1, 1)
    add("C:\\far\\missing_c.tif", 1, 1)
    add("missing_d.tif", 1, 1)
    add("missing_e.tif", 1, 1)
    add("missing_a.tif", 5, 5)
    add("half.tif", 1, 1, "kelp")
    add("half.tif", 1, 1, "Vessel")
    add("half.tif", 1, 1, "kelp")
    add("twin.tif", 1, 1)                             # ambiguous
    add("a/twin.tif", 1, 1)                           # a tie: ambiguous
    add("x/A/twin.tif", 1, 1)                         # the x/a one
    add("\u00e9t\u00e9.TIF", 3, 4, "\u00e9pave")
    add("wide.tif", 5, 5)                             # its width read
    add("half.tif", 100, 100,
        review={"became": "buoy", "label_id": 3, "by": "Ruth",
                "at": "2026-10-27T10:00:00Z", "label_x": 101.5,
                "label_y": 99.0})
    add("half.tif", 120, 100, image_width=1000, image_height=800,
        review={"became": "ignore", "source": "round0.json"})
    add("half.tif", 140, 100, description="  looks like a wake ")
    r.append({"image": "half.tif", "x": 1, "class": "vessel"})  # malformed
    r.append(7)
    return r


def random_records(count):
    names = ["scene_01.tif", "x/a/scene_01.tif", "B/scene_01.tif",
             "half.tif", "HALF.TIF", "Other.TIF", "missing.tif",
             "twin.tif", "y/a/twin.tif", "unread.tif", "wide.tif"]
    classes = ["vessel", "buoy", "rock", "kelp"]
    out = []
    for i in range(count):
        x = rng.choice([rng.randint(0, 40) / 20 + 0.05 * rng.randint(0, 1),
                        rng.uniform(-50, 1100), rng.randint(0, 30) * 0.05])
        y = rng.choice([x, rng.uniform(-50, 900)])
        record = {"image": rng.choice(names), "x": x, "y": y,
                  "class": rng.choice(classes), "score": rng.random()}
        if rng.random() < 0.3:
            record["image_width"] = rng.choice([1000, 2000, 500, 1001.5])
            record["image_height"] = rng.choice([800, 1600, 400])
        out.append(record)
        if rng.random() < 0.2:
            out.append(dict(record))            # given twice
    return out


def match_case(name, records):
    project = survey_project()
    project.save(OUT / f"{name}.geolabel")
    candidates, malformed = source.parse_candidates(records)
    asked = []

    def size_of(path):
        asked.append(path)
        return SIZES.get(path)

    chips, report = source.match_candidates(candidates, project, malformed,
                                            size_of)
    grouped = source.by_class(chips)
    return {"project": f"{name}.geolabel", "records": text_of(records),
            "sizes": SIZES, "asked": asked,
            "chips": [chip_out(c) for c in chips],
            "report": report_out(report),
            "by_class": [[cls, [c.key for c in chips_]]
                         for cls, chips_ in grouped.items()],
            "recorded": {path: [image.original_width, image.original_height]
                         for path, image in project.images.items()}}


def match_cases():
    cases = [match_case("survey", match_records()),
             match_case("survey_random", random_records(400))]
    # Without a reader: the images of no recorded size are unreadable.
    project = survey_project()
    records = match_records()
    candidates, malformed = source.parse_candidates(records)
    chips, report = source.match_candidates(candidates, project, malformed,
                                            lambda path: None)
    cases.append({"project": "survey.geolabel",
                  "records": text_of(records), "sizes": {},
                  "asked": None, "chips": [chip_out(c) for c in chips],
                  "report": report_out(report),
                  "by_class": [[cls, [c.key for c in cs]] for cls, cs
                               in source.by_class(chips).items()],
                  "recorded": None})
    overlaps = [["D:/a/b/c.tif", "b/c.tif"], ["D:/a/b/c.tif", "c.tif"],
                ["D:/a/B/c.tif", "x\\b\\c.tif"], ["D:\\a\\b\\c.tif",
                                                   "a/b/c.tif"],
                ["c.tif", "a/c.tif"], ["D:/a/b/c.tif", "D:/a/b/c.tif"],
                ["/a/b/", "a/b/"], ["", ""], ["D:/\u00c9/c.tif", "\u00e9/c"],
                ["D:/a//b/c.tif", "a//b/c.tif"]]
    tails = [[a, b, source._tail_overlap(a, b)] for a, b in overlaps]
    summaries = []
    for fields in [dict(), dict(matched=1), dict(matched=2, duplicates=1),
                   dict(malformed=1), dict(malformed=3),
                   dict(unknown={"kelp": 2, "Kelp": 1, "\u00e9": 1}),
                   dict(no_image={f"n{i}.tif": i + 1 for i in range(6)}),
                   dict(no_image={"one.tif": 1}),
                   dict(ambiguous={"b.tif": 2, "a.tif": 1, "c": 1, "d": 1}),
                   dict(unreadable={"x": 3})]:
        report = source.MatchReport(matched=fields.get("matched", 0),
                                    malformed=fields.get("malformed", 0),
                                    duplicates=fields.get("duplicates", 0))
        report.unknown_class.update(fields.get("unknown", {}))
        report.no_image.update(fields.get("no_image", {}))
        report.ambiguous.update(fields.get("ambiguous", {}))
        report.unreadable.update(fields.get("unreadable", {}))
        summaries.append({**report_out(report)})
    return {"cases": cases, "tail_overlap": tails, "summaries": summaries}


def main():
    (OUT / "ledger.json").write_text(json.dumps(ledger_cases(), indent=1),
                                     encoding="utf-8")
    (OUT / "parse.json").write_text(json.dumps(parse_cases(), indent=1),
                                    encoding="utf-8")
    (OUT / "match.json").write_text(json.dumps(match_cases(), indent=1),
                                    encoding="utf-8")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
