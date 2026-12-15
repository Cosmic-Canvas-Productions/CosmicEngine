"""Reproduce the checked-in display tables using Blender 5.2's bundled Python."""
import hashlib
from pathlib import Path
import struct
import sys

import numpy as np
import PyOpenColorIO as ocio

ROOT = Path(__file__).resolve().parents[1]
CONFIG = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(sys.prefix).parent / "datafiles/colormanagement/config.ocio"
N = 97
VIEWS = ("ACES 2.0", "AgX")


def check(path, digest):
    if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError(f"Unexpected Blender 5.2 color configuration at {path}")


def reference(cpu, values):
    out = values.astype(np.float32, order="C", copy=True)
    cpu.applyRGB(out.reshape(-1, 3))
    if not np.all(np.isfinite(out)):
        raise ValueError("Non-finite reference color")
    return np.clip(out, 0, 1)


def evaluate(grid, colors):
    # Tetrahedral interpolation on the same red-fast grid as the GPU.
    point = np.log2(1 + colors * 64) * ((N - 1) / 22)
    low = np.minimum(np.floor(point).astype(np.int32), N - 2)
    fraction = point - low
    order = np.argsort(-fraction, axis=1)
    weights = np.take_along_axis(fraction, order, axis=1)
    stride = np.array([1, N, N * N])
    index = low @ stride
    rgb = grid[index].copy()
    prev = rgb.copy()
    for i in range(3):
        index += stride[order[:, i]]
        nxt = grid[index]
        rgb += (nxt - prev) * weights[:, i:i+1]
        prev = nxt
    return rgb


def chart():
    patches = np.array([[1, 1, 1], [1, 0, 0], [0, 1, 0], [0, 0, 1],
                        [0, 1, 1], [1, 0, 1], [1, 1, 0], [1, 0.32, 0.06]])
    steps = 0.18 * np.exp2((np.arange(64) - 32) / 2)
    steps[0] = 0
    return (patches[:, None, :] * steps[None, :, None]).reshape(-1, 3)


def main():
    if ocio.__version__ != "2.5.0":
        raise RuntimeError("The reference build uses OpenColorIO 2.5.0")
    check(CONFIG, "df5714c85d5afb5e9762281503a0c48a9f65dadb22d32a3aee50c454a0821f62")
    check(CONFIG.parent / "luts/AgX_Base_sRGB.cube", "02f4d185608daa67fda01a1a48529bbc1533c8afdc826cde5c78f2eb5bb1b839")
    config = ocio.Config.CreateFromFile(str(CONFIG))
    axis = (np.exp2(np.linspace(0, 22, N)) - 1) / 64
    b, g, r = np.meshgrid(axis, axis, axis, indexing="ij")
    colors = np.stack((r, g, b), axis=-1).reshape(-1, 3)
    rng = np.random.default_rng(42)
    probes = np.concatenate((chart(), np.exp2(rng.uniform(-14, 15, (100000, 3))),
                             rng.uniform(size=(100000, 3)) * np.exp2(rng.uniform(-10, 10, (100000, 1)))))
    binary = bytearray(struct.pack("<4sIII", b"CDL1", N, len(VIEWS), 0))
    patches = bytearray()
    for view in VIEWS:
        cpu = config.getProcessor("Linear Rec.709", "sRGB", view, ocio.TRANSFORM_DIR_FORWARD).getDefaultCPUProcessor()
        quantized = np.rint(reference(cpu, colors) * 1023).astype("<u4")
        packed = quantized[:, 0] | (quantized[:, 1] << 10) | (quantized[:, 2] << 20)
        binary += packed.tobytes()
        patches += np.rint(reference(cpu, chart()) * 255).astype("u1").tobytes()
        error = np.abs(evaluate(quantized / 1023., probes) - reference(cpu, probes)) * 255
        print(view, "mean / p99 / max in 8-bit codes", error.mean(), np.quantile(error, 0.99), error.max())
        if error.mean() > 0.3 or np.quantile(error, 0.99) > 2:
            raise RuntimeError("Display LUT exceeds error budget")
    (ROOT / "Engine/Renderer/Display.clut").write_bytes(binary)
    (ROOT / "Tests/DisplayReference.rgb").write_bytes(patches)


if __name__ == "__main__":
    main()
