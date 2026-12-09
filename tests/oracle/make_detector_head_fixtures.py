"""Expected results for the C++ detector head (learn/detector_head.h),
written by PyTorch as the Python app's app/detection/train.py drives it.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_detector_head_fixtures.py

It writes tests/fixtures/detector_head/. The files are committed, so a C++
test run needs no Python; run this again only when train.py changes.

What it writes:
  steps.json, steps.bin   AdamW steps of train.make_head's network with
                          train.focal_loss, from given weights, on given
                          batches, with a given dropout mask: the loss of
                          each of three steps, the gradients of the four
                          parameters and the parameters after the first
                          and the third step. A 512-input head's first
                          weight is kept at every ``sample``-th place only.
                          Also what fit_focal builds: the network's layers
                          and the AdamW it constructs.
  rules.json              class_alphas and spread, fit_focal's mean and
                          spread (of the train rows only) and its refusal
  probabilities.json      Detector.probabilities from a given head, mean
                          and spread

Inputs, weights and dropout masks are made by formulas the C++ test repeats
(whole numbers over a power of two, exact in 32 bits). steps.bin holds
32-bit little-endian floats; steps.json says where each array starts.
"""
import json
import os
import sys
import tempfile
from pathlib import Path
from unittest import mock

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
import torch                                                # noqa: E402

from app.detection import train                            # noqa: E402
from app.detection import trainingset                      # noqa: E402

OUT = CPP / "tests" / "fixtures" / "detector_head"
OUT.mkdir(parents=True, exist_ok=True)
HIDDEN = 256


def formula(n, salt, scale=256.0):
    """n numbers: whole numbers over ``scale``, from a hash the C++ test
    repeats (exact in float32)."""
    i = np.arange(n, dtype=np.int64)
    v = ((i * 7919 + salt * 104729 + (i * i) % 1009) % 2003) - 1001
    return (v.astype(np.float64) / scale).astype(np.float32)


def keep_mask(n, salt):
    """The dropout's choice of n units, about four in five kept, from the
    same hash."""
    i = np.arange(n, dtype=np.int64)
    return (((i * 7919 + salt * 104729 + (i * i) % 1009) % 2003) % 5) != 0


def floats(values):
    return [float(v) for v in np.asarray(values, np.float32).ravel()]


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


def head_weights(inputs, outputs, salt, last_scale=16384.0):
    """The formula's head: within PyTorch's own starting bounds, except
    where ``last_scale`` makes the last layer large."""
    return [formula(HIDDEN * inputs, salt, 32768.0).reshape(HIDDEN, inputs),
            formula(HIDDEN, salt + 50, 32768.0),
            formula(outputs * HIDDEN, salt + 100, last_scale)
            .reshape(outputs, HIDDEN),
            formula(outputs, salt + 150, 1024.0)]


def app_head(inputs, outputs, weights):
    head = train.make_head(torch, inputs, outputs)
    assert [type(m).__name__ for m in head] == \
        ["Linear", "ReLU", "Dropout", "Linear"]
    assert list(head.state_dict()) == ["0.weight", "0.bias", "3.weight",
                                       "3.bias"]
    with torch.no_grad():
        for p, w in zip(head.parameters(), weights):
            p.copy_(torch.from_numpy(w))
    return head


def fixed_dropout(module, holder):
    """The dropout of ``module`` with the mask in holder["keep"], in
    PyTorch's own arithmetic (_dropout_impl: the mask divided by 1 - p,
    then multiplied in)."""
    def forward(h):
        noise = holder["keep"].to(h.dtype)
        noise.div_(1 - module.p)
        return h * noise
    module.forward = forward


def check_fixed_dropout():
    """PyTorch's own dropout equals fixed_dropout given the mask it drew."""
    torch.manual_seed(7)
    h = torch.relu(torch.from_numpy(formula(64 * HIDDEN, 9, 64.0)
                                    .reshape(64, HIDDEN)))
    real_module = torch.nn.Dropout(0.2)
    real_module.train()
    real = real_module(h)
    holder = {"keep": (real != 0) | (h == 0)}
    mine = torch.nn.Dropout(0.2)
    fixed_dropout(mine, holder)
    assert torch.equal(real, mine(h)), "fixed dropout differs from PyTorch's"


def what_fit_builds():
    """The network and the AdamW fit_focal makes, read off a run of it."""
    seen = {}
    real = torch.optim.AdamW

    class Recording(real):
        def __init__(self, params, *args, **kwargs):
            super().__init__(params, *args, **kwargs)
            seen["defaults"] = dict(self.defaults)

    X = formula(40 * 6, 11, 64.0).reshape(40, 6)
    y = np.arange(40) % 3
    split = np.zeros(40, np.int64)
    with mock.patch.object(torch.optim, "AdamW", Recording):
        fitted = train.fit_focal(torch, X, y, split, 3, max_epochs=1)
    head = fitted.head
    d = seen["defaults"]
    return {
        "layers": [type(m).__name__ for m in head],
        "hidden": head[0].out_features, "dropout": head[2].p,
        "inputs": head[0].in_features, "outputs": head[3].out_features,
        "state_keys": list(head.state_dict()),
        "adamw": {"lr": d["lr"], "betas": list(d["betas"]), "eps": d["eps"],
                  "weight_decay": d["weight_decay"],
                  "amsgrad": d["amsgrad"], "maximize": d["maximize"],
                  "decoupled_weight_decay": d["decoupled_weight_decay"]},
        "patience": train.PATIENCE, "gamma": train.GAMMA,
        "hn_alpha": train.HN_ALPHA, "class_beta": train.CLASS_BETA,
        "spread_floor": train.SPREAD_FLOOR,
        "splits": [trainingset.TRAIN, trainingset.VALIDATE,
                   trainingset.TEST]}


def step_cases(blob, adamw):
    cases = []
    for name, inputs, outputs, n, salt, gamma, dropout, sample, last in (
            ("the app's width: 512 inputs, the background and two classes,"
             " a full batch", 512, 3, 64, 1, 2.0, True, 61, 16384.0),
            ("a short batch, five outputs", 12, 5, 37, 2, 2.0, True, 7,
             16384.0),
            ("one row", 16, 2, 1, 3, 2.0, True, 7, 16384.0),
            ("gamma nought: the alpha-weighted cross-entropy", 20, 4, 30, 4,
             0.0, True, 7, 16384.0),
            ("sure and wrong: logits in the tens", 32, 3, 48, 5, 2.0, True,
             7, 256.0),
            ("eval mode, no dropout", 10, 3, 25, 6, 2.0, False, 7,
             16384.0)):
        weights = head_weights(inputs, outputs, salt, last)
        head = app_head(inputs, outputs, weights)
        holder = {}
        if dropout:
            fixed_dropout(head[2], holder)
            head.train()
        else:
            head.eval()
        counts = [500, 37, 4, 120, 9][:outputs]
        alpha = train.class_alphas(np.array(counts))
        optimiser = torch.optim.AdamW(
            head.parameters(), lr=adamw["lr"],
            betas=tuple(adamw["betas"]), eps=adamw["eps"],
            weight_decay=adamw["weight_decay"])
        # The same steps by the single-tensor code, to show it is the one
        # the CPU runs.
        twin = app_head(inputs, outputs, weights)
        if dropout:
            fixed_dropout(twin[2], holder)
            twin.train()
        else:
            twin.eval()
        twin_opt = torch.optim.AdamW(
            twin.parameters(), lr=adamw["lr"],
            betas=tuple(adamw["betas"]), eps=adamw["eps"],
            weight_decay=adamw["weight_decay"], foreach=False)
        steps = []
        for k in range(3):
            x = formula(n * inputs, salt * 10 + k, 256.0).reshape(n, inputs)
            y = np.array([(i * 5 + k + salt) % outputs for i in range(n)],
                         dtype=np.int64)
            keep = keep_mask(n * HIDDEN, salt * 10 + k + 500) \
                .reshape(n, HIDDEN)
            holder["keep"] = torch.from_numpy(keep)
            optimiser.zero_grad()
            loss = train.focal_loss(torch, head(torch.from_numpy(x)),
                                    torch.from_numpy(y),
                                    torch.from_numpy(alpha), gamma)
            loss.backward()
            grads = [p.grad.detach().numpy().copy()
                     for p in head.parameters()]
            optimiser.step()
            twin_opt.zero_grad()
            train.focal_loss(torch, twin(torch.from_numpy(x)),
                             torch.from_numpy(y), torch.from_numpy(alpha),
                             gamma).backward()
            twin_opt.step()
            params = [p.detach().numpy().copy() for p in head.parameters()]
            for a, b in zip(params, twin.parameters()):
                assert np.array_equal(a, b.detach().numpy()), \
                    "the CPU's AdamW is not the single-tensor step"
            kept = (lambda arrays: [blob.add(a.ravel()[::sample] if i == 0
                                             else a)
                                    for i, a in enumerate(arrays)])
            steps.append({
                "x_salt": salt * 10 + k,
                "keep_salt": (salt * 10 + k + 500) if dropout else None,
                "kept": int(keep.sum()) if dropout else None,
                "labels": y.tolist(), "loss": float(loss.item()),
                "grads": kept(grads) if k in (0, 2) else None,
                "params": kept(params) if k in (0, 2) else None})
        cases.append({"name": name, "inputs": inputs, "outputs": outputs,
                      "rows": n, "salt": salt, "last_scale": last,
                      "gamma": gamma, "sample": sample,
                      "alpha": floats(alpha), "steps": steps})
    return cases


def alpha_cases():
    out = []
    for counts, kwargs in (
            ([500, 40, 7, 0], {}),
            ([0, 0, 0], {}),
            ([10], {}),
            ([], {}),
            ([3, 100, 2000], {"background": False}),
            ([0, 5], {"background": False}),
            ([], {"background": False}),
            ([120000, 1, 50000, 3000, 999, 12], {}),
            ([800, 30, 30, 30], {"hn_alpha": 0.5, "beta": 0.99}),
            (list(range(0, 2000, 150)), {}),
            (list(range(7, 700, 3)), {"background": False})):
        got = train.class_alphas(np.array(counts, np.int64), **kwargs)
        assert got.dtype == np.float32
        out.append({"counts": counts,
                    "background": kwargs.get("background", True),
                    "hn_alpha": kwargs.get("hn_alpha", train.HN_ALPHA),
                    "beta": kwargs.get("beta", train.CLASS_BETA),
                    "alphas": floats(got)})
    return out


def spread_input(kind, rows, cols, salt):
    """The spread cases' X, rebuilt by the C++ test from the same recipe."""
    X = formula(rows * cols, salt, 64.0).reshape(rows, cols)
    if kind == "resnet":
        # After a ReLU: many noughts; every fourth column a tiny spread,
        # every seventh nought throughout, column 5 one value.
        X = np.maximum(X, np.float32(0))
        X[:, ::4] = X[:, ::4] / np.float32(4096)
        X[:, ::7] = 0
        X[:, 5] = np.float32(0.75)
    elif kind == "large":
        # Big whole numbers: their 32-bit running sum rounds, so only
        # numpy's order of summing gives numpy's result.
        X = (formula(rows * cols, salt, 1.0 / 16.0) + np.float32(131072)) \
            .reshape(rows, cols)
    elif kind == "constant":
        X = np.full((rows, cols), np.float32(2.5))
    elif kind == "mostly":
        # Most columns one value, the median spread nought: the floor is
        # the varying columns' (2026-12-09; it was nought).
        X[:, 3:] = np.float32(0)
    return np.ascontiguousarray(X, np.float32)


def spread_cases():
    out = []
    for name, kind, rows, cols, salt in (
            ("ResNet-like: many noughts, tiny and no spreads", "resnet",
             300, 512, 31),
            ("an odd number of columns", "plain", 40, 33, 32),
            ("two rows", "plain", 2, 8, 33),
            ("large values, rounded as they are summed", "large", 500, 16,
             34),
            ("every column one value: no spread to go by", "constant", 9,
             6, 35),
            ("most columns one value: the varying ones' floor", "mostly",
             50, 8, 36),
            ("one row", "plain", 1, 8, 37)):
        X = spread_input(kind, rows, cols, salt)
        s = train.spread(X)
        assert s.dtype == np.float32
        out.append({"name": name, "kind": kind, "rows": rows, "cols": cols,
                    "salt": salt, "std": floats(X.std(axis=0)),
                    "median": float(np.median(X.std(axis=0))),
                    "spread": floats(s)})
    return out


def fit_normalisation_case():
    """fit_focal's mean and spread: of the train rows only. The validate
    and test rows are far off, so any of them in the mean shows."""
    rows, cols = 60, 10
    X = formula(rows * cols, 21, 64.0).reshape(rows, cols)
    split = np.array([[0, 0, 0, 1, 2][i % 5] for i in range(rows)])
    X[split != trainingset.TRAIN] += np.float32(1000)
    y = np.arange(rows) % 3
    fitted = train.fit_focal(torch, X, y, split, 3, max_epochs=1)
    return {"rows": rows, "cols": cols, "salt": 21,
            "split": split.tolist(), "labels": y.tolist(), "outputs": 3,
            "offset": 1000.0, "mean": floats(fitted.mean),
            "std": floats(fitted.std)}


def refusal():
    X = formula(12 * 4, 3, 64.0).reshape(12, 4)
    try:
        train.fit_focal(torch, X, np.zeros(12, np.int64),
                        np.array([1, 2] * 6), 2, max_epochs=1)
    except ValueError as e:
        return str(e)
    raise AssertionError("fit_focal learnt from nothing")


def not_a_number():
    """fit_focal's words for a NaN or infinity in a row it learns from or
    checks on, and for a loss that was a number in no epoch (a NaN class
    weight); the C++ builds the same inputs (2026-12-09)."""
    out = []
    for name, row, value, weight in (
            ("a NaN in a train row", 4, np.nan, 1.0),
            ("an infinity in a validation row", 1, np.inf, 1.0),
            ("a test row is not looked at", 3, np.nan, 1.0),
            ("a NaN class weight: no epoch's loss a number", None, 0.0,
             np.nan)):
        X = formula(12 * 4, 3, 64.0).reshape(12, 4)
        if row is not None:
            X[row, 2] = np.float32(value)
        try:
            train.fit_focal(torch, X, np.array([0, 1] * 6),
                            np.array([0, 1, 0, 2] * 3), 2, max_epochs=2,
                            alpha=np.array([weight, 1.0], np.float32))
            text = ""
        except ValueError as e:
            text = str(e)
        out.append({"name": name, "row": row, "value": str(value),
                    "weight": str(weight), "text": text})
    return out


def probability_cases():
    out = []
    for name, inputs, outputs, n, salt in (
            ("the app's width, four outputs", 512, 4, 20, 40),
            ("seven inputs, two outputs", 7, 2, 5, 41)):
        weights = head_weights(inputs, outputs, salt, 1024.0)
        head = app_head(inputs, outputs, weights)
        mean = formula(inputs, salt + 1, 64.0)
        std = np.abs(formula(inputs, salt + 2, 256.0)) + np.float32(0.5)
        X = formula(n * inputs, salt + 3, 32.0).reshape(n, inputs)
        head.eval()             # as fit_focal and model.py leave it
        detector = train.Detector(None, ["c%d" % k for k in
                                         range(outputs - 1)],
                                  mean, std, head)
        p = detector.probabilities(torch, X)
        assert p.dtype == np.float32
        out.append({"name": name, "inputs": inputs, "outputs": outputs,
                    "rows": n, "salt": salt,
                    "probabilities": floats(p)})
    return out


def main():
    check_fixed_dropout()
    built = what_fit_builds()
    blob = Blob()
    steps = step_cases(blob, built["adamw"])
    (OUT / "steps.bin").write_bytes(b"".join(blob.parts))
    (OUT / "steps.json").write_text(json.dumps(
        {"built": built, "cases": steps}, indent=1) + "\n", encoding="utf-8")
    (OUT / "rules.json").write_text(json.dumps(
        {"class_alphas": alpha_cases(), "spread": spread_cases(),
         "fit_normalisation": fit_normalisation_case(),
         "refusal": refusal(), "not_a_number": not_a_number()}, indent=1) + "\n", encoding="utf-8")
    (OUT / "probabilities.json").write_text(json.dumps(
        {"cases": probability_cases()}, indent=1) + "\n", encoding="utf-8")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
