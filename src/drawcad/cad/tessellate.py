"""Triangle mesh of the built part for the viewer, with per-face metadata.

Output:
  mesh.npz    vertices (N,3 float32), triangles (M,3 int32), face_of_triangle (M int32)
  faces.json  one entry per B-rep face: type, area, centre, cylinder axis and
              radius, and the feature id (F1, F2 ...) that created it, if known
"""

from __future__ import annotations

import json
from pathlib import Path

import numpy as np
from build123d import GeomType, Shape

from drawcad_kit.features import fingerprint

PREVIEW_TOLERANCE = 0.02  # mm
PREVIEW_ANGULAR_TOLERANCE = 0.2  # rad


def _xyz(v) -> list[float]:
    return [v.X, v.Y, v.Z]


def face_metadata(face, index: int, feature_of: dict) -> dict:
    c = face.center()
    meta: dict = {
        "index": index,
        "type": str(face.geom_type).split(".")[-1].lower(),
        "area": face.area,
        "center": [c.X, c.Y, c.Z],
        "feature": feature_of.get(fingerprint(face)),
    }
    if face.geom_type == GeomType.CYLINDER:
        axis = face.axis_of_rotation
        meta["radius"] = face.radius
        meta["axis_origin"] = _xyz(axis.position)
        meta["axis_direction"] = _xyz(axis.direction)
    elif face.geom_type == GeomType.PLANE:
        meta["normal"] = _xyz(face.normal_at(c))
    return meta


def tessellate(
    shape: Shape,
    out_dir: Path,
    features: dict[str, list] | None = None,
    tolerance: float = PREVIEW_TOLERANCE,
    angular_tolerance: float = PREVIEW_ANGULAR_TOLERANCE,
) -> dict:
    feature_of: dict = {}
    for feature_id, prints in (features or {}).items():
        for fp in prints:
            feature_of[tuple(fp)] = feature_id

    vertices: list[tuple[float, float, float]] = []
    triangles: list[tuple[int, int, int]] = []
    face_of_triangle: list[int] = []
    faces_meta: list[dict] = []
    for index, face in enumerate(shape.faces()):
        faces_meta.append(face_metadata(face, index, feature_of))
        verts, tris = face.tessellate(tolerance, angular_tolerance)
        offset = len(vertices)
        vertices.extend((v.X, v.Y, v.Z) for v in verts)
        triangles.extend((a + offset, b + offset, c + offset) for a, b, c in tris)
        face_of_triangle.extend([index] * len(tris))

    out_dir.mkdir(parents=True, exist_ok=True)
    np.savez_compressed(
        out_dir / "mesh.npz",
        vertices=np.asarray(vertices, dtype=np.float32).reshape(-1, 3),
        triangles=np.asarray(triangles, dtype=np.int32).reshape(-1, 3),
        face_of_triangle=np.asarray(face_of_triangle, dtype=np.int32),
    )
    (out_dir / "faces.json").write_text(json.dumps(faces_meta, indent=1), encoding="utf-8")
    return {"vertices": len(vertices), "triangles": len(triangles), "faces": len(faces_meta)}
