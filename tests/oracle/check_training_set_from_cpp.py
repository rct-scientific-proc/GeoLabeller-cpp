"""The other way round: Find Objects training sets the C++ port wrote,
read and appended to by the Python app, and checked by MIC's validator.

From the repository root, in Git Bash:

    GEOLABELLER_TRAINING_SET_KEEP=<folder> \
        out/build/bin/RelWithDebInfo/geolabeller_tests.exe "[training_set]"
    ../python/.venv/Scripts/python.exe \
        tests/oracle/check_training_set_from_cpp.py <folder>

(cmd: ``set GEOLABELLER_TRAINING_SET_KEEP=<folder>`` first.) The C++ tests
leave two files in the folder:

  cpp_written.h5   a new set the C++ port wrote: cpp_new's operations in
                   make_training_set_fixtures.py
  cpp_appended.h5  python_written.h5 after the C++ port appended to it:
                   cpp_append's operations

For each, the Python app makes its twin - the same operations through its
own TrainingSet - and then:

  1. h5py describes both - types, layout, chunks, filters, fill values,
     attributes and every value (the creation time left out): the same;
  2. the Python app opens the C++ file (no refusal) and reads its table,
     rows, looks and splits: the same as the twin's;
  3. describe_file: the same, but for the bytes (each library lays the file
     out its own way), which are printed;
  4. MIC's validate_h5 passes on it, and says what it says of the twin;
  5. the Python app appends to both (a new class, rows of every kind,
     looks, a row removed): the two the same again by 1 and 2, and MIC's
     validator passes again.

Prints one line per check and a summary; exits 1 when anything differs.
"""
import importlib
import json
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import make_training_set_fixtures as oracle                 # noqa: E402

ts = oracle.ts
row = oracle.row
HN = ts.HARD_NEGATIVE
MORE = "C:/more/m.tif"

# What the Python app adds to either file.
MORE_OPS = [
    {"op": "append", "pixels_seed": 21, "features_seed": 22,
     "marks": {MORE: "mm"},
     "rows": [row(MORE, 1.0, 2.0, "whale", ts.LABEL, ts.TRAIN, 101, "w-1"),
              row(MORE, 3.0, 4.0, HN, ts.BACKGROUND, ts.VALIDATE),
              row(MORE, 5.0, 6.0, "whale", ts.LABEL, ts.TEST, 102, "w-1"),
              row(MORE, 7.0, 8.0, HN, ts.MISTAKE, ts.TEST),
              row(MORE, 9.0, 10.0, HN, ts.IGNORED, ts.TRAIN)]},
    {"op": "add_looks", "rows": [0, 2], "seed": 23},
    {"op": "set_removed", "rows": [1]},
    {"op": "ensure_classes", "names": ["narwhal"]},
]

FILES = {
    "cpp_written.h5": {
        "case": "cpp_new", "metres": oracle.NEW_METRES,
        "pixels": oracle.NEW_PIXELS, "start": None,
        "reads": oracle.NEW_READS, "looks": oracle.NEW_LOOKS},
    "cpp_appended.h5": {
        "case": "cpp_append", "metres": 24.0, "pixels": 16,
        "start": oracle.OUT / "python_written.h5",
        "reads": oracle.APPEND_READS, "looks": oracle.APPEND_LOOKS},
}


def mic_validator():
    """MIC's dataset.validate_h5, from the MIC repository beside these."""
    for parent in oracle.CPP.parents:
        mic = parent / "MIC"
        if (mic / "dataset.py").is_file():
            break
    else:
        return None
    sys.path.insert(0, str(mic))
    try:
        return importlib.import_module("dataset").validate_h5
    finally:
        sys.path.remove(str(mic))


def full_describe(path) -> dict:
    """Everything h5py reads of the file, the creation time left out."""
    out = oracle.h5_oracle.h5_describe(path)
    out["attrs"].get("created", {})["value"] = "<created>"
    return out


def state(path, metres, pixels, reads, looks) -> dict:
    """What the Python app reads of the file, opened for writing."""
    with ts.TrainingSet(path, metres, pixels, create=False) as tset:
        held = oracle.state_json(tset, path, reads, looks,
                                 mask_created=True)
    held = oracle.finish(held)
    held.pop("file_after_close")
    return held


def first_difference(a, b, at="") -> str:
    if isinstance(a, dict) and isinstance(b, dict):
        if list(a) != list(b):
            return f"{at}: fields {list(a)} != {list(b)}"
        for key in a:
            found = first_difference(a[key], b[key], f"{at}/{key}")
            if found:
                return found
        return ""
    if isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            return f"{at}: {len(a)} items != {len(b)}"
        for i, (x, y) in enumerate(zip(a, b)):
            found = first_difference(x, y, f"{at}/{i}")
            if found:
                return found
        return ""
    return "" if a == b else f"{at}: {a!r} != {b!r}"


def compare(label, mine, twin, failures, spec, validate) -> None:
    """Checks 1-4 of ``mine`` (the C++ file) against ``twin``."""
    found = first_difference(full_describe(mine), full_describe(twin))
    if found:
        failures.append(f"{label}: h5py reads the two differently: {found}")
    else:
        print(f"{label}: h5py reads the two files alike")
    found = first_difference(
        state(mine, spec["metres"], spec["pixels"], spec["reads"],
              spec["looks"]),
        state(twin, spec["metres"], spec["pixels"], spec["reads"],
              spec["looks"]))
    if found:
        failures.append(f"{label}: the Python app reads them differently: "
                        f"{found}")
    else:
        print(f"{label}: the Python app opens it and reads it as its own")
    a, b = ts.describe_file(mine), ts.describe_file(twin)
    bytes_a, bytes_b = a.pop("bytes"), b.pop("bytes")
    if a != b:
        failures.append(f"{label}: describe_file {a} != {b}")
    else:
        print(f"{label}: describe_file alike ({bytes_a} bytes from C++, "
              f"{bytes_b} from Python)")
    if validate is None:
        failures.append(f"{label}: MIC's validator could not be found")
        return
    try:
        summary = validate(str(mine))
    except ValueError as exc:
        failures.append(f"{label}: MIC refuses it: {exc}")
        return
    if summary != validate(str(twin)):
        failures.append(f"{label}: MIC says other things of the two")
    print(f"{label}: MIC's validate_h5 passes: classes "
          f"{summary['classes']}, counts {json.dumps(summary['counts'])}")


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    kept = Path(sys.argv[1])
    validate = mic_validator()
    work = Path(tempfile.mkdtemp(prefix="geolabeller_training_set_check_"))
    failures = []
    try:
        cases = json.loads((oracle.OUT / "cases.json").read_text(
            encoding="utf-8"))
        for name, spec in FILES.items():
            mine = kept / name
            if not mine.is_file():
                failures.append(f"{name}: the C++ tests left no such file "
                                f"in {kept}")
                continue
            ops = cases[spec["case"]]["ops"]
            twin = work / f"twin_{name}"
            if spec["start"] is None:
                with oracle.fixed_time(), ts.TrainingSet(
                        twin, spec["metres"], spec["pixels"]) as tset:
                    oracle.run_ops(tset, ops)
            else:
                shutil.copyfile(spec["start"], twin)
                with ts.TrainingSet(twin, spec["metres"],
                                    spec["pixels"]) as tset:
                    oracle.run_ops(tset, ops)
            copy = work / f"cpp_{name}"
            shutil.copyfile(mine, copy)
            compare(name, copy, twin, failures, spec, validate)
            # 5: the Python app appends to both.
            results = []
            for path in (copy, twin):
                with ts.TrainingSet(path, spec["metres"],
                                    spec["pixels"]) as tset:
                    results.append(oracle.run_ops(tset, MORE_OPS))
            if results[0] != results[1]:
                failures.append(f"{name}: the Python append returned "
                                f"{results[0]} and {results[1]}")
            more = dict(spec, reads=spec["reads"] + [[0, 2, 1]],
                        looks=spec["looks"] + [0, 2])
            compare(f"{name} + a Python append", copy, twin, failures, more,
                    validate)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print(json.dumps({"files": list(FILES), "failures": failures}, indent=1))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
