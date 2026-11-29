"""Correspondences for projected ST polygons, including shared/clipped vertices."""

from collections import Counter

import numpy as np
from scipy.optimize import linear_sum_assignment
from scipy.spatial import Delaunay, cKDTree


def polygons(path):
    data = path.read_bytes()
    pos = 0
    palette = np.zeros((16, 3), "u1")
    def points(count):
        nonlocal pos
        result = np.frombuffer(data, "u1", 2*count, pos).reshape(-1, 2).astype(float)
        pos += 2*count
        return result
    while True:
        flags = data[pos]
        pos += 1
        if flags & 2:
            mask = int.from_bytes(data[pos:pos+2], "big")
            pos += 2
            for color in range(16):
                if mask & (0x8000 >> color):
                    word = int.from_bytes(data[pos:pos+2], "big")
                    pos += 2
                    channels = np.array([word >> 8, word >> 4, word])
                    palette[color] = ((channels & 7)*2 + ((channels >> 3) & 1))*17
        if flags & 4:
            count = data[pos]
            pos += 1
            table = points(count)
        faces = []
        while data[pos] < 253:
            desc = data[pos]
            pos += 1
            count = desc & 15
            if flags & 4:
                vertices = table[np.frombuffer(data, "u1", count, pos)]
                pos += count
            else:
                vertices = points(count)
            faces.append((desc >> 4, vertices))
        yield faces, palette.copy()
        end = data[pos]
        pos += 1
        if end == 253:
            return
        if end == 254:
            pos = (pos+65535) & ~65535


def anchors(left, right):
    # A face can change list position or acquire a new first vertex during clipping.
    # Vote on shared corners so adjoining faces always use the same trajectory.
    votes = Counter()
    for count in sorted({len(p) for _, p in left} & {len(p) for _, p in right}):
        a = [(c, p) for c, p in left if len(p) == count]
        b = [(c, p) for c, p in right if len(p) == count]
        p = np.stack([v for _, v in a])
        q = np.stack([v for _, v in b])
        center = p.mean(1)[:, None] - q.mean(1)[None, :]
        distance = np.linalg.norm(center, axis=-1)
        size = np.maximum(4, np.ptp(p, axis=1).max(1)[:, None])
        shape = p - p.mean(1, keepdims=True)
        other = q - q.mean(1, keepdims=True)
        scores = []
        for shift in range(count):
            delta = shape[:, None] - np.roll(other, shift, axis=1)[None, :]
            scores.append(np.sqrt((delta**2).sum(-1).mean(-1)))
        shape_cost = np.min(scores, axis=0)
        phase = np.argmin(scores, axis=0)
        shades = np.array([c for c,_ in a])[:,None] != np.array([c for c,_ in b])[None,:]
        cost = shape_cost + .35*distance + 2*shades
        for i, j in zip(*linear_sum_assignment(cost)):
            if distance[i,j] > 45 or shape_cost[i,j] > 2.5+.32*size[i,0]:
                continue
            for u, v in zip(p[i], np.roll(q[j], phase[i,j], axis=0)):
                if np.linalg.norm(u-v) > 70:
                    continue
                if np.any((u == (0,0)) != (v == (0,0))) or np.any((u == (255,199)) != (v == (255,199))):
                    continue
                votes[(tuple(u), tuple(v))] += 1/(1+.05*cost[i,j])
    pairs = [((x,y),(x,y)) for x in (0,255) for y in (0,199)]
    used_a = {a for a,_ in pairs}
    used_b = used_a.copy()
    for (a,b), _ in votes.most_common():
        if a not in used_a and b not in used_b:
            pairs.append((a,b))
            used_a.add(a)
            used_b.add(b)
    return np.array(pairs, dtype=np.float64).transpose(1,0,2)


def mesh(left, right):
    a, b = anchors(left, right)
    # Reject local identity swaps before they can fold a triangle inside out.
    while True:
        mid = (a+b)*.5
        faces = Delaunay(mid).simplices
        def area(points):
            d = points[faces[:,1:]] - points[faces[:,0,None]]
            return d[:,0,0]*d[:,1,1] - d[:,0,1]*d[:,1,0]
        invalid = (area(a) <= .01) | (area(b) <= .01)
        if not invalid.any():
            return a, b, faces
        candidates = np.unique(faces[invalid])
        candidates = candidates[candidates >= 4]
        neighbors = cKDTree(mid).query(mid[candidates], k=min(6,len(mid)))[1][:,1:]
        velocity = b-a
        error = np.linalg.norm(velocity[candidates]-np.median(velocity[neighbors],axis=1),axis=1)
        drop = candidates[error.argmax()]
        a, b = np.delete(a,drop,0), np.delete(b,drop,0)
