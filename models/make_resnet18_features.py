"""The ResNet18 model file Model Review learns on: models/resnet18_features.onnx.

Run from the repository root with the Python app's environment, which has
torch and torchvision, and the onnx package on the path:

    pip install --target <folder> --no-deps onnx protobuf ml_dtypes typing_extensions
    set PYTHONPATH=<folder>

(--no-deps: the folder comes before the environment on the path, and a
numpy of its own there would be used in place of the app's.)
    ../python/.venv/Scripts/python.exe models/make_resnet18_features.py

The network is the Python app's own (app.model_review.learner._resnet18):
torchvision's ResNet18 with its ImageNet weights, the last layer taken
off, so a 64 x 64 chip gives 512 features. Every weight is rounded to half
precision and stored so; the graph widens each back to 32 bits (a Cast
straight after it), and ONNX Runtime folds those casts away when it loads
the file, so the network runs in 32 bits. Batch normalisation is kept as
its own nodes, not folded into the convolutions here, so that the file
holds exactly the rounded weights: tests/oracle/make_learn_fixtures.py
rounds the Python app's network the same way and gets the same features.

The file is committed (about 22 MB). Make it again only to change the
network; then make the learn fixtures again too, since they name the
file's SHA-256.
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

from app.model_review import learner as L                   # noqa: E402

import numpy as np                                          # noqa: E402
import onnx                                                 # noqa: E402
import torch                                                # noqa: E402
from onnx import TensorProto, helper, numpy_helper          # noqa: E402

OUT = CPP / "models" / "resnet18_features.onnx"
OPSET = 17
INPUT = "chips"            # (N, 3, 64, 64), ImageNet-normalised
OUTPUT = "features"        # (N, 512)


def rounded_network():
    """The app's network with every floating-point weight and buffer
    rounded to half precision (and kept in 32 bits)."""
    net = L._resnet18(torch)
    state = {name: (value.half().float() if value.is_floating_point() else value)
             for name, value in net.state_dict().items()}
    net.load_state_dict(state)
    net.eval()
    return net


def export(net, path):
    chips = torch.zeros(2, 3, L.INPUT_PX, L.INPUT_PX)
    torch.onnx.export(
        net, (chips,), str(path), input_names=[INPUT], output_names=[OUTPUT],
        dynamic_axes={INPUT: {0: "n"}, OUTPUT: {0: "n"}}, opset_version=OPSET,
        dynamo=False, do_constant_folding=False,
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
    net = rounded_network()
    with tempfile.TemporaryDirectory() as folder:
        plain = Path(folder) / "plain.onnx"
        export(net, plain)
        model = onnx.load(str(plain))
    kinds = sorted({node.op_type for node in model.graph.node})
    if "BatchNormalization" not in kinds:
        raise SystemExit("batch normalisation was folded into the "
                         "convolutions: the weights would not be the rounded ones")
    model = halve_initializers(model)
    model.producer_name = "GeoLabeller models/make_resnet18_features.py"
    onnx.checker.check_model(model)
    OUT.parent.mkdir(parents=True, exist_ok=True)
    onnx.save(model, str(OUT))
    data = OUT.read_bytes()
    print(f"{OUT.relative_to(CPP)}: {len(data) / 1e6:.1f} MB, "
          f"sha256 {hashlib.sha256(data).hexdigest()}")
    print("nodes:", ", ".join(kinds))


if __name__ == "__main__":
    main()
