"""Expected ResNet18 features for the C++ learner, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_learn_fixtures.py

It writes tests/fixtures/learn/: chips.bin (the chips, 64 x 64 pixels of
red, green, blue bytes, rows top to bottom, one after another),
features_rounded.bin and features_app.bin (512 little-endian 32-bit floats
a chip) and cases.json (what they hold). Run it again when
models/resnet18_features.onnx is made again: cases.json names the model's
SHA-256, and the C++ test refuses a model it was not written for.

Both sets of features come from the Python app's own path,
Learner._features, on its own network (learner._resnet18):

- features_rounded: with every weight rounded to half precision, as
  models/make_resnet18_features.py stores them. The C++ learner must give
  these closely: the same network, the same weights.
- features_app: the network as the Python app runs it. The C++ learner
  differs from these by what storing the weights at half precision costs;
  cases.json records how much that was when the fixture was written.
"""
import hashlib
import json
import os
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from app.model_review import learner as L                   # noqa: E402
from app.model_review.snippet_store import SnippetStore      # noqa: E402

import numpy as np                                          # noqa: E402
import torch                                                # noqa: E402

OUT = CPP / "tests" / "fixtures" / "learn"
MODEL = CPP / "models" / "resnet18_features.onnx"
PX = L.INPUT_PX


def chips():
    """Chips of the kinds a review sees, and some edges: noise, smooth
    ground, bars and discs (hulls, rocks), flat colour, saturation."""
    rng = np.random.default_rng(2126)
    out = []
    yy, xx = np.mgrid[0:PX, 0:PX].astype(np.float64)
    for _ in range(8):                                   # noise
        out.append(rng.integers(0, 256, (PX, PX, 3)))
    for k in range(4):                                   # smooth ground
        base = rng.uniform(40, 200, 3)
        slope = rng.uniform(-1.5, 1.5, (2, 3))
        out.append(base + xx[..., None] * slope[0] + yy[..., None] * slope[1])
    for k in range(4):                                   # a bar
        angle = np.pi * k / 4
        d = np.abs((xx - 32) * np.sin(angle) - (yy - 32) * np.cos(angle))
        along = np.abs((xx - 32) * np.cos(angle) + (yy - 32) * np.sin(angle))
        ground = rng.uniform(120, 220, 3)
        bar = rng.uniform(10, 80, 3)
        inside = ((d < 3 + k) & (along < 20))[..., None]
        out.append(np.where(inside, bar, ground) + rng.normal(0, 6, (PX, PX, 3)))
    for k in range(4):                                   # a disc
        cx, cy = rng.uniform(16, 48, 2)
        r = 4 + 3 * k
        inside = (((xx - cx) ** 2 + (yy - cy) ** 2) < r * r)[..., None]
        out.append(np.where(inside, rng.uniform(150, 255, 3),
                            rng.uniform(20, 90, 3)) + rng.normal(0, 4, (PX, PX, 3)))
    for colour in ((0, 0, 0), (255, 255, 255), (128, 128, 128), (255, 0, 0)):
        out.append(np.broadcast_to(np.array(colour, float), (PX, PX, 3)))
    for k in range(4):                                   # water: dim, close
        out.append(rng.normal(30 + 10 * k, 3, (PX, PX, 3)))
    for k in range(4):                                   # saturated texture
        out.append(rng.normal(128, 200, (PX, PX, 3)))
    return np.stack([np.clip(np.rint(c), 0, 255) for c in out]).astype(np.uint8)


def features(net, pixels):
    learner = L.Learner(224, device="cpu", backbone=L.RESNET18,
                        store=SnippetStore(root=Path(tempfile.mkdtemp())))
    learner._features_net = net
    x = torch.from_numpy(
        (pixels.astype(np.float32) / 255.0).transpose(0, 3, 1, 2).copy())
    return learner._features(torch, x, "cpu", lambda *a: None,
                             lambda: False, "fixture").numpy().astype(np.float32)


def main():
    pixels = chips()
    app_net = L._resnet18(torch)
    rounded_net = L._resnet18(torch)
    rounded_net.load_state_dict({
        name: (value.half().float() if value.is_floating_point() else value)
        for name, value in rounded_net.state_dict().items()})
    rounded_net.eval()
    app = features(app_net, pixels)
    rounded = features(rounded_net, pixels)

    difference = np.abs(app - rounded)
    cosine = (app * rounded).sum(1) / (np.linalg.norm(app, axis=1)
                                       * np.linalg.norm(rounded, axis=1))
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "chips.bin").write_bytes(pixels.tobytes())
    (OUT / "features_rounded.bin").write_bytes(rounded.astype("<f4").tobytes())
    (OUT / "features_app.bin").write_bytes(app.astype("<f4").tobytes())
    cases = {
        "count": int(len(pixels)),
        "px": PX,
        "features": int(app.shape[1]),
        "imagenet_mean": list(L.IMAGENET_MEAN),
        "imagenet_std": list(L.IMAGENET_STD),
        "model_sha256": hashlib.sha256(MODEL.read_bytes()).hexdigest(),
        "torch": torch.__version__,
        "half_precision_cost": {
            "max_abs": float(difference.max()),
            "mean_abs": float(difference.mean()),
            "largest_feature": float(np.abs(app).max()),
            "min_cosine": float(cosine.min()),
        },
    }
    (OUT / "cases.json").write_text(json.dumps(cases, indent=1) + "\n",
                                    encoding="utf-8")
    print(json.dumps(cases, indent=1))


if __name__ == "__main__":
    main()
