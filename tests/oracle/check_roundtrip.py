"""The other direction: projects the C++ program saved, read by the Python app.

    ../python/.venv/Scripts/python.exe tests/oracle/check_roundtrip.py \
        out/build/bin/Release/GeoLabeller.exe [more.geolabel ...]

For every fixture project (and any file named on the command line; older
formats are first brought to the current one by the Python app, as a user
would), the C++ program loads and saves it (--resave), then the Python app
loads that file and saves it again. The two saves must say the same thing:
the same fields in the same order with the same values, the numbers each
program derives from the georeferencing within a tolerance.

Not part of the C++ test run, because it needs the Python app. Run it when
the reading or writing changes.
"""
import json
import math
import os
import subprocess
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from app import labels as L                                 # noqa: E402

exe = str(Path(sys.argv[1]).resolve())
fixtures = CPP / "tests" / "fixtures" / "project"
work = Path(tempfile.mkdtemp(prefix="geolabeller_roundtrip_"))

DERIVED = {"geodesic_distance": 0.0015, "geodesic_width_m": 0.0015,
           "geodesic_height_m": 0.0015, "lat": 1e-10, "lon": 1e-10}


def differences(mine, theirs, at="", key=""):
    if isinstance(mine, dict) and isinstance(theirs, dict):
        if list(mine) != list(theirs):
            yield f"{at}: fields {list(mine)} != {list(theirs)}"
        for k in mine:
            if k in theirs:
                yield from differences(mine[k], theirs[k], f"{at}/{k}", k)
    elif isinstance(mine, list) and isinstance(theirs, list):
        if len(mine) != len(theirs):
            yield f"{at}: {len(mine)} items != {len(theirs)}"
            return
        for i, (a, b) in enumerate(zip(mine, theirs)):
            yield from differences(a, b, f"{at}/{i}", key)
    elif (isinstance(mine, (int, float)) and isinstance(theirs, (int, float))
          and not isinstance(mine, bool) and not isinstance(theirs, bool)):
        tolerance = DERIVED.get(key, 0.0)
        if key in ("pixel_x", "pixel_y"):
            tolerance = 1e-12 * max(1.0, abs(theirs))
        if not (mine == theirs or math.isclose(mine, theirs, rel_tol=0.0,
                                               abs_tol=tolerance)):
            yield f"{at}: {mine!r} != {theirs!r}"
    elif mine != theirs:
        yield f"{at}: {mine!r} != {theirs!r}"


sources = sorted((fixtures / "written").glob("*.geolabel"))
sources += [fixtures / "combined.geolabel"]
sources += sorted(p for p in (fixtures / "tolerant").glob("*.json")
                  if not p.name.endswith(".expected.json"))
sources += [Path(p) for p in sys.argv[2:]]

failures = 0
for number, source in enumerate(sources):
    data = json.loads(source.read_text(encoding="utf-8"))
    current = source
    if data.get("version") not in ("5.3", "5.4"):
        # An older format: the Python app brings it up to date first.
        current = work / f"{number}_current.geolabel"
        L.LabelProject.load(source).save(current)
    from_cpp = work / f"{number}_cpp.geolabel"
    run = subprocess.run([exe, "--resave", str(current), str(from_cpp)],
                         capture_output=True)
    if run.returncode != 0:
        failures += 1
        print(f"FAILED {source.name}: {run.stderr.decode(errors='replace')}")
        continue
    from_python = work / f"{number}_python.geolabel"
    L.LabelProject.load(from_cpp).save(from_python)
    mine = json.loads(from_cpp.read_text(encoding="utf-8"))
    theirs = json.loads(from_python.read_text(encoding="utf-8"))
    found = list(differences(mine, theirs))
    labels = sum(len(i["labels"]) for i in theirs.get("images", []))
    if found:
        failures += 1
        print(f"DIFFERENT {source.name}:")
        for line in found[:12]:
            print("   ", line)
    else:
        same_bytes = from_cpp.read_bytes() == from_python.read_bytes()
        print(f"ok  {source.name}: {len(theirs.get('images', []))} images, "
              f"{labels} labels"
              + (", identical bytes" if same_bytes else ""))

print(f"{len(sources)} projects, {failures} failures")
sys.exit(1 if failures else 0)
