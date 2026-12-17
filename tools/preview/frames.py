#!/usr/bin/env python3
"""Turn preview.exe output (raw RGB565 frames) into README images.

  python frames.py <frames.raw> <stills.txt> <out_dir>

Writes <name>.png for each still, demo.gif (the scripted session) and hero.png.
Needs: pip install pillow numpy
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

W, H = 480, 854
STEP_MS = 50
FRAME_BYTES = W * H * 2


def load(raw: Path, index: int) -> Image.Image:
    with raw.open("rb") as f:
        f.seek(index * FRAME_BYTES)
        buf = f.read(FRAME_BYTES)
    px = np.frombuffer(buf, dtype="<u2").reshape(H, W)
    r = ((px >> 11) & 0x1F).astype(np.uint16) * 255 // 31
    g = ((px >> 5) & 0x3F).astype(np.uint16) * 255 // 63
    b = (px & 0x1F).astype(np.uint16) * 255 // 31
    return Image.fromarray(np.dstack([r, g, b]).astype(np.uint8), "RGB")


def device(img: Image.Image, scale: float) -> Image.Image:
    """Put a screen inside a simple dark bezel with a soft shadow."""
    sw, sh = int(W * scale), int(H * scale)
    screen = img.resize((sw, sh), Image.LANCZOS)
    pad = int(18 * scale)
    bw, bh = sw + 2 * pad, sh + 2 * pad
    margin = int(40 * scale)
    out = Image.new("RGBA", (bw + 2 * margin, bh + 2 * margin), (0, 0, 0, 0))
    shadow = Image.new("RGBA", out.size, (0, 0, 0, 0))
    ImageDraw.Draw(shadow).rounded_rectangle(
        [margin, margin + int(12 * scale), margin + bw, margin + bh + int(12 * scale)],
        radius=int(44 * scale), fill=(0, 0, 0, 170))
    out = Image.alpha_composite(out, shadow.filter(ImageFilter.GaussianBlur(int(22 * scale))))
    d = ImageDraw.Draw(out)
    d.rounded_rectangle([margin, margin, margin + bw, margin + bh], radius=int(44 * scale),
                        fill=(38, 37, 34, 255), outline=(70, 68, 64, 255), width=max(2, int(3 * scale)))
    mask = Image.new("L", (sw, sh), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, sw - 1, sh - 1], radius=int(26 * scale), fill=255)
    out.paste(screen, (margin + pad, margin + pad), mask)
    return out


def hero(frames: list, out: Path):
    scale = 0.62
    devs = [device(f, scale) for f in frames]
    dw, dh = devs[0].size
    gap = -30
    width = len(devs) * dw + (len(devs) - 1) * gap + 80
    height = dh + 60
    bg = Image.new("RGBA", (width, height))
    top, bottom = np.array([33, 30, 27]), np.array([20, 20, 19])
    grad = np.linspace(0, 1, height)[:, None] * (bottom - top) + top
    bg = Image.fromarray(np.repeat(grad[:, None, :], width, axis=1).astype(np.uint8), "RGB").convert("RGBA")
    glow = Image.new("RGBA", bg.size, (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse([width // 2 - 420, height // 2 - 260, width // 2 + 420, height // 2 + 260],
                                 fill=(217, 119, 87, 70))
    bg = Image.alpha_composite(bg, glow.filter(ImageFilter.GaussianBlur(120)))
    x = 40
    for i, dev in enumerate(devs):
        y = 30 if i == 1 else 50
        bg.alpha_composite(dev, (x, y))
        x += dw + gap
    bg.convert("RGB").save(out, optimize=True)


def gif(raw: Path, count: int, out: Path, scale=0.6, every=2):
    size = (int(W * scale), int(H * scale))
    frames = []
    for i in range(0, count, every):
        frames.append(load(raw, i).resize(size, Image.LANCZOS))
    # One shared palette keeps colours stable and the file small.
    pal = frames[len(frames) // 2].quantize(colors=128, method=Image.MEDIANCUT)
    q = [f.quantize(palette=pal, dither=Image.Dither.NONE) for f in frames]
    q[0].save(out, save_all=True, append_images=q[1:], duration=STEP_MS * every, loop=0,
              optimize=True, disposal=1)


def main():
    raw, stills_txt, out_dir = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    out_dir.mkdir(parents=True, exist_ok=True)
    count = raw.stat().st_size // FRAME_BYTES
    stills = {}
    for line in stills_txt.read_text().split("\n"):
        if line.strip():
            idx, name = line.split()
            stills[name] = load(raw, int(idx))
            stills[name].save(out_dir / f"{name}.png", optimize=True)
    hero([stills["working"], stills["approval"], stills["approval-cjk"]], out_dir / "hero.png")
    gif(raw, count, out_dir / "demo.gif")
    for p in sorted(out_dir.iterdir()):
        print(f"{p.name:20s} {p.stat().st_size // 1024:6d} KB")


if __name__ == "__main__":
    main()
