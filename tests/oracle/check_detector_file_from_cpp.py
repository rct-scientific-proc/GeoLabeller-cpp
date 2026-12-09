"""The other way round: detector files the C++ port wrote, read by the
Python app's app/detection/model.py.

From the repository root, in Git Bash:

    GEOLABELLER_DETECTOR_FILE_KEEP=<folder> \
        out/build/bin/RelWithDebInfo/geolabeller_tests.exe "[detector_file]"
    ../python/.venv/Scripts/python.exe \
        tests/oracle/check_detector_file_from_cpp.py <folder>

(cmd: ``set GEOLABELLER_DETECTOR_FILE_KEEP=<folder>`` first.) The C++ tests
leave three files in the folder, and cpp_expected.json saying what each
holds as the C++ port read it back:

  cpp_resaved.h5   python_full.h5 read by the C++ port and saved again
  cpp_made.h5      a detector made in C++ from nothing: four classes, three
                   of them past ASCII, a second look of two views, scores
                   worked in C++
  cpp_plain.h5     no second look and no scores, the figures empty, a
                   format 1 check given

For each, the Python app loads it (model.load) and the oracle's
describe_model says what it holds - every field, each array's SHA-256 -
and what its heads give the rows the C++ port gave its own: the fields the
same, the probabilities within 1e-5. h5py reads the file's mark, format,
creator ("GeoLabeller Slim <version>") and network. Then the Python app
saves the model again and loads that: the same once more.

Prints one line per check and the largest difference; exits 1 when
anything differs.
"""
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import make_detection_fixtures as oracle                    # noqa: E402

h5py = oracle.h5py
np = oracle.np
torch = oracle.torch
M = oracle.M
from app.detection.features import NETWORK                  # noqa: E402

FIELDS = ["classes", "metres", "pixels", "report", "settings", "signature",
          "check", "counts", "trained_at", "scores", "training_set"]


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    folder = Path(sys.argv[1])
    sidecar = json.loads((folder / "cpp_expected.json").read_text("utf-8"))
    failures = 0
    largest = 0.0

    def check(ok, what):
        nonlocal failures
        print(("ok    " if ok else "FAIL  ") + what)
        if not ok:
            failures += 1

    def compare(name, got, want):
        nonlocal largest
        for field in FIELDS:
            check(got[field] == want[field], f"{name}: {field}")
        check(got["detector"] == want["detector"],
              f"{name}: the detector's arrays (shapes, SHA-256)")
        diff = float(np.max(np.abs(np.asarray(got["probabilities"]) -
                                   np.asarray(want["probabilities"]))))
        largest = max(largest, diff)
        check(diff <= 1e-5, f"{name}: the detector's probabilities "
                            f"(largest difference {diff:.3g})")
        check(("namer" in got) == ("namer" in want),
              f"{name}: a second look or not")
        if "namer" in got and "namer" in want:
            for field in ("classes", "views", "net_px", "head"):
                check(got["namer"][field] == want["namer"][field],
                      f"{name}: the second look's {field}")
            diff = float(np.max(np.abs(
                np.asarray(got["namer"]["probabilities"]) -
                np.asarray(want["namer"]["probabilities"]))))
            largest = max(largest, diff)
            check(diff <= 1e-5, f"{name}: the second look's probabilities "
                                f"(largest difference {diff:.3g})")

    for name, want in sidecar["files"].items():
        path = folder / name
        X = np.asarray(want["X"], np.float32).reshape(want["rows"], -1)
        try:
            model = M.load(torch, path)
        except Exception as exc:  # noqa: BLE001 - reported
            check(False, f"{name}: model.load ({type(exc).__name__}: {exc})")
            continue
        check(True, f"{name}: model.load")
        compare(name, oracle.describe_model(model, X), want)
        with h5py.File(path, "r") as f:
            check(f.attrs["mark"] == M.MARK, f"{name}: mark")
            check(int(f.attrs["format"]) == M.FORMAT, f"{name}: format")
            check(f.attrs["creator"] == sidecar["creator"],
                  f"{name}: creator {f.attrs['creator']!r}")
            check(f.attrs["network"] == sidecar["network"] == NETWORK,
                  f"{name}: network {f.attrs['network']!r}")
        # Saved again by the Python app: the same once more.
        with tempfile.TemporaryDirectory() as work:
            again = Path(work) / name
            M.save(torch, model, again)
            compare(name + " saved by Python",
                    oracle.describe_model(M.load(torch, again), X), want)
    print(f"largest difference in probabilities: {largest:.3g}")
    print("all the same" if not failures else f"{failures} differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
