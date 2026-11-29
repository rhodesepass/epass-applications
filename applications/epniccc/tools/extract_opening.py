"""Extract an indexed reel or polygon cadence from a lossless Hatari capture.

Party disk SHA256 471809970706d0250fe445f8342f4f0b3d68d58705e3323bb2866588c72f8b39.
Hatari 2.6.1, EmuTOS 1.3 US 512K, STE/2 MiB, fast boot, borders off,
no frameskip, PNG AVI. Each output record holds a frame for N PAL fields.
Select the first inclusive and last exclusive fields for the particular boot.
The reference captures used 1585:2936 for the opening, 3437:16037 for polygon
frames 2..1798, and 16034:23750 for the credits (three emulator runs).
"""

import argparse
import gzip
import io
import mmap
import re
import struct
import numpy as np
from PIL import Image


def encode(png):
    image = Image.open(io.BytesIO(png)).convert("RGB")
    if image.size != (640, 400):
        raise ValueError(f"unexpected Hatari capture size {image.size}")
    image = image.resize((320, 200), Image.Resampling.NEAREST)
    rgb = np.asarray(image, dtype=np.uint16)
    pixels = (rgb[:,:,0] >> 3) << 11 | (rgb[:,:,1] >> 2) << 5 | rgb[:,:,2] >> 3
    return pixels.astype("<u2").reshape(25, 8, 40, 8).transpose(0, 2, 1, 3).reshape(1000, 64)


def runs(source, first, end_field):
    previous = None
    duration = 0
    for field, match in enumerate(re.finditer(b"\x89PNG\r\n\x1a\n", source)):
        if field < first:
            continue
        if field == end_field:
            break
        start = match.start()
        end = source.find(b"IEND", start)
        frame = source[start:end+8]
        if previous is not None and frame != previous:
            yield previous, duration
            duration = 0
        previous = frame
        duration += 1
    else:
        raise ValueError("incomplete opening")
    yield previous, duration


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("avi")
    parser.add_argument("output")
    parser.add_argument("first", type=int)
    parser.add_argument("end", type=int)
    parser.add_argument("--cadence", action="store_true")
    args = parser.parse_args()
    with open(args.avi, "rb") as stream, open(args.output, "wb") as dest:
        with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as source:
            frames = runs(source, args.first, args.end)
            if args.cadence:
                holds = [11, 11, *(duration for _, duration in frames), 2]
                if len(holds) != 1800:
                    raise ValueError("polygon sequence is incomplete")
                dest.write(bytes(holds))
            else:
                with gzip.GzipFile(filename="", fileobj=dest, mode="wb", mtime=0,
                                   compresslevel=6) as output:
                    output.write(b"EPR2")
                    previous = np.zeros((1000, 64), dtype="<u2")
                    for frame, duration in frames:
                        tiles = encode(frame)
                        changed = np.flatnonzero((tiles != previous).any(axis=1)).astype("<u2")
                        output.write(struct.pack("<HH", duration, len(changed)))
                        output.write(changed.tobytes())
                        output.write(tiles[changed].tobytes())
                        previous = tiles
