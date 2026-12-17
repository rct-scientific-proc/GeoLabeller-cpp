"""Expected descriptions, grids and peaks for learn/places, learn/namer and
learn/scan, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_places_fixtures.py

It writes tests/fixtures/places/: cases.json and little-endian binaries
it names. Every picture is make_trunk_fixtures.picture (the C++ tests make
it again, tests/test_pictures.h), read through MemoryPicture below, which
test_pictures.h's MemoryPicture copies: the picture held whole, mirrored
past its edges. The head is a fixed softmax layer (FixedDetector), so the
C++ can be given the same one.

Everything comes from the Python app's own code (app.detection.features,
scan and classify) on load_trunk's network. Descriptions must come within
1e-4 in C++ (Ryan, 2026-12-09: by accuracy, not to the last digit); places,
reads, bytes and
the peaks of given probabilities exactly.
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
sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np                                          # noqa: E402
import torch                                                # noqa: E402

from app.detection import classify, scan                    # noqa: E402
from app.detection import features as F                     # noqa: E402
from app.detection.snippet import SnippetSpec               # noqa: E402
from make_trunk_fixtures import picture                     # noqa: E402

OUT = CPP / "tests" / "fixtures" / "places"
MODEL = CPP / "models" / "resnet18_trunk.onnx"


def mirrored(i, n):
    period = 2 * n
    j = np.mod(i, period)
    return np.where(j < n, j, period - 1 - j)


class MemoryPicture:
    """snippet.Resampled's reading, of a picture held whole."""

    def __init__(self, rgb, fx=1.0, fy=1.0):
        self.rgb = rgb
        self.out_height, self.out_width = rgb.shape[:2]
        self.fx, self.fy = fx, fy

    def read(self, x0, y0, w, h):
        ys = mirrored(np.arange(y0, y0 + h), self.out_height)
        xs = mirrored(np.arange(x0, x0 + w), self.out_width)
        return np.ascontiguousarray(self.rgb[ys][:, xs])


class FixedDetector:
    """The head as a softmax layer of given weights, in 32 bits."""

    def __init__(self, weight, bias, pixels, classes):
        self.weight, self.bias = weight, bias
        self.spec = SnippetSpec(24.0, pixels)
        self.classes = classes

    def probabilities(self, torch_, X):
        z = np.asarray(X, np.float32) @ self.weight.T + self.bias
        z = z - z.max(axis=1, keepdims=True)
        e = np.exp(z)
        return (e / e.sum(axis=1, keepdims=True)).astype(np.float32)


def write(name, array, dtype):
    data = np.ascontiguousarray(array, dtype)
    (OUT / name).write_bytes(data.tobytes())
    return {"file": name, "shape": list(data.shape)}


def main():
    if F.NETWORK != "resnet18-imagenet-fp16":
        raise SystemExit(f"the Python app's network is {F.NETWORK}")
    trunk = F.load_trunk(torch)
    OUT.mkdir(parents=True, exist_ok=True)
    cases = {"model_sha256": hashlib.sha256(MODEL.read_bytes()).hexdigest()}

    # pooled_at from given cells (written), at places inside, on edges,
    # outside, and at three sizes (100 px: 5 cells a side; 64.5; 250: 9,
    # numpy's eight running sums).
    small = picture(300, 200, 7)
    cells = F.feature_map(torch, trunk, small)
    xs = np.array([150.0, 0.0, 299.5, -30.0, 16.0, 47.25, 310.0, 123.4])
    ys = np.array([100.0, 0.0, 199.5, 20.0, -60.0, 101.75, 190.0, 64.0])
    pooled = {}
    for size in (100.0, 64.5, 250.0):
        pooled[str(size)] = write(f"pooled_{size:g}.f32",
                                  F.pooled_at(cells, size, xs, ys), "<f4")
    cases["pooled_at"] = {
        "picture": [300, 200, 7], "cells": write("cells.f32", cells, "<f4"),
        "xs": xs.tolist(), "ys": ys.tolist(), "pooled": pooled}

    # tile_cells and read_places on a picture with a black part (no data).
    rgb = picture(1000, 600, 8)
    rgb[:, 500:] = 0
    reader = MemoryPicture(rgb)
    tiles = []
    for rect in ((40.0, 30.0, 300.0, 220.0), (700.0, 100.0, 950.0, 400.0),
                 (-50.0, 450.0, 120.0, 610.0)):
        tile = F.tile_cells(torch, trunk, reader, *rect, 100, keep_rgb=True)
        entry = {"rect": list(rect), "none": tile is None}
        if tile is not None:
            entry.update({"ox": tile.ox, "oy": tile.oy,
                          "rows": int(tile.cells.shape[0]),
                          "columns": int(tile.cells.shape[1])})
            # Three cells (feature_map is checked whole by test_trunk).
            h, w = tile.cells.shape[:2]
            entry["sampled"] = [[0, 0], [h // 2, w // 2], [h - 1, w - 1]]
            entry["cells"] = write(
                f"tile_{len(tiles)}.f32",
                np.stack([tile.cells[r, c] for r, c in entry["sampled"]]),
                "<f4")
            entry["rgb_sha256"] = hashlib.sha256(tile.rgb.tobytes()).hexdigest()
        tiles.append(entry)
    cases["tile_cells"] = {"picture": [1000, 600, 8], "black_from_x": 500,
                           "size": 100, "tiles": tiles}

    rxs = np.array([100.0, 130.5, 420.0, 470.0, 260.0, 980.0, 700.0, 30.0,
                    499.0, 251.0, 333.7, 181.5])
    rys = np.array([100.0, 90.25, 300.0, 310.0, 550.0, 20.0, 300.0, 590.0,
                    10.0, 549.0, 200.75, 361.5])
    chips, described, read = F.read_places(torch, trunk, reader, rxs, rys, 100)
    cases["read_places"] = {
        "xs": rxs.tolist(), "ys": rys.tolist(), "size": 100,
        "read": [bool(r) for r in read],
        "chips_sha256": hashlib.sha256(chips.tobytes()).hexdigest(),
        "described": write("read_places.f32", described, "<f4")}

    # The second look: views, bilinear enlargement, pooled snippets.
    chips3 = np.stack([picture(100, 100, s) for s in (9, 10, 11)])
    views = classify._views(chips3, 8)
    cases["views"] = {
        "chips": [[100, 100, s] for s in (9, 10, 11)],
        "sha256": [hashlib.sha256(np.ascontiguousarray(v).tobytes()).hexdigest()
                   for v in views]}
    rng = np.random.default_rng(2209)
    planes = rng.normal(0.0, 2.0, (2, 7, 5)).astype(np.float32)
    big = torch.nn.functional.interpolate(
        torch.from_numpy(planes)[None], size=(11, 13), mode="bilinear",
        align_corners=False)[0].numpy()
    ready = ((chips3[:1].astype(np.float32)
              - np.array(F.IMAGENET_MEAN, np.float32) * 255.0)
             / (np.array(F.IMAGENET_STD, np.float32) * 255.0))
    ready = np.ascontiguousarray(ready.transpose(0, 3, 1, 2))
    net = torch.nn.functional.interpolate(
        torch.from_numpy(ready), size=(224, 224), mode="bilinear",
        align_corners=False)[0].numpy()
    cases["bilinear"] = {
        "planes": write("bilinear_in.f32", planes, "<f4"),
        "out": write("bilinear_out.f32", big, "<f4"),
        "chip_224": write("bilinear_chip.f32", net[0], "<f4")}
    described_views = classify.describe(torch, trunk, chips3[:2], 8)
    cases["describe"] = {
        "views": 8, "net_px": classify.NET_PX,
        "described": write("describe.f32", np.stack(described_views), "<f4"),
        "plain": write("pooled_plain.f32",
                       F.pooled_chips(torch, trunk, chips3), "<f4")}

    # The scan: a fixed head over the black-edged picture in 256 px tiles.
    outputs = 4
    weight = rng.normal(0.0, 0.05, (outputs, F.FEATURES)).astype(np.float32)
    bias = np.array([1.5, 0.0, -0.2, 0.1], np.float32)
    detector = FixedDetector(weight, bias, 100, ["boat", "buoy", "rock"])
    step = scan.default_step(detector.spec)
    gxs, gys, probs = scan.grid_probabilities(torch, trunk, detector, reader,
                                              step, core=256)
    found = scan.peaks(gxs, gys, probs, 0.5, 50.0)
    found_low = scan.peaks(gxs, gys, probs, 0.2, 50.0)
    picture_scaled = MemoryPicture(rgb, fx=1.25, fy=0.8)
    objects = scan.find_objects(torch, trunk, detector, None, 0.5,
                                reader=picture_scaled)
    cases["scan"] = {
        "weight": write("head_weight.f32", weight, "<f4"),
        "bias": bias.tolist(), "outputs": outputs, "pixels": 100,
        "step": step, "core": 256,
        "rects": [list(r) for r in scan.tile_rects(1000, 600, 256)],
        "xs": gxs.tolist(), "ys": gys.tolist(),
        "probs": write("grid_probs.f32", probs, "<f4"),
        "peaks": {"0.5": [list(p) for p in found],
                  "0.2": [list(p) for p in found_low]},
        "find_objects": {"fx": 1.25, "fy": 0.8, "threshold": 0.5,
                         "found": [[q.x, q.y, q.score, q.class_name,
                                    q.class_score] for q in objects]},
        "arange": {"cases": [[s / 2.0, w, s] for s, w in
                             ((100 / 6.0, 1000), (4.0, 37), (33.3, 500),
                              (7.0, 3))],
                   "values": [np.arange(s / 2.0, w, s).tolist() for s, w in
                              ((100 / 6.0, 1000), (4.0, 37), (33.3, 500),
                               (7.0, 3))]}}

    (OUT / "cases.json").write_text(json.dumps(cases, indent=1) + "\n",
                                    encoding="utf-8")
    print(f"pooled_at, {len(tiles)} tiles ({sum(t['none'] for t in tiles)} "
          f"none), {int(read.sum())}/{len(read)} places read, "
          f"{len(found)} peaks at 0.5, {len(found_low)} at 0.2, "
          f"{len(objects)} objects")


if __name__ == "__main__":
    main()
