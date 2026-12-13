"""Export of the built part. Runs inside the CAD worker process."""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Literal

from build123d import Shape, Unit, export_step, export_stl

Format = Literal["step", "stl"]
MeshQuality = Literal["coarse", "standard", "fine"]


@dataclass(frozen=True)
class MeshSettings:
    tolerance: float  # max. chordal deviation in mm
    angular_tolerance: float  # radians


MESH_QUALITY: dict[str, MeshSettings] = {
    "coarse": MeshSettings(0.1, 0.5),
    "standard": MeshSettings(0.02, 0.2),
    "fine": MeshSettings(0.005, 0.1),
}

FORMATS: tuple[str, ...] = ("step", "stl")


class ExportError(RuntimeError):
    pass


def export(shape: Shape, fmt: str, path: Path, quality: str = "standard") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    if fmt == "step":
        ok = export_step(shape, path, unit=Unit.MM)
    elif fmt == "stl":
        if quality not in MESH_QUALITY:
            raise ExportError(f"unknown mesh quality '{quality}'")
        q = MESH_QUALITY[quality]
        ok = export_stl(shape, path, tolerance=q.tolerance, angular_tolerance=q.angular_tolerance)
    else:
        raise ExportError(f"unsupported format '{fmt}', supported: {', '.join(FORMATS)}")
    if not ok or not path.exists():
        raise ExportError(f"{fmt.upper()} export failed")
    return path
