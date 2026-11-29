"""Summarize EPNICCC_PROFILE records from a normal foreground playback."""

import argparse
import gzip
from pathlib import Path
import struct

import numpy as np


def face_counts(scene):
    header = struct.unpack("<4s6I", scene.read(28))
    if header[0] != b"EPS6":
        raise ValueError("expected EPS6")
    scene.seek(header[4])
    with gzip.GzipFile(fileobj=scene) as flight:
        intro, keys = struct.unpack("<HH", flight.read(4))
        for _ in range(4):
            for _ in range(flight.read(1)[0]):
                flight.read(2*flight.read(1)[0])
        counts = [-1]*intro
        for _ in range(keys):
            ticks, _, vertices, faces, colors, squares = flight.read(6)
            flight.read(colors*3+vertices*10)
            refs = sum(desc & 15 for desc in flight.read(faces))
            flight.read(refs+3*squares)
            counts.extend([faces]*ticks)
    if len(counts) != header[6]:
        raise ValueError("incomplete vector timeline")
    return np.array(counts)


def report(name, mask, records):
    fields, cpu, times = records.T
    chosen = mask[fields]
    selected = fields[chosen]
    total = int(mask.sum())
    if not len(selected):
        return
    # Include only uninterrupted windows of the selected workload in the FPS.
    outside = np.r_[0, np.cumsum(~mask)]
    adjacent = (outside[fields[1:]+1] == outside[fields[:-1]]) & chosen[1:] & chosen[:-1]
    dt = np.diff(times)[adjacent]
    fps = len(dt)*1e6/dt.sum() if len(dt) and dt.sum() else 0
    p50,p95,p99,peak = np.percentile(cpu[chosen]/1000,[50,95,99,100])
    print(f"{name}: expected={total} submitted={len(selected)} "
          f"missed={total-len(np.unique(selected))} repeated={len(selected)-len(np.unique(selected))} "
          f"fps={fps:.3f} render_ms(p50/p95/p99/max)={p50:.3f}/{p95:.3f}/{p99:.3f}/{peak:.3f} "
          f"max_commit_interval_ms={dt.max()/1000 if len(dt) else 0:.3f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--scene", type=Path, default=Path(__file__).resolve().parents[1]/"scene1.bin")
    args = parser.parse_args()
    with args.scene.open("rb") as file:
        counts = face_counts(file)
    records = np.fromfile(args.profile, "<u4").reshape(-1,3).astype(np.int64)
    if not len(records) or np.any(np.diff(records[:,0]) < 0) or records[-1,0] >= len(counts):
        raise ValueError("invalid profile fields")
    report("full flight", np.ones(len(counts),bool), records)
    report("ePASS A", counts == -1, records)
    report("Atari scene", counts >= 0, records)
    threshold = np.percentile(counts[counts>=0],90)
    report(f"complex frames (>={int(np.ceil(threshold))} faces)", counts >= threshold, records)
