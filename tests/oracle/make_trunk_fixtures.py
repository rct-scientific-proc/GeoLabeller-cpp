"""Expected ResNet18 cells for learn::Trunk, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_trunk_fixtures.py

It writes tests/fixtures/trunk/: one <name>.f32 a case (the cells, rows x
columns x 512 little-endian 32-bit floats) and cases.json (what each holds).
Each case's picture is made by picture() below, which the C++ test makes
again (test_trunk.cpp, picture()); cases.json keeps the SHA-256 of its
bytes, so the two cannot drift apart unseen.

The cells come from the Python app's own Find Objects code,
app.detection.features.feature_map on load_trunk's network - ImageNet's
weights rounded to half precision, as models/make_resnet18_trunk.py stores
them. The C++ cells must come within 1e-4 (PLAN-FIND-OBJECTS.md, decision
2). Run it again when models/resnet18_trunk.onnx is made again: cases.json
names the model's SHA-256, and the C++ test refuses a model it was not
written for.
"""
import hashlib
import json
import os
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
import torch                                                # noqa: E402

from app.detection import features as F                     # noqa: E402

OUT = CPP / "tests" / "fixtures" / "trunk"
MODEL = CPP / "models" / "resnet18_trunk.onnx"

# name: (width, height, seed, tile, margin, what it checks)
CASES = {
    "chip": (64, 64, 1, F.CELL * 64, 128,
             "one 64 px chip: 2 x 2 cells (Model Review's features average them)"),
    "whole_cells": (96, 64, 2, F.CELL * 64, 128,
                    "a picture of whole cells, run as it is (Trunk::cells)"),
    "odd": (100, 70, 3, F.CELL * 64, 128,
            "the bottom and right mirrored out to whole cells"),
    "sliver": (40, 5, 4, F.CELL * 64, 128,
               "mirrored past the picture more than once (5 rows to 32)"),
    "tiled": (300, 170, 5, 128, 64,
              "small tiles with a margin, both ways"),
    "seam": (2200, 64, 6, 2048, 128,
             "the app's own tile and margin, across a seam at 2048 px"),
}


def picture(width: int, height: int, seed: int) -> np.ndarray:
    """(height, width, 3) uint8: a ramp that wraps (sharp edges), hashed
    noise and a few bright discs - integer arithmetic only, so C++ makes
    the same bytes."""
    y, x, c = np.meshgrid(np.arange(height, dtype=np.uint64),
                          np.arange(width, dtype=np.uint64),
                          np.arange(3, dtype=np.uint64), indexing="ij")
    s = np.uint64(seed)
    mask = np.uint64(0xFFFFFFFF)
    ramp = (x * (np.uint64(3) + s) + y * (np.uint64(5) + np.uint64(2) * s)
            + c * np.uint64(60)) % np.uint64(256)
    h = ((x * np.uint64(73856093)) & mask) ^ ((y * np.uint64(19349663)) & mask) \
        ^ ((c * np.uint64(83492791)) & mask) ^ ((s * np.uint64(2654435761)) & mask)
    noise = (h >> np.uint64(13)) & np.uint64(63)
    value = ramp // np.uint64(2) + noise
    for k in range(3):
        cx = (seed * 37 + k * 53) % max(1, width)
        cy = (seed * 29 + k * 41) % max(1, height)
        r = 3 + 2 * k
        dx = x.astype(np.int64) - cx
        dy = y.astype(np.int64) - cy
        value = np.where(dx * dx + dy * dy < r * r, np.uint64(230 - 30 * k),
                         value)
    return np.minimum(value, np.uint64(255)).astype(np.uint8)


def main():
    if F.NETWORK != "resnet18-imagenet-fp16":
        raise SystemExit(f"the Python app's network is {F.NETWORK}")
    trunk = F.load_trunk(torch)
    OUT.mkdir(parents=True, exist_ok=True)
    cases = {}
    for name, (width, height, seed, tile, margin, what) in CASES.items():
        rgb = picture(width, height, seed)
        cells = F.feature_map(torch, trunk, rgb, tile=tile, margin=margin)
        (OUT / f"{name}.f32").write_bytes(
            np.ascontiguousarray(cells, "<f4").tobytes())
        cases[name] = {
            "width": width, "height": height, "seed": seed,
            "tile": tile, "margin": margin, "what": what,
            "rows": int(cells.shape[0]), "columns": int(cells.shape[1]),
            "picture_sha256": hashlib.sha256(rgb.tobytes()).hexdigest(),
            "largest": float(np.abs(cells).max()),
        }
    # Every byte of every channel made ready as feature_map makes it, in
    # numpy's own 32-bit arithmetic: the C++ must give the same bits.
    mean = np.array(F.IMAGENET_MEAN, np.float32) * 255.0
    std = np.array(F.IMAGENET_STD, np.float32) * 255.0
    every = np.repeat(np.arange(256, dtype=np.uint8)[:, None], 3, axis=1)
    normalised = (every.astype(np.float32) - mean) / std
    assert normalised.dtype == np.float32
    summary = {
        "normalised": [[float(v) for v in row] for row in normalised],
        "features": F.FEATURES,
        "cell": F.CELL,
        "network": F.NETWORK,
        "imagenet_mean": list(F.IMAGENET_MEAN),
        "imagenet_std": list(F.IMAGENET_STD),
        "model_sha256": hashlib.sha256(MODEL.read_bytes()).hexdigest(),
        "torch": torch.__version__,
        "cases": cases,
    }
    (OUT / "cases.json").write_text(json.dumps(summary, indent=1) + "\n",
                                    encoding="utf-8")
    print(json.dumps(summary, indent=1))


if __name__ == "__main__":
    main()
