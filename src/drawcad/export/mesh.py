"""Triangle meshes for export (STL, 3MF, OBJ, GLB) and their checks.

Every mesh file DrawCAD writes is read back and checked before the export
counts as done:

- watertight: after merging equal vertices, every edge belongs to exactly two
  triangles (no holes, no T-junctions, nothing non-manifold)
- consistently oriented: each directed edge occurs once (normals point outwards
  together), and the signed volume is positive
- the enclosed volume matches the exact B-rep volume within the mesh tolerance
- no degenerate (zero area) triangles
"""

from __future__ import annotations

import json
import struct
import zipfile
from dataclasses import asdict, dataclass, field
from pathlib import Path
from xml.etree import ElementTree

import numpy as np

WELD_DIGITS = 6  # vertices closer than 1e-6 mm are the same vertex


@dataclass
class MeshCheck:
    ok: bool
    triangles: int
    vertices: int
    watertight: bool
    oriented: bool
    volume: float
    expected_volume: float | None
    volume_deviation_pct: float | None
    degenerate: int
    problems: list[str] = field(default_factory=list)

    def to_dict(self) -> dict:
        return asdict(self)


def weld(vertices: np.ndarray, triangles: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Merge vertices with equal (rounded) coordinates."""
    vertices = np.asarray(vertices, dtype=np.float64).reshape(-1, 3)
    triangles = np.asarray(triangles, dtype=np.int64).reshape(-1, 3)
    keys = np.round(vertices, WELD_DIGITS)
    unique, inverse = np.unique(keys, axis=0, return_inverse=True)
    return unique, inverse.reshape(-1)[triangles]


def solid_mesh(shape, tolerance: float, angular_tolerance: float) -> tuple[np.ndarray, np.ndarray]:
    """Welded triangle mesh of the shape's outer and inner shells."""
    verts, tris = shape.tessellate(tolerance, angular_tolerance)
    v = np.array([(p.X, p.Y, p.Z) for p in verts], dtype=np.float64).reshape(-1, 3)
    t = np.array(tris, dtype=np.int64).reshape(-1, 3)
    v, t = weld(v, t)
    a, b, c = v[t[:, 0]], v[t[:, 1]], v[t[:, 2]]
    area2 = np.linalg.norm(np.cross(b - a, c - a), axis=1)
    keep = (area2 > 1e-12) & (t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 0] != t[:, 2])
    return v, t[keep]


def signed_volume(vertices: np.ndarray, triangles: np.ndarray) -> float:
    a = vertices[triangles[:, 0]]
    b = vertices[triangles[:, 1]]
    c = vertices[triangles[:, 2]]
    return float(np.einsum("ij,ij->i", a, np.cross(b, c)).sum() / 6.0)


def check_mesh(
    vertices: np.ndarray,
    triangles: np.ndarray,
    expected_volume: float | None = None,
    volume_tolerance_pct: float = 1.0,
) -> MeshCheck:
    v, t = weld(vertices, triangles)
    problems: list[str] = []
    if len(t) == 0:
        return MeshCheck(False, 0, len(v), False, False, 0.0, expected_volume, None, 0, ["empty"])
    a, b, c = v[t[:, 0]], v[t[:, 1]], v[t[:, 2]]
    area2 = np.linalg.norm(np.cross(b - a, c - a), axis=1)
    degenerate = int(((area2 <= 1e-12) | (t[:, 0] == t[:, 1]) | (t[:, 1] == t[:, 2])).sum())

    directed = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]])
    undirected = np.sort(directed, axis=1)
    _, counts = np.unique(undirected, axis=0, return_counts=True)
    watertight = bool((counts == 2).all())
    _, dcounts = np.unique(directed, axis=0, return_counts=True)
    oriented = bool((dcounts == 1).all())
    if not watertight:
        bad = int((counts != 2).sum())
        problems.append(f"not watertight: {bad} edge(s) not shared by exactly two triangles")
    if not oriented:
        problems.append("triangles are not consistently oriented")

    volume = signed_volume(v, t)
    if volume <= 0:
        problems.append(f"enclosed volume is not positive ({volume:.3f} mm3)")
    deviation = None
    if expected_volume:
        deviation = abs(volume - expected_volume) / abs(expected_volume) * 100.0
        if deviation > volume_tolerance_pct:
            problems.append(
                f"mesh volume {volume:.3f} mm3 differs from the solid ({expected_volume:.3f} mm3) "
                f"by {deviation:.2f} %"
            )
    if degenerate:
        problems.append(f"{degenerate} degenerate triangle(s)")
    return MeshCheck(
        ok=not problems,
        triangles=len(t),
        vertices=len(v),
        watertight=watertight,
        oriented=oriented,
        volume=volume,
        expected_volume=expected_volume,
        volume_deviation_pct=deviation,
        degenerate=degenerate,
        problems=problems,
    )


# --- writers ------------------------------------------------------------------


def write_obj(path: Path, vertices: np.ndarray, triangles: np.ndarray, name: str = "part") -> None:
    lines = ["# DrawCAD export, units: mm", f"o {name}"]
    lines += [f"v {x:.6f} {y:.6f} {z:.6f}" for x, y, z in vertices]
    lines += [f"f {a + 1} {b + 1} {c + 1}" for a, b, c in triangles]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def write_glb(path: Path, vertices: np.ndarray, triangles: np.ndarray) -> None:
    """Binary glTF 2.0. glTF uses metres and Y up, so mm Z-up becomes m Y-up."""
    pos = (np.asarray(vertices, dtype=np.float64) / 1000.0)[:, [0, 2, 1]]
    pos[:, 2] *= -1.0  # (x, z, -y): right-handed rotation, keeps the triangle orientation
    pos = pos.astype(np.float32)
    idx = np.asarray(triangles, dtype=np.uint32).reshape(-1)
    pos_bytes = pos.tobytes()
    idx_bytes = idx.tobytes()
    pad = (4 - len(pos_bytes) % 4) % 4
    binary = pos_bytes + b"\0" * pad + idx_bytes
    binary += b"\0" * ((4 - len(binary) % 4) % 4)
    gltf = {
        "asset": {"version": "2.0", "generator": "DrawCAD"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0, "name": "part"}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1, "mode": 4}]}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": len(pos_bytes), "target": 34962},
            {
                "buffer": 0,
                "byteOffset": len(pos_bytes) + pad,
                "byteLength": len(idx_bytes),
                "target": 34963,
            },
        ],
        "accessors": [
            {
                "bufferView": 0,
                "componentType": 5126,
                "count": len(pos),
                "type": "VEC3",
                "min": pos.min(axis=0).tolist(),
                "max": pos.max(axis=0).tolist(),
            },
            {"bufferView": 1, "componentType": 5125, "count": len(idx), "type": "SCALAR"},
        ],
    }
    js = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
    js += b" " * ((4 - len(js) % 4) % 4)
    total = 12 + 8 + len(js) + 8 + len(binary)
    with path.open("wb") as f:
        f.write(struct.pack("<4sII", b"glTF", 2, total))
        f.write(struct.pack("<I4s", len(js), b"JSON"))
        f.write(js)
        f.write(struct.pack("<I4s", len(binary), b"BIN\0"))
        f.write(binary)


def write_3mf(path: Path, vertices: np.ndarray, triangles: np.ndarray) -> None:
    """3MF core model in millimetres (what slicers such as PrusaSlicer or Bambu Studio read)."""
    ns = "http://schemas.microsoft.com/3dmanufacturing/core/2015/02"
    verts = "".join(f'<vertex x="{x:.6f}" y="{y:.6f}" z="{z:.6f}"/>' for x, y, z in vertices)
    tris = "".join(f'<triangle v1="{a}" v2="{b}" v3="{c}"/>' for a, b, c in triangles)
    model = (
        '<?xml version="1.0" encoding="UTF-8"?>'
        f'<model unit="millimeter" xml:lang="en-US" xmlns="{ns}">'
        '<metadata name="Application">DrawCAD</metadata>'
        '<resources><object id="1" type="model" name="part"><mesh>'
        f"<vertices>{verts}</vertices><triangles>{tris}</triangles>"
        "</mesh></object></resources>"
        '<build><item objectid="1"/></build></model>'
    )
    content_types = (
        '<?xml version="1.0" encoding="UTF-8"?>'
        '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
        '<Default Extension="rels" '
        'ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
        '<Default Extension="model" '
        'ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/>'
        "</Types>"
    )
    rels = (
        '<?xml version="1.0" encoding="UTF-8"?>'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        '<Relationship Target="/3D/3dmodel.model" Id="rel0" '
        'Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/>'
        "</Relationships>"
    )
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml", content_types)
        z.writestr("_rels/.rels", rels)
        z.writestr("3D/3dmodel.model", model)


# --- readers (for the round-trip check) ---------------------------------------


def read_stl(path: Path) -> tuple[np.ndarray, np.ndarray]:
    data = path.read_bytes()
    if len(data) >= 84:
        count = struct.unpack("<I", data[80:84])[0]
        if 84 + count * 50 == len(data):
            rec = np.frombuffer(
                data[84:],
                dtype=np.dtype([("n", "<f4", 3), ("v", "<f4", (3, 3)), ("a", "<u2")]),
                count=count,
            )
            v = rec["v"].reshape(-1, 3).astype(np.float64)
            return v, np.arange(len(v)).reshape(-1, 3)
    points = [
        [float(x) for x in line.split()[1:4]]
        for line in data.decode("utf-8", "replace").splitlines()
        if line.strip().startswith("vertex")
    ]
    v = np.array(points, dtype=np.float64).reshape(-1, 3)
    return v, np.arange(len(v)).reshape(-1, 3)


def read_obj(path: Path) -> tuple[np.ndarray, np.ndarray]:
    verts, faces = [], []
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("v "):
            verts.append([float(x) for x in line.split()[1:4]])
        elif line.startswith("f "):
            faces.append([int(x.split("/")[0]) - 1 for x in line.split()[1:4]])
    return np.array(verts, dtype=np.float64), np.array(faces, dtype=np.int64)


def read_glb(path: Path) -> tuple[np.ndarray, np.ndarray]:
    data = path.read_bytes()
    magic, version, total = struct.unpack("<4sII", data[:12])
    if magic != b"glTF" or version != 2 or total != len(data):
        raise ValueError("not a glTF 2.0 binary file")
    jlen = struct.unpack("<I", data[12:16])[0]
    gltf = json.loads(data[20 : 20 + jlen])
    bin_start = 20 + jlen + 8
    views, acc = gltf["bufferViews"], gltf["accessors"]
    pv, iv = views[acc[0]["bufferView"]], views[acc[1]["bufferView"]]
    pos = np.frombuffer(
        data, dtype="<f4", count=acc[0]["count"] * 3, offset=bin_start + pv["byteOffset"]
    ).reshape(-1, 3)
    idx = np.frombuffer(
        data, dtype="<u4", count=acc[1]["count"], offset=bin_start + iv["byteOffset"]
    )
    mm = pos.astype(np.float64) * 1000.0
    mm = np.stack([mm[:, 0], -mm[:, 2], mm[:, 1]], axis=1)  # back to mm, Z up
    return mm, idx.reshape(-1, 3).astype(np.int64)


def read_3mf(path: Path) -> tuple[np.ndarray, np.ndarray]:
    with zipfile.ZipFile(path) as z:
        root = ElementTree.fromstring(z.read("3D/3dmodel.model"))
    if root.get("unit", "millimeter") != "millimeter":
        raise ValueError(f"3MF unit is {root.get('unit')}, expected millimeter")
    ns = {"m": "http://schemas.microsoft.com/3dmanufacturing/core/2015/02"}
    verts = [
        [float(v.get("x")), float(v.get("y")), float(v.get("z"))]
        for v in root.iterfind(".//m:vertex", ns)
    ]
    tris = [
        [int(t.get("v1")), int(t.get("v2")), int(t.get("v3"))]
        for t in root.iterfind(".//m:triangle", ns)
    ]
    return np.array(verts, dtype=np.float64), np.array(tris, dtype=np.int64)


READERS = {"stl": read_stl, "obj": read_obj, "glb": read_glb, "3mf": read_3mf}
