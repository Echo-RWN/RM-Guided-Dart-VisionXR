#!/usr/bin/env python3
"""Local RTSP green-target detector prototype.

Reads RTSP frames with GStreamer appsink, detects a bright green compact blob,
tracks it frame-by-frame, and draws debug overlay.

No camera exposure/gain/white-balance settings are touched.
No frame skipping is performed: every decoded frame is processed.

Dependencies already available locally: numpy, PIL, GStreamer command line.
"""

import argparse
import csv
import math
import os
import shlex
import subprocess
import sys
import threading
import time

import numpy as np
from PIL import Image, ImageDraw

try:
    import gi
    gi.require_version("Gst", "1.0")
    from gi.repository import Gst, GLib
    GST_AVAILABLE = True
except Exception:
    Gst = None
    GLib = None
    GST_AVAILABLE = False


def parse_args():
    p = argparse.ArgumentParser(description="RTSP green target detector")
    p.add_argument("--url", default="rtsp://10.125.46.1:8554/live")
    p.add_argument("--width", type=int, default=640)
    p.add_argument("--height", type=int, default=220)

    p.add_argument("--min-green", type=int, default=35,
                   help="minimum G - max(R,B), default 35")
    p.add_argument("--min-bright", type=int, default=95,
                   help="minimum G value, default 95")
    p.add_argument("--min-area", type=int, default=2,
                   help="minimum component pixel count, default 2")
    p.add_argument("--max-area", type=int, default=40000,
                   help="maximum component pixel count, default 40000")

    p.add_argument("--close-radius", type=int, default=2,
                   help="binary morphology closing radius; 0 disables it")
    p.add_argument("--close-iters", type=int, default=1,
                   help="binary morphology closing iterations")
    p.add_argument("--cluster-dist", type=float, default=14.0,
                   help="merge nearby blobs within this pixel distance")

    p.add_argument("--gate", type=float, default=45.0,
                   help="tracking gate in pixels, default 45")
    p.add_argument("--lost-frames", type=int, default=6,
                   help="drop track after this many missed frames")
    p.add_argument("--center-prior", type=float, default=0.10,
                   help="score bonus for candidates near image center")

    p.add_argument("--display", action="store_true",
                   help="experimental live overlay window; default off")
    p.add_argument("--save-dir", default="",
                   help="optional directory to save annotated PNG frames")
    p.add_argument("--save-every", type=int, default=30,
                   help="save one annotated frame every N frames when --save-dir is set")
    p.add_argument("--max-frames", type=int, default=0,
                   help="stop after N frames; 0 means unlimited")
    p.add_argument("--csv", default="",
                   help="optional CSV output path")
    p.add_argument("--log-every", type=int, default=10,
                   help="print stats every N frames")
    return p.parse_args()


def start_source(url, width, height):
    pipeline = (
        f'rtspsrc location="{url}" latency=0 protocols=tcp ! '
        'rtph264depay ! h264parse ! avdec_h264 ! '
        'videoconvert ! '
        f'video/x-raw,format=BGR,width={width},height={height} ! '
        'fdsink fd=1 sync=false'
    )
    return subprocess.Popen(
        ["gst-launch-1.0", "-q"] + shlex.split(pipeline),
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        bufsize=0,
    )


def start_display(width, height):
    """In-process GStreamer display; avoids stdin blocking in gst-launch."""
    if not GST_AVAILABLE:
        print("display disabled: GStreamer Python bindings unavailable", file=sys.stderr)
        return None

    Gst.init(None)

    pipeline = Gst.Pipeline.new("green-detector-display")
    appsrc = Gst.ElementFactory.make("appsrc", "src")
    convert = Gst.ElementFactory.make("videoconvert", "convert")
    sink = Gst.ElementFactory.make("xvimagesink", "sink")
    if not pipeline or not appsrc or not convert or not sink:
        print("display disabled: cannot create GStreamer elements", file=sys.stderr)
        return None

    appsrc.set_property(
        "caps",
        Gst.Caps.from_string(
            f"video/x-raw,format=RGB,width={width},height={height},framerate=30/1"
        ),
    )
    appsrc.set_property("is-live", True)
    appsrc.set_property("do-timestamp", True)
    try:
        appsrc.set_property("max-bytes", 0)
    except Exception:
        pass
    sink.set_property("sync", False)

    pipeline.add(appsrc)
    pipeline.add(convert)
    pipeline.add(sink)
    if not appsrc.link(convert) or not convert.link(sink):
        print("display disabled: GStreamer link failed", file=sys.stderr)
        return None

    state = pipeline.set_state(Gst.State.PLAYING)
    if state == Gst.StateChangeReturn.FAILURE:
        print("display disabled: cannot start GStreamer pipeline", file=sys.stderr)
        pipeline.set_state(Gst.State.NULL)
        return None

    loop = GLib.MainLoop()
    threading.Thread(target=loop.run, daemon=True).start()

    return {
        "pipeline": pipeline,
        "appsrc": appsrc,
        "loop": loop,
    }


def push_display(display, rgb):
    data = rgb.tobytes()
    buf = Gst.Buffer.new_allocate(None, len(data), None)
    buf.fill(0, data)
    display["appsrc"].emit("push-buffer", buf)


def stop_display(display):
    if display is None:
        return
    try:
        display["pipeline"].set_state(Gst.State.NULL)
    except Exception:
        pass
    try:
        display["loop"].quit()
    except Exception:
        pass


def read_exact(stream, size):
    chunks = []
    remaining = size
    while remaining > 0:
        chunk = stream.read(remaining)
        if not chunk:
            return None
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def binary_dilate(mask, radius, iterations=1):
    if radius <= 0 or iterations <= 0:
        return mask
    h, w = mask.shape
    out = mask.copy()
    for _ in range(iterations):
        padded = np.pad(out, radius, mode="constant", constant_values=False)
        nxt = np.zeros_like(out)
        for dy in range(-radius, radius + 1):
            for dx in range(-radius, radius + 1):
                nxt |= padded[
                    radius + dy:radius + dy + h,
                    radius + dx:radius + dx + w,
                ]
        out = nxt
    return out


def binary_erode(mask, radius, iterations=1):
    if radius <= 0 or iterations <= 0:
        return mask
    h, w = mask.shape
    out = mask.copy()
    for _ in range(iterations):
        padded = np.pad(out, radius, mode="constant", constant_values=False)
        nxt = np.ones_like(out)
        for dy in range(-radius, radius + 1):
            for dx in range(-radius, radius + 1):
                nxt &= padded[
                    radius + dy:radius + dy + h,
                    radius + dx:radius + dx + w,
                ]
        out = nxt
    return out


def binary_close(mask, radius, iterations=1):
    if radius <= 0 or iterations <= 0:
        return mask
    return binary_erode(
        binary_dilate(mask, radius, iterations),
        radius,
        iterations,
    )


def find_components(mask, score, brightness, width, height, min_area, max_area):
    ys, xs = np.nonzero(mask)
    if len(xs) == 0:
        return []

    points = set((int(y) * width + int(x)) for y, x in zip(ys, xs))
    components = []

    while points:
        start = points.pop()
        stack = [start]
        count = 0
        sum_w = 0.0
        sum_xw = 0.0
        sum_yw = 0.0
        sum_score = 0
        peak_score = 0
        min_x = width
        max_x = 0
        min_y = height
        max_y = 0

        while stack:
            idx = stack.pop()
            y = idx // width
            x = idx - y * width

            s = int(score[y, x])
            b = int(brightness[y, x])
            w = max(0, s) * max(1, b) / 255.0

            count += 1
            sum_w += w
            sum_xw += x * w
            sum_yw += y * w
            sum_score += s
            if s > peak_score:
                peak_score = s

            if x < min_x:
                min_x = x
            if x > max_x:
                max_x = x
            if y < min_y:
                min_y = y
            if y > max_y:
                max_y = y

            for ny in (y - 1, y, y + 1):
                if ny < 0 or ny >= height:
                    continue
                row = ny * width
                for nx in (x - 1, x, x + 1):
                    if nx < 0 or nx >= width:
                        continue
                    nidx = row + nx
                    if nidx in points:
                        points.remove(nidx)
                        stack.append(nidx)

        if count < min_area or count > max_area or sum_w <= 0:
            continue

        bw = max_x - min_x + 1
        bh = max_y - min_y + 1
        cx = sum_xw / sum_w
        cy = sum_yw / sum_w
        mean_score = sum_score / count
        fill = count / max(1, bw * bh)
        aspect = max(bw, bh) / max(1, min(bw, bh))

        components.append({
            "x": min_x,
            "y": min_y,
            "w": bw,
            "h": bh,
            "area": count,
            "cx": cx,
            "cy": cy,
            "peak": peak_score,
            "mean": mean_score,
            "fill": fill,
            "aspect": aspect,
            "sum_w": sum_w,
            "sum_xw": sum_xw,
            "sum_yw": sum_yw,
            "sum_score": sum_score,
        })

    return components


def merge_components(components, cluster_dist):
    """Merge nearby components into one cluster using union-find."""
    if not components:
        return []

    n = len(components)
    parent = list(range(n))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    def union(a, b):
        ra = find(a)
        rb = find(b)
        if ra != rb:
            parent[rb] = ra

    for i in range(n):
        a = components[i]
        for j in range(i + 1, n):
            b = components[j]

            center_d = math.hypot(a["cx"] - b["cx"], a["cy"] - b["cy"])
            gap_x = max(
                0,
                a["x"] - (b["x"] + b["w"]),
                b["x"] - (a["x"] + a["w"]),
            )
            gap_y = max(
                0,
                a["y"] - (b["y"] + b["h"]),
                b["y"] - (a["y"] + b["h"]),
            )
            nearby_box = gap_x <= cluster_dist and gap_y <= cluster_dist

            if center_d <= cluster_dist or nearby_box:
                union(i, j)

    groups = {}
    for i, c in enumerate(components):
        groups.setdefault(find(i), []).append(c)

    clusters = []
    for members in groups.values():
        area = sum(c["area"] for c in members)
        sum_w = sum(c["sum_w"] for c in members)
        sum_xw = sum(c["sum_xw"] for c in members)
        sum_yw = sum(c["sum_yw"] for c in members)
        sum_score = sum(c["sum_score"] for c in members)
        if area <= 0 or sum_w <= 0:
            continue

        min_x = min(c["x"] for c in members)
        min_y = min(c["y"] for c in members)
        max_x = max(c["x"] + c["w"] for c in members)
        max_y = max(c["y"] + c["h"] for c in members)
        bw = max_x - min_x
        bh = max_y - min_y

        clusters.append({
            "x": min_x,
            "y": min_y,
            "w": bw,
            "h": bh,
            "area": area,
            "cx": sum_xw / sum_w,
            "cy": sum_yw / sum_w,
            "peak": max(c["peak"] for c in members),
            "mean": sum_score / area,
            "fill": area / max(1, bw * bh),
            "aspect": max(bw, bh) / max(1, min(bw, bh)),
            "members": len(members),
            "sum_w": sum_w,
            "sum_xw": sum_xw,
            "sum_yw": sum_yw,
            "sum_score": sum_score,
        })

    return clusters


def candidate_score(c, width, height, args, predicted, track_age):
    diag = math.hypot(width, height)
    center_dist = math.hypot(c["cx"] - width / 2.0,
                             c["cy"] - height / 2.0) / diag

    s = 0.0
    s += math.log1p(c["area"]) * 0.55
    s += c["peak"] / 50.0
    s += c["mean"] / 80.0
    s += c["fill"] * 0.8
    s -= max(0.0, c["aspect"] - 2.0) * 1.2
    s += args.center_prior * (1.0 - center_dist)

    if predicted is not None:
        px, py = predicted
        d = math.hypot(c["cx"] - px, c["cy"] - py)
        if d <= args.gate:
            s += 3.0 * (1.0 - d / args.gate)
            s += min(track_age, 20) * 0.05
        else:
            s -= 2.0

    return s


def draw_overlay(rgb, candidates, target, predicted, args, stats):
    img = Image.fromarray(rgb, "RGB")
    draw = ImageDraw.Draw(img)
    w, h = img.size

    draw.line((w // 2, 0, w // 2, h), fill=(80, 80, 255), width=1)
    draw.line((0, h // 2, w, h // 2), fill=(80, 80, 255), width=1)

    for c in candidates[:8]:
        draw.rectangle(
            (c["x"], c["y"], c["x"] + c["w"], c["y"] + c["h"]),
            outline=(255, 80, 80),
            width=1,
        )

    if predicted is not None:
        px, py = predicted
        r = int(args.gate)
        draw.rectangle(
            (px - r, py - r, px + r, py + r),
            outline=(0, 180, 255),
            width=1,
        )
        draw.line((px - 5, py, px + 5, py), fill=(0, 180, 255), width=1)
        draw.line((px, py - 5, px, py + 5), fill=(0, 180, 255), width=1)

    if target is not None:
        x = target["x"]
        y = target["y"]
        bw = target["w"]
        bh = target["h"]
        cx = target["cx"]
        cy = target["cy"]
        draw.rectangle((x, y, x + bw, y + bh), outline=(0, 255, 0), width=2)
        draw.line((cx - 8, cy, cx + 8, cy), fill=(0, 255, 0), width=2)
        draw.line((cx, cy - 8, cx, cy + 8), fill=(0, 255, 0), width=2)

    lines = [
        "frame=%d fps=%.1f detect_ms=%.2f cluster=%d raw=%d" % (
            stats["frame"], stats["fps"], stats["detect_ms"],
            stats["candidates"], stats.get("raw_candidates", 0)
        ),
        "min_green=%d min_bright=%d close=%d/%d merge=%.0f" % (
            args.min_green, args.min_bright,
            args.close_radius, args.close_iters,
            args.cluster_dist,
        ),
    ]
    if target is not None:
        lines.append(
            "cx=%.1f cy=%.1f dx=%.1f dy=%.1f area=%d score=%.2f" % (
                target["cx"], target["cy"], target["dx"], target["dy"],
                target["area"], target["score"]
            )
        )
    else:
        lines.append("target=NONE")

    y0 = 4
    for line in lines:
        draw.text((4, y0), line, fill=(255, 255, 255))
        y0 += 12

    return np.asarray(img, dtype=np.uint8)


def main():
    args = parse_args()
    frame_size = args.width * args.height * 3

    src = start_source(args.url, args.width, args.height)
    disp = None
    if args.display:
        try:
            disp = start_display(args.width, args.height)
        except Exception as e:
            print("display unavailable:", e, file=sys.stderr)
            disp = None

    if args.save_dir:
        os.makedirs(args.save_dir, exist_ok=True)

    csv_file = None
    csv_writer = None
    if args.csv:
        csv_file = open(args.csv, "w", newline="")
        csv_writer = csv.writer(csv_file)
        csv_writer.writerow([
            "frame", "fps", "detect_ms", "candidates",
            "found", "cx", "cy", "dx", "dy", "area", "score"
        ])

    track = None
    frame_count = 0
    start_time = time.time()
    last_log_time = start_time

    try:
        while True:
            if args.max_frames and frame_count >= args.max_frames:
                break

            raw = read_exact(src.stdout, frame_size)
            if raw is None:
                print("RTSP source ended", file=sys.stderr)
                break

            t0 = time.time()
            frame = np.frombuffer(raw, dtype=np.uint8).reshape(
                (args.height, args.width, 3)
            )
            b = frame[:, :, 0].astype(np.int16)
            g = frame[:, :, 1].astype(np.int16)
            r = frame[:, :, 2].astype(np.int16)

            green_score = g - np.maximum(r, b)
            raw_mask = (green_score >= args.min_green) & (g >= args.min_bright)

            mask = binary_close(
                raw_mask,
                args.close_radius,
                args.close_iters,
            )

            raw_components = find_components(
                mask, green_score, g,
                args.width, args.height,
                args.min_area, args.max_area,
            )
            components = merge_components(raw_components, args.cluster_dist)

            predicted = None
            if track is not None:
                predicted = (
                    track["cx"] + track["vx"] * 0.033,
                    track["cy"] + track["vy"] * 0.033,
                )

            scored = []
            for c in components:
                s = candidate_score(
                    c, args.width, args.height, args,
                    predicted,
                    track["age"] if track else 0,
                )
                c2 = dict(c)
                c2["score"] = s
                scored.append(c2)

            scored.sort(key=lambda c: c["score"], reverse=True)
            best = scored[0] if scored else None

            found = False
            if best is not None:
                if track is None:
                    found = True
                    track = {
                        "cx": best["cx"],
                        "cy": best["cy"],
                        "vx": 0.0,
                        "vy": 0.0,
                        "area": best["area"],
                        "age": 1,
                        "missed": 0,
                    }
                else:
                    px, py = predicted
                    d = math.hypot(best["cx"] - px, best["cy"] - py)
                    if d <= args.gate:
                        found = True
                        old_cx = track["cx"]
                        old_cy = track["cy"]
                        alpha = 0.55
                        track["cx"] = alpha * best["cx"] + (1 - alpha) * px
                        track["cy"] = alpha * best["cy"] + (1 - alpha) * py
                        track["vx"] = 0.75 * track["vx"] + 0.25 * (track["cx"] - old_cx) / 0.033
                        track["vy"] = 0.75 * track["vy"] + 0.25 * (track["cy"] - old_cy) / 0.033
                        track["area"] = best["area"]
                        track["age"] += 1
                        track["missed"] = 0
                    else:
                        track["missed"] += 1
                        if track["missed"] > args.lost_frames:
                            track = None

            target = None
            if found and track is not None:
                target = {
                    "x": best["x"],
                    "y": best["y"],
                    "w": best["w"],
                    "h": best["h"],
                    "area": best["area"],
                    "cx": track["cx"],
                    "cy": track["cy"],
                    "score": best["score"],
                    "dx": track["cx"] - args.width / 2.0,
                    "dy": track["cy"] - args.height / 2.0,
                }

            detect_ms = (time.time() - t0) * 1000.0
            frame_count += 1
            elapsed = max(1e-6, time.time() - start_time)
            fps = frame_count / elapsed

            stats = {
                "frame": frame_count,
                "fps": fps,
                "detect_ms": detect_ms,
                "candidates": len(components),
                "raw_candidates": len(raw_components),
            }

            if csv_writer is not None:
                csv_writer.writerow([
                    frame_count, "%.2f" % fps, "%.3f" % detect_ms,
                    len(components),
                    1 if target else 0,
                    "" if target is None else "%.2f" % target["cx"],
                    "" if target is None else "%.2f" % target["cy"],
                    "" if target is None else "%.2f" % target["dx"],
                    "" if target is None else "%.2f" % target["dy"],
                    "" if target is None else target["area"],
                    "" if target is None else "%.2f" % target["score"],
                ])

            now = time.time()
            if frame_count % args.log_every == 0 or now - last_log_time > 1.0:
                if target:
                    print(
                        "frame=%d fps=%.1f detect=%.2fms cand=%d "
                        "cx=%.1f cy=%.1f dx=%.1f dy=%.1f area=%d score=%.2f" % (
                            frame_count, fps, detect_ms, len(components),
                            target["cx"], target["cy"],
                            target["dx"], target["dy"],
                            target["area"], target["score"],
                        ),
                        flush=True,
                    )
                else:
                    print(
                        "frame=%d fps=%.1f detect=%.2fms cand=%d target=NONE" % (
                            frame_count, fps, detect_ms, len(components)
                        ),
                        flush=True,
                    )
                last_log_time = now

            if disp is not None or args.save_dir:
                rgb = frame[:, :, [2, 1, 0]].copy()
                overlay = draw_overlay(
                    rgb, scored, target,
                    predicted, args, stats
                )

                if args.save_dir and frame_count % args.save_every == 0:
                    path = os.path.join(
                        args.save_dir, "frame_%06d.png" % frame_count
                    )
                    Image.fromarray(overlay, "RGB").save(path)

                if disp is not None:
                    try:
                        push_display(disp, overlay)
                    except Exception as e:
                        print("display disabled:", e, file=sys.stderr)
                        stop_display(disp)
                        disp = None

    except KeyboardInterrupt:
        pass
    finally:
        try:
            src.terminate()
        except Exception:
            pass
        if disp is not None:
            stop_display(disp)
        if csv_file is not None:
            csv_file.close()


if __name__ == "__main__":
    main()
