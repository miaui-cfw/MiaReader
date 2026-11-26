#!/usr/bin/env python3
"""
@file event_art.py
@brief Turn a picture into a built-in gamebook event picture (death, victory): writes
       <picture>.h next to it, the block to paste into src/event_art.h, and <picture>.json,
       the same drawing as a book's "art" code.

The picture goes through eVenture's art_convert.py, the same four-tone tracer authors use,
so a built-in event looks like any book's vector art. Event pictures are always 240x160.
art_studio.py does the same with a live preview. Run it with eVenture's Python (cyoa_env:
OpenCV + pypdfium2):
  ../eVenture/cyoa_env/bin/python tools/event_art.py death picture.png [--crop x0,y0,x1[,y1]]
      [--blur 0.5] [--gamma 1.0] [--budget 12000] [--preview DIR]
"""
from __future__ import annotations

import argparse
import ctypes
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EVENT_W, EVENT_H = 240, 160  # src/events.h EVENT_ART_W x EVENT_ART_H
OUTCOMES = ("death", "victory")


def header_block(outcome: str, cmd: str, source: str) -> str:
    """
    @brief One src/event_art.h entry: { EVENT_<OUTCOME>, chunks }.
    @param outcome "death" or "victory".
    @param cmd     The vecart command string (traced at 240x160).
    @param source  Where it comes from, for the comment above it.
    @return The block, ready to paste among the others.
    """
    lines = [f"/* {outcome}: {source} */", f"{{ EVENT_{outcome.upper()}, (const char *const[]){{"]
    lines += [f'    "{cmd[i:i + 100]}",' for i in range(0, len(cmd), 100)]  # ISO C caps literals at 4095
    lines.append("    NULL } },")
    return "\n".join(lines) + "\n"


def book_art(cmd: str, w: int, h: int) -> str:
    """
    @brief The same drawing as a gamebook node's "art" (JSON), for a book's event or story node.
    @return A JSON object: {"w", "h", "invert", "cmd"} (invert: a tonal picture).
    """
    return json.dumps({"w": w, "h": h, "invert": True, "cmd": cmd}, ensure_ascii=False) + "\n"


def convert(lib: ctypes.CDLL, png: Path, size: tuple[int, int], crop: tuple[float, ...], blur: float,
            gamma: float, budget: int) -> tuple[str, object, object, object]:
    """
    @brief One picture through art_convert's steps (tone map, layers, trace, fit the budget).
    @param crop x0, y0, x1[, y1] of the picture: with y1 the crop is squeezed / stretched into the canvas.
    @param gamma > 1 darkens the mid greys.
    @return (command string, crop, exact target, drawn).
    """
    import cv2
    import numpy as np
    sys.path.insert(0, str(ROOT.parent / "eVenture"))
    import art_convert as ac
    ac.CANVAS_W, ac.CANVAS_H = size
    gray = cv2.imread(str(png), cv2.IMREAD_GRAYSCALE)
    piece = ac.crop_43(gray, *crop)
    tone = ac.tone_map(piece, blur) ** gamma
    layers = [(ac.clean((tone < th).astype(np.uint8), 6), pat) for th, pat in ac.LAYERS]
    target = ac.target_indices(lib, layers)
    eps = 0.6
    while True:
        cmd = ac.encode(layers, eps, eps * eps * 2)
        if len(cmd) <= budget or eps > 6:
            return cmd, piece, target, ac.vecart(lib, cmd)
        eps *= 1.15


def main() -> None:
    """@brief Entry point: write <picture>.h and <picture>.json (and a preview)."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[2])
    ap.add_argument("outcome", choices=OUTCOMES)
    ap.add_argument("picture", type=Path)
    ap.add_argument("--crop", default="0,0,1", help="x0,y0,x1[,y1] as fractions of the picture")
    ap.add_argument("--blur", type=float, default=0.5)
    ap.add_argument("--gamma", type=float, default=1.0)
    ap.add_argument("--budget", type=int, default=12000, help="Bytes of the command string at most")
    ap.add_argument("--preview", type=Path, help="Folder for a side-by-side PNG preview")
    args = ap.parse_args()
    crop = tuple(float(v) for v in args.crop.split(","))
    if len(crop) not in (3, 4):
        ap.error("--crop needs 3 or 4 values")
    subprocess.run(["make", "-s", "-C", str(ROOT), "build/libmiaview.so"], check=True)
    lib = ctypes.CDLL(str(ROOT / "build" / "libmiaview.so"))
    lib.vecart_draw.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_void_p]
    cmd, piece, target, drawn = convert(lib, args.picture, (EVENT_W, EVENT_H), crop, args.blur, args.gamma,
                                        args.budget)
    pic = args.picture
    pic.with_suffix(".h").write_text(header_block(args.outcome, cmd, pic.name), encoding="utf-8")
    pic.with_suffix(".json").write_text(book_art(cmd, EVENT_W, EVENT_H), encoding="utf-8")
    print(f"{args.outcome}: {EVENT_W}x{EVENT_H}, {len(cmd)} bytes, {float((drawn == target).mean()):.1%} of the "
          f"exact trace -> {pic.with_suffix('.h').name}, {pic.with_suffix('.json').name}")
    if args.preview:
        import art_convert as ac
        args.preview.mkdir(parents=True, exist_ok=True)
        ac.preview(piece, target, drawn, args.preview / f"{pic.stem}.png")


if __name__ == "__main__":
    main()
