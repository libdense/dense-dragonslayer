"""Renders the README screenshots (docs/screenshots/*.png) from the demo
state, headless. Needs the built canvas (make) and an OpenGL or GLES
driver; with no display, SDL's offscreen driver and GLES are used.

    python3 -I scripts/screenshots.py            all of them
    python3 -I scripts/screenshots.py setup step only those

The PNGs are written with the standard library; when Pillow is installed
they are reduced to a 128-color palette first (a third of the size, the
same look for these flat plates).
"""

from __future__ import annotations

import os
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "docs" / "screenshots"
GUI = ROOT / "build" / "bin" / "dense-dragonslayer"
# name: (demo state, --view)
SHOTS = {
    "overview": ("done", "overview"),
    "setup": ("first", "setup"),
    "step": ("done", "step"),
    "pipeline": ("done", "pipeline"),
    "rounds": ("done", "rounds"),
    "agents": ("done", "agents"),
    "local-models": ("done", "local"),
    "controls": ("done", "controls"),
    "log": ("done", "events"),
}


def read_bmp(path: Path) -> tuple[int, int, bytes]:
    """(width, height, RGB rows top-down) of a 24-bit uncompressed BMP."""
    data = path.read_bytes()
    if data[:2] != b"BM":
        raise ValueError(f"{path} is not a BMP")
    offset = struct.unpack_from("<I", data, 10)[0]
    width, height, _planes, bits, compression = struct.unpack_from("<iihhI", data, 18)
    if bits != 24 or compression != 0:
        raise ValueError(f"{path}: only 24-bit uncompressed BMP is read")
    stride = (width * 3 + 3) & ~3
    rows = []
    for y in range(abs(height)):
        src = y if height < 0 else abs(height) - 1 - y
        row = data[offset + src * stride: offset + src * stride + width * 3]
        rgb = bytearray(row)  # BMP stores blue, green, red
        rgb[0::3], rgb[2::3] = row[2::3], row[0::3]
        rows.append(bytes(rgb))
    return width, abs(height), b"".join(rows)


def write_png(path: Path, width: int, height: int, rgb: bytes) -> None:
    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    raw = b"".join(b"\x00" + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    path.write_bytes(png)


def to_png(bmp: Path, png: Path) -> None:
    try:
        from PIL import Image  # optional
    except ImportError:
        width, height, rgb = read_bmp(bmp)
        write_png(png, width, height, rgb)
        return
    image = Image.open(bmp).convert("RGB")
    image.quantize(colors=128, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).save(png, optimize=True)


def main(argv: list[str]) -> int:
    names = argv or list(SHOTS)
    unknown = [n for n in names if n not in SHOTS]
    if unknown:
        print(f"unknown screenshot {', '.join(unknown)}; known: {', '.join(SHOTS)}")
        return 2
    if not GUI.is_file():
        print("build the canvas first: make")
        return 1
    OUT.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    if not env.get("DISPLAY") and not env.get("WAYLAND_DISPLAY"):
        env.setdefault("SDL_VIDEODRIVER", "offscreen")
    with tempfile.TemporaryDirectory(prefix="ds-shots-") as tmp:
        states = {"done": Path(tmp) / "done", "first": Path(tmp) / "first"}
        demo = [sys.executable, "-I", str(ROOT / "scripts" / "demo_state.py")]
        subprocess.run(demo + [str(states["done"])], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(demo + [str(states["first"]), "--first-run"], check=True, stdout=subprocess.DEVNULL)
        for name in names:
            state, view = SHOTS[name]
            bmp = Path(tmp) / f"{name}.bmp"
            argv_gui = [str(GUI), "--state", str(states[state]), "--view", view, "--hidden", "--frames", "4",
                        "--size", "1600x900", "--screenshot", str(bmp)]
            if env.get("SDL_VIDEODRIVER") == "offscreen":
                argv_gui.append("--gles")
            subprocess.run(argv_gui, check=True, env=env, timeout=120)
            to_png(bmp, OUT / f"{name}.png")
            print(f"docs/screenshots/{name}.png")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
