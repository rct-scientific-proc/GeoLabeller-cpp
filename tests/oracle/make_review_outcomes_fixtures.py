"""Expected results for the C++ Model Review write-back
(core/review_outcomes.h) and for dump_python (core/json.h), written by the
Python app's app/model_review/outcomes.py and Python's own json module.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_review_outcomes_fixtures.py

It writes tests/fixtures/review_outcomes/. The files are committed, so a
C++ test run needs no Python; run this again only when outcomes.py
changes.

What it writes:
  dump.json     values (as JSON text, read with python_json_load) and the
                bytes json.dumps gives for each indent and ensure_ascii
  write.json    review files (their bytes in hex), the notes written into
                them and the anchors, and what write_outcomes made of them:
                how many records changed, the indices it would not write,
                and the file's bytes afterwards (the text-mode write: CRLF)
                - or the exception
  same.json     _same_record on records, images and anchors

Bytes go in hex: git's line-end conversion must not touch them.
"""
import json
import math
import os
import random
import stat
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

from app.model_review import ledger, outcomes                # noqa: E402

OUT = CPP / "tests" / "fixtures" / "review_outcomes"
OUT.mkdir(parents=True, exist_ok=True)

rng = random.Random(20261208)


def num(value):
    value = float(value)
    if math.isnan(value):
        return "nan"
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    return value


def verdict_out(v):
    if v is None:
        return None
    return {"image": v.image, "pixel_x": num(v.pixel_x),
            "pixel_y": num(v.pixel_y), "predicted": v.predicted,
            "score": num(v.score), "became": v.became, "source": v.source,
            "label_id": v.label_id, "by": v.by, "at": v.at,
            "group": v.group,
            "label_x": None if v.label_x is None else num(v.label_x),
            "label_y": None if v.label_y is None else num(v.label_y)}


# -- dump --------------------------------------------------------------------------

DUMP_TEXTS = [
    '0', '-0', '1', '-1', '9223372036854775807', '-9223372036854775808',
    '18446744073709551615', '9007199254740993',
    '0.0', '-0.0', '1.0', '1e-05', '0.0001', '1e16', '1e15',
    '123456789012345680.0', '1e+22', '1e22', '1E-7', '5e-324',
    '1.7976931348623157e+308', '2.5', '0.1', '0.30000000000000004',
    '0.3333333333333333', '-1.5e-10', '100.0', '1234567.125', '1e300',
    '2.2250738585072014e-308', '4.9e-324', '1.00000000000000011',
    'NaN', 'Infinity', '-Infinity', 'true', 'false', 'null',
    '""', '"plain"', '"quote \\" and back \\\\ slash /"', '"\\/"',
    '"' + "".join(f"\\u{c:04x}" for c in range(32)) + '"',
    '"del \\u007f and \\u0080 \\u00e9 \\u00ff"', '"\\u2028 \\u2029"',
    '"\\ud83d\\ude00 grin"', '"\\uffff \\ufffe \\ue000"',
    '"tab\\tnew\\nret\\rback\\bform\\f"', '"\u00e9t\u00e9 \u4e2d \U0001f600"',
    '[]', '{}', '[[]]', '[{}]', '{"a": []}', '{"a": {}}',
    '[1, [2, [3, [4, {"b": [5, {}]}]]], []]',
    '{"b": 1, "a": 2, "\u00e9": 3, "\\u0000": 4, "": 5}',
    '{"a": 1, "b": 2, "a": 3}',
    '{"chips": [{"image": "a.tif", "x": 1.5, "review": {"became": "v"}}],'
    ' "meta": {"run": 3, "scores": [0.1, 1e-05, NaN]}}',
    '[1.5, "x", null, true, {"k": [false]}]',
]
INDENTS = [None, 0, 1, 2, 4]


def dump_cases():
    cases = []
    for text in DUMP_TEXTS:
        value = json.loads(text)
        out = {"text": text, "dumps": []}
        for indent in INDENTS:
            for ensure_ascii in (True, False):
                dumped = json.dumps(value, indent=indent,
                                    ensure_ascii=ensure_ascii)
                out["dumps"].append([indent, ensure_ascii,
                                     dumped.encode("utf-8").hex()])
        cases.append(out)
    return cases


# -- write-back -----------------------------------------------------------------------

def verdict(image="scene_01.tif", x=120.5, y=64.25, predicted="vessel",
            became="vessel", label_id=12, by="Ruth",
            at="2026-10-27T10:00:00Z", label_x=121.0, label_y=65.5,
            **more):
    return ledger.Verdict(image=image, pixel_x=x, pixel_y=y,
                          predicted=predicted, score=0.9, became=became,
                          label_id=label_id, by=by, at=at, label_x=label_x,
                          label_y=label_y, **more)


def team_file():
    return [
        {"image": "scene_01.tif", "image_width": 8192, "image_height": 6144,
         "x": 1812.4, "y": 640.9, "class": "vessel", "score": 0.97},
        {"image": "D:\\runs\\Scene_01.TIF", "x": 10, "y": 20,
         "class": "buoy", "score": 0.5, "extra": {"z": [1, 2, {}]}},
        {"file": "scene_02.tif", "x": 5.0, "y": 6.0, "predicted": "rock",
         "review": {"became": "rock", "label_id": 3, "tool": "kept",
                    "label_x": 5.5, "label_y": 6.5, "by": "A", "at": "t"}},
        "not a record",
        {"image": "scene_03.tif", "x": "7", "y": " 8 ", "class": " vessel ",
         "review": None},
        {"image": 5, "file": "scene_04.tif", "x": 1, "y": 1, "class": 7},
        {"x": 1, "y": 1, "class": "vessel"},
        {"image": "\u00e9t\u00e9.tif", "x": 1e-05, "y": 1e16,
         "class": "\u00e9pave", "note": "a \u2028 b \U0001f600",
         "review": {"became": "ignore"}},
    ]


def write_case(name, content: bytes, notes, anchors=None, misplaced=True,
               read_only=False):
    folder = Path(tempfile.mkdtemp())
    path = folder / "review.json"
    path.write_bytes(content)
    if read_only:
        os.chmod(path, stat.S_IREAD)
    found = [] if misplaced else None
    case = {"name": name, "file": content.hex(),
            "notes": [[i, verdict_out(v)] for i, v in notes],
            "anchors": [[i, list(a)] for i, a in (anchors or {}).items()],
            "misplaced_list": misplaced, "read_only": read_only}
    try:
        changed = outcomes.write_outcomes(path, dict(notes), found, anchors)
    except Exception as exc:                 # noqa: BLE001 - recorded
        # The folder is made afresh at every run: named, not spelled.
        text = str(exc).replace(repr(str(folder))[1:-1], "<folder>")
        case["error"] = [type(exc).__name__, text]
        case["after"] = path.read_bytes().hex()
        case["temp_left"] = (folder / "review.json.tmp").exists()
        if read_only:
            os.chmod(path, stat.S_IREAD | stat.S_IWRITE)
        return case
    after = path.read_bytes()
    case["changed"] = changed
    case["misplaced"] = found
    case["after"] = None if after == content else after.hex()
    case["temp_left"] = (folder / "review.json.tmp").exists()
    return case


def write_cases():
    plain = json.dumps(team_file(), indent=2).encode("utf-8")
    wrapped = json.dumps({"meta": {"run": 3, "model": "\u00e9-net",
                                   "thresholds": [0.5, 1e-05, float("nan"),
                                                  float("inf")]},
                          "chips": team_file(), "items": [1]},
                         ensure_ascii=False).encode("utf-8")
    cases = [
        write_case("two notes", plain,
                   [(0, verdict()),
                    (1, verdict(image="scene_01.tif", x=10, y=20,
                                predicted="buoy", became="ignore",
                                label_id=None, label_x=None, label_y=None))]),
        write_case("wrapped", wrapped,
                   [(7, verdict(image="\u00c9T\u00c9.TIF", x=1e-05,
                                y=1e16, predicted="\u00e9pave",
                                became="\u00e9pave", label_id=0,
                                label_x=-0.0, label_y=1e22, by="Zo\u00eb",
                                at=""))]),
        write_case("merge into a note", plain,
                   [(2, verdict(image="scene_02.tif", x=5, y=6,
                                predicted="rock", became="vessel",
                                label_id=None, by="", at="later"))]),
        write_case("merge keeps the place", plain,
                   [(2, verdict(image="scene_02.tif", label_id=4,
                                label_x=None, by="B", at=""))]),
        write_case("take notes away", plain,
                   [(2, None), (0, None), (4, None)]),
        write_case("a null note goes uncounted", plain, [(4, None)]),
        write_case("nothing to change", plain, [(0, None), (1, None)]),
        write_case("misplaced", plain,
                   [(-1, verdict()), (8, verdict()), (3, verdict()),
                    (1, verdict(image="other.tif")),
                    (5, verdict(image="scene_04.tif")),
                    (6, verdict(image="anything.tif")),
                    (4, verdict(image="SCENE_03.tif"))]),
        write_case("misplaced, no list", plain,
                   [(3, verdict()), (0, verdict())], misplaced=False),
        write_case("anchors", plain,
                   [(0, verdict()), (1, verdict(predicted="buoy")),
                    (2, verdict(image="scene_02.tif")),
                    (4, verdict(image="scene_03.tif")),
                    (5, None), (6, None)],
                   anchors={0: ("scene_01.tif", 1812.4, 640.9, "vessel"),
                            1: ("scene_01.tif", 10.5, 19.5, "buoy"),
                            2: ("scene_02.tif", 5.6, 6.0, "rock"),
                            4: ("scene_03.tif", 7.0, 8.0, "vessel"),
                            5: ("scene_04.tif", 1.0, 1.0, "anything"),
                            6: ("x.tif", 1.4, 0.6, "vessel")}),
        write_case("anchors that differ", plain,
                   [(0, verdict()), (1, verdict()), (4, None)],
                   anchors={0: ("scene_01.tif", 1812.4, 640.9, "buoy"),
                            1: ("scene_01.tif", 10.0, 20.51, "buoy"),
                            4: ("scene_04.tif", 7.0, 8.0, "vessel")}),
        write_case("CRLF in", plain.replace(b"\n", b"\r\n"),
                   [(0, verdict())]),
        write_case("not a list", b'{"chips": 5}', [(0, verdict())]),
        write_case("not JSON", b'[{"image": ', [(0, verdict())]),
        write_case("BOM", b"\xef\xbb\xbf" + plain, [(0, verdict())]),
        write_case("raw text kept", json.dumps(
            [{"image": "a.tif", "x": 1, "y": 2, "class": "v",
              "s": "\x00\x1f\x7f\u0080\u2028\ufeff\U0001f600",
              "k": {"a": 1, "b": 2}, "k2": {}, "k3": []}]).encode("utf-8"),
            [(0, verdict(image="a.tif", x=1, y=2, predicted="v"))]),
        write_case("read-only", plain, [(0, verdict())], read_only=True),
        write_case("read-only, nothing to write", plain, [(0, None)],
                   read_only=True),
        write_case("duplicate keys", b'[{"image": "a.tif", "x": 1, "x": 2,'
                   b' "y": 2, "class": "v", "image": "b.tif"}]',
                   [(0, verdict(image="b.tif"))]),
        # Half a surrogate pair is written as U+FFFD (3.0.0: the write
        # raised UnicodeEncodeError); a whole pair stays the character.
        write_case("half a surrogate pair", b'[{"image": "a.tif", "x": 1,'
                   b' "y": 2, "class": "v", "s": "\\ud800 \\udfff x",'
                   b' "t": "\\ud83d\\ude00 \\ude00\\ud83d",'
                   b' "\\udc00": ["\\ud800"]}]',
                   [(0, verdict(image="a.tif", x=1, y=2, predicted="v"))]),
        # A note moved in from a project's old memory names the file
        # its verdict was given in (3.0.0).
        write_case("a source", plain,
                   [(0, verdict(source="round0.json")),
                    (1, verdict(image="scene_01.tif", x=10, y=20,
                                predicted="buoy", became="ignore",
                                label_id=None, by="", at="",
                                source="r\u00e9.json"))]),
        write_case("a source merged", plain,
                   [(2, verdict(image="scene_02.tif", x=5, y=6,
                                predicted="rock", source="round0.json"))]),
    ]
    # Many records, many notes.
    records = []
    for i in range(150):
        record = {"image": f"scene_{rng.randint(1, 9):02d}.tif",
                  "x": round(rng.uniform(0, 5000), rng.randint(0, 6)),
                  "y": rng.uniform(0, 5000), "class": rng.choice(
                      ["vessel", "buoy", "rock"]),
                  "score": rng.random()}
        if rng.random() < 0.3:
            record["review"] = {"became": rng.choice(["vessel", "ignore"]),
                                "label_id": rng.randint(1, 900)}
        records.append(record)
    notes = []
    anchors = {}
    for i in rng.sample(range(160), 90):
        if i < len(records) and rng.random() < 0.8:
            r = records[i]
            image, x, y, cls = r["image"], r["x"], r["y"], r["class"]
        else:
            image, x, y, cls = "scene_01.tif", 1.0, 1.0, "vessel"
        if rng.random() < 0.15:
            notes.append((i, None))
        else:
            notes.append((i, verdict(
                image=image, x=float(x), y=float(y), predicted=cls,
                became=rng.choice(["vessel", "buoy", "ignore"]),
                label_id=rng.choice([None, rng.randint(1, 900)]),
                label_x=rng.uniform(0, 5000), label_y=rng.uniform(0, 5000),
                by=rng.choice(["", "Ruth"]),
                at=rng.choice(["", "2026-10-27T10:00:00Z"]))))
        if rng.random() < 0.6:
            anchors[i] = (image, float(x) + rng.choice([0, 0.3, -0.7]),
                          float(y), rng.choice([cls, cls, "other"]))
    cases.append(write_case("many", json.dumps(records).encode("utf-8"),
                            notes, anchors))
    return cases


def same_cases():
    records = [
        {"image": "a.tif", "x": 1, "y": 2, "class": "v"},
        {"image": 5, "file": "B.TIF", "x": 1, "y": 2, "predicted": " v "},
        {"path": "C:\\d\\a.tif", "col": "1.5", "row": 2, "class": 5},
        {"x": 1, "y": 2},
        {"image": "a.tif", "x": "nan", "y": 2, "class": "v"},
        {"image": "a.tif", "x": 1, "class": "v"},
        {"image": None, "filename": None, "path": "a.tif", "x": 1, "y": 2},
    ]
    images = [None, "a.tif", "A.TIF", "b.tif", "x/a.tif", ""]
    anchors = [None, ("a.tif", 1.0, 2.0, "v"), ("a.tif", 1.5, 2.5, "v"),
               ("a.tif", 1.51, 2.0, "v"), ("a.tif", 1.0, 2.0, "w"),
               ("a.tif", 0.5, 1.5, " v"), ("q", 2.0, 2.0, "v")]
    out = []
    for record in records:
        for image in images:
            for anchor in anchors:
                out.append([json.dumps(record), image,
                            None if anchor is None else list(anchor),
                            outcomes._same_record(record, image, anchor)])
    return out


def main():
    (OUT / "dump.json").write_text(json.dumps(dump_cases(), indent=1),
                                   encoding="utf-8")
    (OUT / "write.json").write_text(json.dumps(write_cases(), indent=1),
                                    encoding="utf-8")
    (OUT / "same.json").write_text(json.dumps(same_cases(), indent=1),
                                   encoding="utf-8")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
