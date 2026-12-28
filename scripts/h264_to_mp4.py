#!/usr/bin/env python3
"""Decode a raw H.264 Annex-B recording from the board into a faststart MP4.

The on-board `dart-rec` stores bare H.264 access units (no container, no
timestamps) with the detection overlays already burned into the frames by
VENC. This script decodes them with PyAV (no system ffmpeg needed) and writes
a standard MP4 with the moov atom at the front so browsers / Agents' built-in
player can stream it.

Usage:
  <dxmeteor-venv>/bin/python h264_to_mp4.py dart_001.h264 [dart_002.h264 ...]
  <dxmeteor-venv>/bin/python h264_to_mp4.py --fps 30 dart_001.h264 -o out.mp4

Output defaults to <input>.mp4 next to the input file.
"""
import argparse
from fractions import Fraction
import os
import sys

import av


def convert(src: str, dst: str, fps: float) -> None:
    # Annex-B raw H264 has no timestamps; tell demuxer the frame rate so it can
    # synthesize PTS. 30 fps matches the board's VENC configuration.
    with av.open(src, "r", format="h264") as inp:
        stream = inp.streams.video[0]
        with av.open(dst, "w", format="mp4",
                     options={"movflags": "+faststart"}) as out:
            ostream = out.add_stream("libx264", rate=Fraction(int(round(fps)), 1))
            ostream.width = stream.width
            ostream.height = stream.height
            ostream.pix_fmt = "yuv420p"

            idx = 0
            tb = Fraction(1, int(round(fps)))
            for frame in inp.decode(video=0):
                frame.pts = idx
                frame.time_base = tb
                for p in ostream.encode(frame):
                    out.mux(p)
                idx += 1
            for p in ostream.encode():
                out.mux(p)
    print(f"{src} -> {dst} ({idx} frames)")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("inputs", nargs="+", help="raw .h264 file(s)")
    ap.add_argument("-o", "--output", help="output mp4 (single input only)")
    ap.add_argument("--fps", type=float, default=30.0)
    args = ap.parse_args()

    if args.output and len(args.inputs) > 1:
        ap.error("-o is only valid with a single input")
    for src in args.inputs:
        dst = args.output or os.path.splitext(src)[0] + ".mp4"
        try:
            convert(src, dst, args.fps)
        except Exception as e:
            print(f"failed {src}: {e}", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
