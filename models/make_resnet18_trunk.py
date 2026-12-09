"""The ResNet18 model file GeoLabeller Slim runs: models/resnet18_trunk.onnx.

Run from the repository root with the Python app's environment, which has
torch and torchvision, and the onnx package on the path:

    pip install --target <folder> --no-deps onnx protobuf ml_dtypes typing_extensions
    set PYTHONPATH=<folder>

(--no-deps: the folder comes before the environment on the path, and a
numpy of its own there would be used in place of the app's.)
    ../python/.venv/Scripts/python.exe models/make_resnet18_trunk.py

The network is torchvision's ResNet18 with its ImageNet weights, without
its pooling and its last layer: a picture of any size (a multiple of 32
px each way) gives 512 numbers for each 32 x 32 cell of it. It is the
Python app's Find Objects trunk (app.detection.features.load_trunk), and
Model Review's network is it with the cells of a 64 px chip averaged
(app.model_review.learner._resnet18's global pooling): one file serves
both (PLAN-FIND-OBJECTS.md, decision 1).

Every weight is rounded to half precision and stored so; the graph widens
each back to 32 bits (a Cast straight after it), and ONNX Runtime folds
those casts away when it loads the file, so the network runs in 32 bits.
The Python app's Find Objects rounds its weights the same way
(features.NETWORK, "resnet18-imagenet-fp16"), so the two apps describe a
place alike. Batch normalisation is kept as its own nodes, not folded into
the convolutions here, so that the file holds exactly the rounded weights.

The file is committed (about 22 MB). Make it again only to change the
network; then make the fixtures that name its SHA-256 again too
(tests/oracle/make_learn_fixtures.py, make_trunk_fixtures.py).
"""
import hashlib
import os
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[1]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
import onnx                                                 # noqa: E402
import torch                                                # noqa: E402
from onnx import TensorProto, helper, numpy_helper          # noqa: E402

from app.detection import features as F                     # noqa: E402

OUT = CPP / "models" / "resnet18_trunk.onnx"
OPSET = 17
INPUT = "pictures"         # (N, 3, H, W), ImageNet-normalised
OUTPUT = "cells"           # (N, 512, H / 32, W / 32)


def rounded_trunk():
    """The Python app's Find Objects trunk: its weights are rounded to
    half precision already (features.load_trunk)."""
    if F.NETWORK != "resnet18-imagenet-fp16":
        raise SystemExit(f"the Python app's network is {F.NETWORK}")
    trunk = F.load_trunk(torch)
    for name, value in trunk.state_dict().items():
        if value.is_floating_point() and not torch.equal(
                value, value.half().float()):
            raise SystemExit(f"{name} is not rounded to half precision")
    return trunk


def export(net, path):
    pictures = torch.zeros(1, 3, 96, 128)
    torch.onnx.export(
        net, (pictures,), str(path), input_names=[INPUT],
        output_names=[OUTPUT],
        dynamic_axes={INPUT: {0: "n", 2: "height", 3: "width"},
                      OUTPUT: {0: "n", 2: "rows", 3: "columns"}},
        opset_version=OPSET, dynamo=False, do_constant_folding=False,
        training=torch.onnx.TrainingMode.PRESERVE)


def halve_initializers(model):
    """Each 32-bit initializer stored as 16 bits, with a Cast back to 32
    bits under its old name, so the nodes that read it are unchanged."""
    graph = model.graph
    casts = []
    kept = []
    for tensor in graph.initializer:
        if tensor.data_type != TensorProto.FLOAT:
            kept.append(tensor)
            continue
        values = numpy_helper.to_array(tensor)
        half = values.astype(np.float16)
        if not np.array_equal(half.astype(np.float32), values):
            raise SystemExit(f"{tensor.name} is not exactly half precision")
        stored = numpy_helper.from_array(half, tensor.name + "__fp16")
        kept.append(stored)
        casts.append(helper.make_node("Cast", [stored.name], [tensor.name],
                                      to=TensorProto.FLOAT,
                                      name=tensor.name + "__widen"))
    del graph.initializer[:]
    graph.initializer.extend(kept)
    nodes = casts + list(graph.node)
    del graph.node[:]
    graph.node.extend(nodes)
    return model


def main():
    net = rounded_trunk()
    with tempfile.TemporaryDirectory() as folder:
        plain = Path(folder) / "plain.onnx"
        export(net, plain)
        model = onnx.load(str(plain))
    kinds = sorted({node.op_type for node in model.graph.node})
    if "BatchNormalization" not in kinds:
        raise SystemExit("batch normalisation was folded into the "
                         "convolutions: the weights would not be the rounded ones")
    if "GlobalAveragePool" in kinds or "Gemm" in kinds:
        raise SystemExit("the pooling or the last layer is still in it")
    model = halve_initializers(model)
    model.producer_name = "GeoLabeller models/make_resnet18_trunk.py"
    onnx.checker.check_model(model)
    OUT.parent.mkdir(parents=True, exist_ok=True)
    onnx.save(model, str(OUT))
    data = OUT.read_bytes()
    print(f"{OUT.relative_to(CPP)}: {len(data) / 1e6:.1f} MB, "
          f"sha256 {hashlib.sha256(data).hexdigest()}")
    print("nodes:", ", ".join(kinds))


if __name__ == "__main__":
    main()
