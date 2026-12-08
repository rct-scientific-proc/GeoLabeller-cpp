"""The other way round: files the C++ export wrote, read by h5py and the
Python app, and appended to by the Python app's writer.

    set GEOLABELLER_H5_KEEP=<folder>
    out/build/bin/RelWithDebInfo/geolabeller_tests.exe "[h5]"
    ../python/.venv/Scripts/python.exe tests/oracle/check_h5_from_cpp.py <folder>

The C++ test leaves a copy of every file it wrote in the folder (one per
export case, named after it). Here each export case is run again in Python
(make_h5_export_fixtures.py's own cases and seeds), and for every case both
files are:

  1. described through h5py - types, layout, filters, fill values, every
     value - and the two descriptions compared;
  2. read with the Python app's read_settings;
  3. appended to by the Python app's H5ExportWorker with one more export
     (an example with a mask, a rating and a heading, and a grid of hard
     negatives) in the file's own settings and classes - and the two
     results compared again.

Prints one line per case and a summary; exits 1 when anything differs.
"""
import json
import shutil
import sys
import tempfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))

import make_h5_export_fixtures as oracle                    # noqa: E402
import numpy as np                                          # noqa: E402
import h5py                                                 # noqa: E402
from app import h5_export as h5e                            # noqa: E402

APPEND = [oracle.basic(
    "gray8.tif",
    [oracle.lab(900, 21.0, 19.0, "ship", "appended", 4, 0.75, 12.5,
                masks=[oracle.mask("late", 16, 14, 10, 10, [(2, 2, 8, 8)])])],
    [{"id": 900}], location="appended here")]


def append(path):
    """One more export onto ``path`` by the Python writer, in the file's
    own settings and classes; the error, if it refused."""
    settings = h5e.read_settings(str(path))
    if settings is None or settings.get("refusal"):
        return "no append: " + ("not a dataset" if settings is None
                                else "refused")
    with h5py.File(path, "r") as f:
        classes = (list(f["classes"].asstr()[:]) if "classes" in f
                   else ["hard_negative"])
    if "ship" not in classes:
        classes.insert(max(0, len(classes) - 1), "ship")
    options = dict(oracle.DEFAULTS, height=settings["height"],
                   width=settings["width"], channels=settings["channels"],
                   pixel_dtype=settings["pixel_dtype"],
                   chunk=settings["chunk"],
                   compression=settings["compression"], classes=classes)
    options["negative_ratio"] = tuple(options["negative_ratio"])
    worker = h5e.H5ExportWorker(str(path), oracle.requests_of(APPEND),
                                options)
    done = []
    worker.finished.connect(lambda r, e: done.append((r, e)))
    real = np.random.default_rng
    with mock.patch("numpy.random.default_rng", lambda *a: real(11)):
        worker.process()
    (result, error), = done
    return error or None


def main():
    kept = Path(sys.argv[1])
    oracle.write_images()
    python_files = Path(tempfile.mkdtemp(prefix="geolabeller_h5_python_"))
    scratch = Path(tempfile.mkdtemp(prefix="geolabeller_h5_append_"))
    compared = appended = refused = 0
    failures = []
    for case in oracle.export_cases():
        name = case["name"]
        oracle.run_export(case)
        out_path = Path(case["out"].replace("{OUT}", oracle.DST.as_posix()))
        mine = python_files / f"{name}.h5"
        if out_path.exists():
            shutil.copyfile(out_path, mine)
        theirs = kept / f"{name}.h5"
        if mine.exists() != theirs.exists():
            failures.append(f"{name}: only one program left a file")
            continue
        if not mine.exists():
            print(f"{name}: no file from either")
            continue
        try:
            d_mine = oracle.h5_describe(mine)
        except OSError:
            d_mine = None           # not HDF5 (a junk seed, copied)
        try:
            d_theirs = oracle.h5_describe(theirs)
        except OSError:
            d_theirs = None
        if d_mine != d_theirs:
            failures.append(f"{name}: h5py reads the two files differently")
            continue
        compared += 1
        s_mine = h5e.read_settings(str(mine))
        s_theirs = h5e.read_settings(str(theirs))
        if s_mine != s_theirs:
            failures.append(f"{name}: read_settings {s_mine} != {s_theirs}")
            continue
        a_mine, a_theirs = scratch / f"py_{name}.h5", scratch / f"cpp_{name}.h5"
        shutil.copyfile(mine, a_mine)
        shutil.copyfile(theirs, a_theirs)
        e_mine, e_theirs = append(a_mine), append(a_theirs)
        if e_mine != e_theirs:
            failures.append(f"{name}: append {e_mine!r} != {e_theirs!r}")
            continue
        if e_mine is not None:
            refused += 1
            print(f"{name}: same file; same refusal of the append: {e_mine}")
            continue
        if oracle.h5_describe(a_mine) != oracle.h5_describe(a_theirs):
            failures.append(f"{name}: different after the Python append")
            continue
        appended += 1
        print(f"{name}: same file, same settings, same after a Python append")
    print(json.dumps({"compared": compared, "appended": appended,
                      "append_refused_alike": refused,
                      "failures": failures}, indent=1))
    shutil.rmtree(scratch, ignore_errors=True)
    shutil.rmtree(python_files, ignore_errors=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
