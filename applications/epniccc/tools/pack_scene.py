"""Build scene1.bin from the Atari stream, the ePASS camera and the Hatari reels.

Run on the host with Python, NumPy, SciPy, a native C compiler.
EPS6 contains the opening reel and one vector stream with the ePASS model,
keyframe holds, indexed polygons, palettes and signed Q6 vertex trajectories.
"""

import ctypes as ct
import gzip
import struct
import subprocess
import tempfile
from pathlib import Path

import json
from scipy.interpolate import LinearNDInterpolator
import numpy as np
from scipy.spatial import cKDTree

from geometry_motion import polygons, mesh

ROOT = Path(__file__).resolve().parents[1]
JOIN = 74
FLIGHT_FIELDS = 550


def display_tick(pal):
    # The R0.5 panel scans at 64 MHz / (814 * 1338), about 58.76 Hz.
    return (pal*47+20)//40


def tile_frames(file):
    assert file.read(4) == b"EPR2"
    tiles = np.zeros((1000, 64), dtype="<u2")
    while header := file.read(4):
        hold, count = struct.unpack("<HH", header)
        ids = np.frombuffer(file.read(2*count), "<u2")
        tiles[ids] = np.frombuffer(file.read(128*count), "<u2").reshape(-1, 64)
        yield tiles.reshape(25, 40, 8, 8).transpose(0, 2, 1, 3).reshape(200, 320), hold


def intermediate_dots(a, b, hold):
    yield a, 1
    old, new = np.argwhere(a), np.argwhere(b)
    if hold > 4 or not 50 < len(old) < 1800 or not 50 < len(new) < 1800:
        yield a, hold-1
        return
    tree = cKDTree(new)
    dist, ids = tree.query(old, k=2)
    back = cKDTree(old).query(new[ids[:,0]])[1]
    seed = ((back == np.arange(len(old))) & (dist[:,0] < .75*dist[:,1]) &
            (dist[:,0] < 12) & (a[tuple(old.T)] == b[tuple(new[ids[:,0]].T)]))
    guess = old
    if seed.sum() >= 5:
        # The wave and rotating grid have locally coherent velocities. Use isolated
        # mutual matches to disambiguate crossing dots in the dense regions.
        motion = new[ids[seed,0]]-old[seed]
        _, nearby = cKDTree(old[seed]).query(old,k=5)
        guess = old + np.median(motion[nearby],axis=1)
    dist, ids = tree.query(guess, k=4, distance_upper_bound=15)
    rows, cols = np.where(np.isfinite(dist))
    targets = ids[rows, cols]
    cost = dist[rows, cols] + 2*(a[tuple(old[rows].T)] != b[tuple(new[targets].T)])
    links = np.full(len(old), -1)
    taken = np.zeros(len(new), bool)
    for i in np.argsort(cost, kind="stable"):
        src, dest = rows[i], targets[i]
        if links[src] < 0 and not taken[dest]:
            links[src], taken[dest] = dest, True
    matched = links >= 0
    p, q = old[matched], new[links[matched]]
    def rgb(x):
        return np.column_stack((x >> 11, (x >> 5) & 63, x & 31)).astype(float)
    first, last = rgb(a[tuple(p.T)]), rgb(b[tuple(q.T)])
    loose_a, loose_b = old[~matched], new[~taken]
    for tick in range(1, hold):
        t = tick/hold
        xy = np.vstack((p*(1-t)+q*t, loose_a, loose_b))
        colors = np.vstack((first*(1-t)+last*t, rgb(a[tuple(loose_a.T)])*(1-t),
                            rgb(b[tuple(loose_b.T)])*t))
        base = np.floor(xy).astype(int)
        dy, dx = (xy-base).T
        light = np.zeros((*a.shape,3))
        for y,x,w in ((0,0,(1-dy)*(1-dx)), (1,0,dy*(1-dx)),
                      (0,1,(1-dy)*dx), (1,1,dy*dx)):
            iy, ix = base[:,0]+y, base[:,1]+x
            inside = (iy < a.shape[0]) & (ix < a.shape[1])
            np.add.at(light,(iy[inside],ix[inside]),(colors*w[:,None])[inside])
        r,g,blue = np.rint(np.minimum(light,(31,63,31))).astype("<u2").transpose(2,0,1)
        yield (r<<11) | (g<<5) | blue, 1


class ReelWriter:
    def __init__(self, file):
        self.file = file
        self.previous = np.zeros(64000, "<u2")
        file.write(b"EPR3")

    def write(self, frame, hold):
        frame = frame.ravel()
        changes = np.flatnonzero(frame != self.previous)
        lit = np.flatnonzero(frame)
        clear = len(lit) < len(changes)
        pos = lit if clear else changes
        values = frame[pos]
        starts = np.flatnonzero(np.r_[True, (np.diff(pos) != 1) | (values[1:] != values[:-1])]) if len(pos) else pos
        lengths = np.diff(starts, append=len(pos))
        gaps = np.diff(pos[starts], prepend=0) - np.r_[0, lengths[:-1]] if len(pos) else pos
        colors = values[starts]
        palette, indices = np.unique(colors, return_inverse=True)
        indexed = len(palette) <= 256 and len(palette)*2+len(colors) < 2*len(colors)
        self.file.write(struct.pack("<HHHB", hold, len(starts), len(palette) if indexed else 0, clear))
        for array in (lengths, gaps):
            self.file.write(array.astype("<u2").view("u1").reshape(-1,2).T.tobytes())
        if indexed:
            self.file.write(palette.tobytes() + indices.astype("u1").tobytes())
        else:
            self.file.write(colors.tobytes())
        self.previous = frame.copy()


def opening(file):
    writer = ReelWriter(file)
    fields = 0
    with gzip.open(ROOT/"opening.epo") as source:
        frames = iter(tile_frames(source))
        a, hold = next(frames)
        for b, following in frames:
            ticks = display_tick(fields+hold)-display_tick(fields)
            if ticks > 1 and fields < 1100:
                for frame, duration in intermediate_dots(a, b, ticks):
                    writer.write(frame, duration)
            else:
                writer.write(a, ticks)
            fields += hold
            a, hold = b, following
        writer.write(a, display_tick(fields+hold)-display_tick(fields))
    return display_tick(fields+hold)


def flight(file, tmp):
    dll = tmp/"reference.so"
    subprocess.run(["cc", "-O2", "-shared", "-fPIC", "niccc.c", "-lm", "-o", dll],
                   cwd=ROOT, check=True)
    lib = ct.CDLL(str(dll))
    source = ROOT/"tools/scene-atari.bin"
    if not lib.niccc_init(bytes(source)):
        raise ValueError("invalid Atari polygon stream")
    geometry = list(polygons(source))
    holds = (ROOT/"scene1.vbl").read_bytes()
    assert len(geometry) == len(holds) == lib.niccc_frame_count()
    file.write(struct.pack("<HH", display_tick(FLIGHT_FIELDS), len(holds)-JOIN))
    for glyph in json.loads((ROOT/"tools/wordmark.json").read_text()):
        file.write(bytes([len(glyph)]))
        for stroke in glyph:
            file.write(bytes([len(stroke)]) + np.rint(np.array(stroke)*10).astype("i1").tobytes())

    def vertices(faces):
        coords = np.concatenate([p for _, p in faces])
        return np.unique(coords, axis=0, return_inverse=True)
    def velocity(points, src, dest):
        motion = LinearNDInterpolator(src, dest-src)(points)
        if not np.isfinite(motion).all():
            raise ValueError("vertex outside camera mesh")
        return np.rint(motion*64).astype("<i2")
    def key(i):
        frame = np.zeros((200,256), "<u4")
        lib.niccc_draw_frame(ct.c_void_p(frame.ctypes.data),1024,i)
        return frame

    elapsed = FLIGHT_FIELDS
    pixels = key(JOIN)
    coords, ids = vertices(geometry[JOIN][0])
    incoming = np.zeros(coords.shape,"<i2")
    for i in range(JOIN,len(geometry)):
        faces, palette = geometry[i]
        target = min(i+1,len(geometry)-1)
        other, _ = geometry[target]
        next_coords, next_ids = vertices(other)
        following = key(target) if target != i else pixels
        a,b,_ = mesh(faces,other)
        hold = len(a)==4 or np.array_equal(pixels,following)
        outgoing = np.zeros(coords.shape,"<i2") if hold else velocity(coords,a,b)
        backwards = np.zeros(next_coords.shape,"<i2") if hold else velocity(next_coords,b,a)

        desc = np.uint8([color*16+len(p) for color,p in faces])
        xy = coords[ids].astype("f4")
        coverage = np.zeros_like(pixels)
        lib.niccc_tween_layer(ct.c_void_p(coverage.ctypes.data),i,len(faces),
                              ct.c_void_p(desc.ctypes.data),ct.c_void_p(xy.ctypes.data))
        # The few inherited pixels are stationary unit squares behind the faces.
        y,x = np.nonzero((coverage==0) & (pixels!=0xff000000))
        extra, indices = np.unique(pixels[y,x],return_inverse=True)
        extra_rgb = np.column_stack((extra>>16, extra>>8, extra)).astype("u1")
        colors = np.vstack((palette, [0,0,0], extra_rgb)).astype("u1")
        ticks = display_tick(elapsed+holds[i])-display_tick(elapsed)
        file.write(bytes([ticks, int(hold), len(coords), len(faces), len(colors), len(x)]))
        file.write(colors.tobytes() + coords.astype("u1").tobytes() + incoming.tobytes() + outgoing.tobytes())
        file.write(desc.tobytes() + ids.astype("u1").tobytes())
        file.write(np.column_stack((x,y,indices+17)).astype("u1").tobytes())
        elapsed += holds[i]
        coords, ids, incoming, pixels = next_coords, next_ids, backwards, following
    lib.niccc_destroy()
    return display_tick(elapsed)


def main():
    with tempfile.TemporaryDirectory(dir=ROOT) as directory:
        tmp = Path(directory)
        dest = tmp/"scene1.bin"
        with dest.open("wb") as file:
            file.write(bytes(28))
            entries = []
            for generate in (opening, lambda f: flight(f, tmp)):
                start = file.tell()
                with gzip.GzipFile(filename="", fileobj=file, mode="wb", mtime=0, compresslevel=9) as member:
                    fields = generate(member)
                entries.extend((start, file.tell()-start, fields))
            file.seek(0)
            file.write(struct.pack("<4s6I", b"EPS6", *entries))
        dest.replace(ROOT/"scene1.bin")
        print(entries)


if __name__ == "__main__":
    main()
