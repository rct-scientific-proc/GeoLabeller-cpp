"""Expected results for the C++ head (learn/head.h) and its training loop
(learn/chip_learner.h), written by PyTorch as the Python app's
app/model_review/learner.py drives it.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_learn_head_fixtures.py

It writes tests/fixtures/learn_head/. The files are committed, so a C++
test run needs no Python; run this again only when those modules change.

What it writes:
  steps.json, steps.bin   training steps of the app's head -
                          Sequential(Dropout(0.2), Linear(512, classes)),
                          CrossEntropyLoss(weight=...), Adam(lr=1e-3,
                          weight_decay=1e-4) - from given weights, on given
                          batches: the dropout's choice (read off PyTorch's
                          own dropout), the loss, the gradients and the
                          weights after each step, three steps a case
  suggest.json            Learner.suggest from given weights and features:
                          the class, the confidence, every probability
  fit.json                Learner._fit with the held-out scoring scripted:
                          the passes, steps, history, progress, the pass
                          chosen, and which pass's weights it ended with

Inputs and weights are made by formulas the C++ test repeats (whole
numbers over a power of two, exact in 32 bits). steps.bin holds 32-bit
little-endian floats; steps.json says where each array starts.
"""
import json
import math
import os
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
import torch                                                # noqa: E402

from app.model_review import learner                        # noqa: E402

OUT = CPP / "tests" / "fixtures" / "learn_head"
OUT.mkdir(parents=True, exist_ok=True)
FEATURES = 512


def formula(n, salt, scale=256.0):
    """n numbers: whole numbers over ``scale``, from a hash the C++ test
    repeats (exact in float32)."""
    i = np.arange(n, dtype=np.int64)
    v = ((i * 7919 + salt * 104729 + (i * i) % 1009) % 2003) - 1001
    return (v.astype(np.float64) / scale).astype(np.float32)


class Blob:
    def __init__(self):
        self.parts = []
        self.size = 0

    def add(self, values):
        arr = np.asarray(values, dtype="<f4").ravel()
        start = self.size
        self.parts.append(arr.tobytes())
        self.size += arr.size
        return [start, int(arr.size)]


def step_cases(blob):
    cases = []
    for name, classes, n, salt, dropout in (
            ("two classes, a full batch", 2, 64, 1, True),
            ("three classes, a short batch", 3, 17, 2, True),
            ("six classes", 6, 40, 3, True),
            ("no dropout", 4, 23, 4, False)):
        weight0 = formula(classes * FEATURES, salt, 4096.0) \
            .reshape(classes, FEATURES)
        bias0 = formula(classes, salt + 50, 512.0)
        class_weights = (1.0 + np.arange(classes, dtype=np.float64) * 0.37
                         + salt * 0.01).astype(np.float32)
        model = torch.nn.Sequential(torch.nn.Dropout(0.2),
                                    torch.nn.Linear(FEATURES, classes))
        with torch.no_grad():
            model[1].weight.copy_(torch.from_numpy(weight0))
            model[1].bias.copy_(torch.from_numpy(bias0))
        loss_fn = torch.nn.CrossEntropyLoss(
            weight=torch.from_numpy(class_weights))
        optimiser = torch.optim.Adam(model.parameters(), lr=1e-3,
                                     weight_decay=1e-4)
        dropped = {}
        model[0].register_forward_hook(
            lambda _m, _i, out: dropped.__setitem__("out", out.detach()))
        steps = []
        for k in range(3):
            x = formula(n * FEATURES, salt * 10 + k, 64.0).reshape(
                n, FEATURES)
            # Make a few features exactly zero, as ResNet's are.
            x[:, ::37] = 0.0
            y = np.array([(i * 5 + k + salt) % classes for i in range(n)],
                         dtype=np.int64)
            torch.manual_seed(1000 + k)
            if dropout:
                model.train()
            else:
                model.eval()
            optimiser.zero_grad()
            out = model(torch.from_numpy(x))
            loss = loss_fn(out, torch.from_numpy(y))
            loss.backward()
            grad_w = model[1].weight.grad.detach().numpy().copy()
            grad_b = model[1].bias.grad.detach().numpy().copy()
            optimiser.step()
            keep = (dropped["out"].numpy() != 0) | (x == 0)
            steps.append({
                "x_salt": salt * 10 + k, "labels": y.tolist(),
                "keep": (np.packbits(keep.ravel(), bitorder="little")
                         .tobytes().hex() if dropout else None),
                "loss": float(loss.item()),
                "grad_weight": blob.add(grad_w), "grad_bias": blob.add(grad_b),
                "weight": blob.add(model[1].weight.detach().numpy()),
                "bias": blob.add(model[1].bias.detach().numpy())})
        cases.append({"name": name, "classes": classes, "rows": n,
                      "weight0": blob.add(weight0), "bias0": blob.add(bias0),
                      "class_weights": class_weights.tolist(),
                      "steps": steps})
    return cases


def suggest_cases():
    cases = []
    for name, classes, n, salt in (("three", ["bar", "disc", "ignore"], 40,
                                    5),
                                   ("two", ["2", "5"], 9, 6),
                                   ("five", ["a", "b", "c", "d", "e"], 25,
                                    7)):
        c = len(classes)
        weight = formula(c * FEATURES, salt, 2048.0).reshape(c, FEATURES)
        bias = formula(c, salt + 50, 256.0)
        feats = np.abs(formula(n * FEATURES, salt * 10, 128.0)).reshape(
            n, FEATURES)
        model = torch.nn.Sequential(torch.nn.Dropout(0.2),
                                    torch.nn.Linear(FEATURES, c))
        with torch.no_grad():
            model[1].weight.copy_(torch.from_numpy(weight))
            model[1].bias.copy_(torch.from_numpy(bias))
        model.eval()

        class Store:
            def fetch(self, places, chip_size, progress, should_stop):
                out = []
                for _path, x, _y in places:
                    if int(x) % 7 == 3:
                        out.append(None)        # unreadable
                        continue
                    arr = np.zeros((64, 64, 3), np.uint8)
                    arr[..., 0] = int(x)
                    out.append(arr)
                return out

        learn = learner.Learner(64, device="cpu", backbone=learner.RESNET18,
                                store=Store())
        learn._model = model
        learn._classes = list(classes)
        learn._features_net = object()
        learn._torch_device = torch.device("cpu")

        def features(self, torch_, x, device, progress, should_stop, what):
            rows = torch_.round(x[:, 0, 0, 0] * 255).long()
            return torch_.from_numpy(feats[rows.numpy()])

        places = [("D:/a.tif", float(i), 1.0) for i in range(n)]
        with mock.patch.object(learner.Learner, "_features", features):
            out = learn.suggest(places)
        cases.append({
            "name": name, "classes": classes,
            "weight_salt": salt, "rows": n,
            "suggestions": [None if s is None else {
                "class_name": s.class_name, "confidence": s.confidence,
                "probabilities": [[k, v] for k, v in
                                  s.probabilities.items()],
                "describe": s.describe()} for s in out]})
    return cases


def fit_cases():
    cases = []
    for name, n_items, n_val, epochs, classes, script in (
            ("one step a pass, patience", 40, 12, 20, 3,
             lambda p: 1.0 / p if p <= 30 else 0.04),
            ("seven steps a pass, no gain", 416, 12, 100, 3,
             lambda p: 1.0 - 0.00005 * p),
            ("held out too few to choose", 64, 8, 20, 2,
             lambda p: 2.0 - p * 0.01),
            ("nothing held out", 88, 0, 1, 2, None),
            ("sixteen steps a pass, an early best", 1000, 40, 20, 4,
             lambda p: 0.5 if p == 3 else 0.9 + 0.001 * p),
            ("improving to the end", 200, 10, 20, 2,
             lambda p: 5.0 - 0.01 * p),
            ("a best then worse", 128, 10, 5, 3,
             lambda p: [0.9, 0.7, 0.71, 0.8, 0.69, 0.75][min(p, 5)]
             if p < 6 else 0.75 + 0.0001 * p)):
        torch.manual_seed(0)
        model = torch.nn.Sequential(torch.nn.Dropout(0.2),
                                    torch.nn.Linear(8, classes))
        items = torch.from_numpy(formula(n_items * 8, 3, 64.0)
                                 .reshape(n_items, 8))
        labels = torch.tensor([i % classes for i in range(n_items)])
        val_x = (torch.from_numpy(formula(n_val * 8, 4, 64.0)
                                  .reshape(n_val, 8)) if n_val else None)
        val_y = (torch.tensor([i % classes for i in range(n_val)])
                 if n_val else None)
        snapshots = []
        scripted = {}
        calls = [0]
        real_loss = torch.nn.CrossEntropyLoss()

        def logits(torch_, m, x, device):
            calls[0] += 1
            p = calls[0]
            snapshots.append([v.detach().clone()
                              for v in m.state_dict().values()])
            out = torch_.zeros((len(x), classes))
            # Right on the first (p mod n) rows.
            right = p % (len(x) + 1)
            for r in range(len(x)):
                said = int(val_y[r]) if r < right else \
                    (int(val_y[r]) + 1) % classes
                out[r, said] = 1.0
            scripted["last"] = out
            return out

        def loss_fn(out, target):
            if out is scripted.get("last"):
                return torch.tensor(float(script(calls[0])))
            return real_loss(out, target)

        said = []
        history = []
        learn = learner.Learner(64, device="cpu", seed=0)
        with mock.patch.object(learner, "_logits", logits):
            best_epoch, ran, step = learn._fit(
                torch, model, n_items, labels, lambda idx: items[idx],
                val_x, val_y, loss_fn, "cpu", epochs,
                lambda t, d, n: said.append([t, d, n]), lambda: False,
                history)
        final = [v.detach().clone() for v in model.state_dict().values()]
        ended_with = None
        for i, snap in enumerate(snapshots):
            if all(torch.equal(a, b) for a, b in zip(snap, final)):
                ended_with = i + 1
        cases.append({
            "name": name, "n_items": n_items, "n_val": n_val,
            "epochs": epochs, "classes": classes,
            "val_losses": ([float(np.float32(script(p)))
                            for p in range(1, ran + 1)]
                           if script else []),
            "best_epoch": best_epoch, "ran": ran, "steps": step,
            "history": [{"pass": h["pass"], "step": h["step"],
                         "val_loss": h["val_loss"], "val_acc": h["val_acc"]}
                        for h in history],
            "progress": said, "ended_with": ended_with})
    return cases


def main():
    blob = Blob()
    steps = step_cases(blob)
    (OUT / "steps.bin").write_bytes(b"".join(blob.parts))
    (OUT / "steps.json").write_text(json.dumps(
        {"features": FEATURES, "cases": steps}, indent=1) + "\n",
        encoding="utf-8")
    (OUT / "suggest.json").write_text(json.dumps(
        {"cases": suggest_cases()}, indent=1) + "\n", encoding="utf-8")
    (OUT / "fit.json").write_text(json.dumps(
        {"min_steps": learner.MIN_STEPS, "patience": learner.PATIENCE_STEPS,
         "batch": learner.BATCH, "select_from": learner.SELECT_FROM,
         "cases": fit_cases()}, indent=1) + "\n", encoding="utf-8")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
