"""Load a built version (mesh.npz, faces.json, snap.json) into VTK data."""

from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path

import numpy as np
from vtkmodules.util.numpy_support import numpy_to_vtk, numpy_to_vtkIdTypeArray
from vtkmodules.vtkCommonCore import vtkPoints, vtkUnsignedCharArray
from vtkmodules.vtkCommonDataModel import vtkCellArray, vtkPolyData

# RGB colours of the face categories
COLOURS = {
    "normal": (176, 190, 204),
    "estimated": (240, 154, 62),
    "failed": (214, 69, 65),
}


@dataclass
class LoadedModel:
    polydata: vtkPolyData
    edges: vtkPolyData
    faces: list[dict]
    face_of_triangle: np.ndarray
    snap_points: np.ndarray  # (N, 3)
    snap_kinds: list[str]
    bounds: tuple[float, float, float, float, float, float]


def load_version(
    version_dir: Path,
    estimated_features: set[str] | None = None,
    failed_features: set[str] | None = None,
) -> LoadedModel:
    data = np.load(version_dir / "mesh.npz")
    vertices = data["vertices"].astype(np.float64)
    triangles = data["triangles"].astype(np.int64)
    face_of_triangle = data["face_of_triangle"]
    faces = json.loads((version_dir / "faces.json").read_text(encoding="utf-8"))
    snap_file = version_dir / "snap.json"
    snaps = json.loads(snap_file.read_text(encoding="utf-8")) if snap_file.exists() else []

    points = vtkPoints()
    points.SetData(numpy_to_vtk(vertices, deep=True))
    cells = vtkCellArray()
    offsets = np.arange(0, 3 * len(triangles) + 1, 3, dtype=np.int64)
    cells.SetData(
        numpy_to_vtkIdTypeArray(offsets, deep=True),
        numpy_to_vtkIdTypeArray(triangles.ravel(), deep=True),
    )
    poly = vtkPolyData()
    poly.SetPoints(points)
    poly.SetPolys(cells)

    colours = vtkUnsignedCharArray()
    colours.SetName("colours")
    colours.SetNumberOfComponents(3)
    face_colour = [face_category(f, estimated_features, failed_features) for f in faces]
    for face_index in face_of_triangle:
        colours.InsertNextTuple3(*COLOURS[face_colour[face_index]])
    poly.GetCellData().SetScalars(colours)

    edges = vtkPolyData()
    if "edge_points" in data:
        edge_pts = vtkPoints()
        edge_pts.SetData(numpy_to_vtk(data["edge_points"].astype(np.float64), deep=True))
        lines = vtkCellArray()
        offsets = data["edge_offsets"].astype(np.int64)
        lines.SetData(
            numpy_to_vtkIdTypeArray(offsets, deep=True),
            numpy_to_vtkIdTypeArray(np.arange(offsets[-1], dtype=np.int64), deep=True),
        )
        edges.SetPoints(edge_pts)
        edges.SetLines(lines)

    snap_points = np.array([s["point"] for s in snaps], dtype=np.float64).reshape(-1, 3)
    return LoadedModel(
        polydata=poly,
        edges=edges,
        faces=faces,
        face_of_triangle=face_of_triangle,
        snap_points=snap_points,
        snap_kinds=[s["kind"] for s in snaps],
        bounds=poly.GetBounds(),
    )


def face_category(face: dict, estimated: set[str] | None, failed: set[str] | None) -> str:
    feature = face.get("feature")
    if feature and failed and feature in failed:
        return "failed"
    if feature and estimated and feature in estimated:
        return "estimated"
    return "normal"
