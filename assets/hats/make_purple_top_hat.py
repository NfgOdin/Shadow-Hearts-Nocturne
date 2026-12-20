#!/usr/bin/env python3
# Written by NFG.
"""Writes purple_top_hat.gltf next to this script: a small hat made of plain colours, for trying out your own hats in
Koudelka. It is one file with its data embedded. Run it again after changing the shape below."""
import base64
import json
import math
import os
import struct

SIDES = 24
# (colour, outline as (radius, height) points turned around the middle)
PARTS = [
    ([0.02, 0.02, 0.05, 1], [(0.5, 0), (0.85, 0.02), (0.85, 0.06), (0.5, 0.08)]),
    ([0.45, 0.02, 0.6, 1], [(0.51, 0.08), (0.51, 0.25)]),
    ([0.02, 0.02, 0.05, 1], [(0.5, 0.25), (0.55, 1.1), (0, 1.1)]),
]


def lathe(outline):
    points = []
    for (r0, y0), (r1, y1) in zip(outline, outline[1:]):
        for i in range(SIDES):
            a, b = 2 * math.pi * i / SIDES, 2 * math.pi * (i + 1) / SIDES

            def at(r, y, t):
                return (r * math.cos(t), y, r * math.sin(t))

            points += [at(r0, y0, a), at(r0, y0, b), at(r1, y1, a), at(r0, y0, b), at(r1, y1, b), at(r1, y1, a)]
    return points


def normals(points):
    out = []
    for i in range(0, len(points), 3):
        a, b, c = points[i:i + 3]
        u, w = [b[k] - a[k] for k in range(3)], [c[k] - a[k] for k in range(3)]
        n = [u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]]
        size = math.sqrt(sum(x * x for x in n))
        n = [x / size for x in n] if size > 1e-9 else [0.0, 1.0, 0.0]
        if a[0] * n[0] + a[2] * n[2] < -1e-6:
            n = [-x for x in n]
        out += [n] * 3
    return out


def main():
    data, views, accessors, prims = b"", [], [], []
    for i, (_, outline) in enumerate(PARTS):
        points = lathe(outline)
        for rows in (points, normals(points)):
            raw = b"".join(struct.pack("<3f", *p) for p in rows)
            views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(raw)})
            accessors.append({"bufferView": len(views) - 1, "componentType": 5126, "count": len(rows), "type": "VEC3",
                              "min": [min(p[k] for p in rows) for k in range(3)], "max": [max(p[k] for p in rows) for k in range(3)]})
            data += raw
        prims.append({"attributes": {"POSITION": 2 * i, "NORMAL": 2 * i + 1}, "material": i})
    gltf = {
        "asset": {"version": "2.0", "generator": "NFG make_purple_top_hat.py"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": "Purple Top Hat"}],
        "meshes": [{"primitives": prims}],
        "materials": [{"pbrMetallicRoughness": {"baseColorFactor": colour}} for colour, _ in PARTS],
        "accessors": accessors, "bufferViews": views,
        "buffers": [{"byteLength": len(data), "uri": "data:application/octet-stream;base64," + base64.b64encode(data).decode()}],
    }
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "purple_top_hat.gltf"), "w", encoding="utf-8") as f:
        json.dump(gltf, f)


if __name__ == "__main__":
    main()
