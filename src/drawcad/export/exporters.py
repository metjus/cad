"""Export of the built part. Runs inside the CAD worker process.

Each file is checked after it is written (round trip): STEP is imported again
and must give one valid solid with the same volume; mesh formats are read back
and must be watertight, consistently oriented and enclose the solid's volume.
A file that fails the check is deleted and the export reports the reason.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Literal

from build123d import Shape, Unit, export_step, export_stl

from drawcad.export import mesh as meshes

Format = Literal["step", "stl", "3mf", "obj", "glb"]
MeshQuality = Literal["coarse", "standard", "fine"]


@dataclass(frozen=True)
class MeshSettings:
    tolerance: float  # max. chordal deviation in mm
    angular_tolerance: float  # radians
    volume_tolerance_pct: float  # allowed difference of the mesh volume to the exact one


MESH_QUALITY: dict[str, MeshSettings] = {
    "coarse": MeshSettings(0.1, 0.5, 3.0),
    "standard": MeshSettings(0.02, 0.2, 1.0),
    "fine": MeshSettings(0.005, 0.1, 0.5),
}

FORMATS: tuple[str, ...] = ("step", "stl", "3mf", "obj", "glb")
MESH_FORMATS = ("stl", "3mf", "obj", "glb")
STEP_VOLUME_TOLERANCE = 1e-4  # relative


class ExportError(RuntimeError):
    pass


def _check_step(path: Path, shape: Shape) -> dict:
    from build123d import import_step
    from OCP.BRepCheck import BRepCheck_Analyzer

    back = import_step(path)
    solids = back.solids()
    problems = []
    if len(solids) != 1:
        problems.append(f"the STEP file holds {len(solids)} solids instead of one")
    volume = float(back.volume)
    expected = float(shape.volume)
    deviation = abs(volume - expected) / expected if expected else 0.0
    if deviation > STEP_VOLUME_TOLERANCE:
        problems.append(f"volume after re-import differs by {deviation * 100:.4f} %")
    if not BRepCheck_Analyzer(back.wrapped).IsValid():
        problems.append("the re-imported solid is not valid")
    return {
        "ok": not problems,
        "solids": len(solids),
        "volume": volume,
        "expected_volume": expected,
        "problems": problems,
    }


def export(shape: Shape, fmt: str, path: Path, quality: str = "standard") -> Path:
    path = Path(path)
    return export_checked(shape, fmt, path, quality)[0]


def export_checked(
    shape: Shape, fmt: str, path: Path, quality: str = "standard"
) -> tuple[Path, dict]:
    """Write the file, read it back and check it. Returns (path, check report)."""
    fmt = fmt.lower()
    if fmt not in FORMATS:
        raise ExportError(f"unsupported format '{fmt}', supported: {', '.join(FORMATS)}")
    if fmt in MESH_FORMATS and quality not in MESH_QUALITY:
        raise ExportError(f"unknown mesh quality '{quality}'")
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.stem + ".partial" + path.suffix)
    tmp.unlink(missing_ok=True)
    try:
        if fmt == "step":
            ok = export_step(shape, tmp, unit=Unit.MM)
            if not ok or not tmp.exists():
                raise ExportError("STEP export failed")
            report = _check_step(tmp, shape)
        else:
            q = MESH_QUALITY[quality]
            if fmt == "stl":
                ok = export_stl(
                    shape, tmp, tolerance=q.tolerance, angular_tolerance=q.angular_tolerance
                )
                if not ok or not tmp.exists():
                    raise ExportError("STL export failed")
            else:
                v, t = meshes.solid_mesh(shape, q.tolerance, q.angular_tolerance)
                writer = {"3mf": meshes.write_3mf, "obj": meshes.write_obj, "glb": meshes.write_glb}
                writer[fmt](tmp, v, t)
            v, t = meshes.READERS[fmt](tmp)
            report = meshes.check_mesh(v, t, float(shape.volume), q.volume_tolerance_pct).to_dict()
        if not report["ok"]:
            raise ExportError(
                f"{fmt.upper()} file failed the check after writing: "
                + "; ".join(report["problems"])
            )
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)
    return path, report
