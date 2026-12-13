"""Declarations of dimension checks for CHECKS in model.py.

Each function returns a plain, serialisable description. The verifier in
drawcad.cad.verify measures the built solid accordingly and compares the
result with the value in analysis.json, never with a parameter of model.py.

Example:

    CHECKS = [
        check.bbox("D1", axis="X"),
        check.diameter("D4", near=(15, 20, 8), axis="Z"),
        check.distance("D6", a=check.hole_axis(near=(15, 20, 8)),
                       b=check.hole_axis(near=(105, 20, 8)), axis="X"),
        check.thickness("D3", at=(60, 20, 4), direction="Z"),
        check.depth("D12", at=(60, 10, 8), direction="-Z"),
        check.unverifiable("D16", reason="chamfer size, checked visually"),
    ]
"""

from __future__ import annotations

from dataclasses import asdict, dataclass, field
from typing import Any

Point = tuple[float, float, float]
AXES = ("X", "Y", "Z")
DIRECTIONS = ("X", "Y", "Z", "-X", "-Y", "-Z")


@dataclass(frozen=True)
class Ref:
    """A geometric reference used by `distance`."""

    kind: str  # "point" | "hole_axis" | "plane"
    near: Point | None = None
    axis: str | None = None
    offset: float | None = None

    def to_dict(self) -> dict[str, Any]:
        return {k: v for k, v in asdict(self).items() if v is not None}


@dataclass(frozen=True)
class Check:
    dim: str
    kind: str
    params: dict[str, Any] = field(default_factory=dict)

    def to_dict(self) -> dict[str, Any]:
        return {"dim": self.dim, "kind": self.kind, "params": _plain(self.params)}


def _plain(value: Any) -> Any:
    if isinstance(value, Ref):
        return value.to_dict()
    if isinstance(value, dict):
        return {k: _plain(v) for k, v in value.items()}
    if isinstance(value, list | tuple):
        return [_plain(v) for v in value]
    return value


def _point(p: Any, name: str) -> Point:
    try:
        x, y, z = (float(c) for c in p)
    except (TypeError, ValueError) as exc:
        raise ValueError(f"{name} must be three numbers (x, y, z), got {p!r}") from exc
    return (x, y, z)


def _axis(axis: str | None, allow_none: bool = False) -> str | None:
    if axis is None and allow_none:
        return None
    if axis not in AXES:
        raise ValueError(f"axis must be one of {AXES}, got {axis!r}")
    return axis


def _direction(direction: str) -> str:
    if direction not in DIRECTIONS:
        raise ValueError(f"direction must be one of {DIRECTIONS}, got {direction!r}")
    return direction


# --- references -------------------------------------------------------------


def point(x: float, y: float, z: float) -> Ref:
    """A fixed point in model coordinates."""
    return Ref("point", near=_point((x, y, z), "point"))


def hole_axis(near: Point) -> Ref:
    """The axis of the cylindrical face closest to `near`."""
    return Ref("hole_axis", near=_point(near, "near"))


def plane(axis: str, offset: float) -> Ref:
    """The plane axis = offset, for example plane("Z", 0) is the XY plane."""
    return Ref("plane", axis=_axis(axis), offset=float(offset))


def face(near: Point) -> Ref:
    """The planar face closest to `near` (its plane)."""
    return Ref("face", near=_point(near, "near"))


# --- checks -----------------------------------------------------------------


def bbox(dim: str, axis: str) -> Check:
    """Overall size of the part along X, Y or Z."""
    return Check(dim, "bbox", {"axis": _axis(axis)})


def diameter(dim: str, near: Point, axis: str | None = None) -> Check:
    """Diameter of the cylindrical face closest to `near`.

    With `axis`, only cylinders parallel to that axis are considered.
    """
    return Check(dim, "diameter", {"near": _point(near, "near"), "axis": _axis(axis, True)})


def radius(dim: str, near: Point, axis: str | None = None) -> Check:
    """Radius of the cylindrical (or fillet) face closest to `near`."""
    return Check(dim, "radius", {"near": _point(near, "near"), "axis": _axis(axis, True)})


def distance(dim: str, a: Ref, b: Ref, axis: str | None = None) -> Check:
    """Distance between two references.

    Without `axis` the true 3D distance is used (for two parallel hole axes,
    the distance between the axes). With `axis` only that component counts.
    """
    if not isinstance(a, Ref) or not isinstance(b, Ref):
        raise ValueError("distance needs references from check.point/hole_axis/plane/face")
    return Check(dim, "distance", {"a": a, "b": b, "axis": _axis(axis, True)})


def thickness(dim: str, at: Point, direction: str) -> Check:
    """Material thickness measured along a line through `at`.

    `at` must lie inside material. The result is the length of the solid
    segment of the line that contains `at`.
    """
    return Check(dim, "thickness", {"at": _point(at, "at"), "direction": _direction(direction)})


def depth(dim: str, at: Point, direction: str) -> Check:
    """Depth of a pocket, slot or blind hole.

    `at` lies in empty space at the opening (for example on the top face level
    above a pocket). The result is the distance from `at` along `direction`
    to the first material.
    """
    return Check(dim, "depth", {"at": _point(at, "at"), "direction": _direction(direction)})


def unverifiable(dim: str, reason: str) -> Check:
    """Declare that a dimension cannot be checked automatically."""
    if not reason or not reason.strip():
        raise ValueError("unverifiable needs a reason")
    return Check(dim, "unverifiable", {"reason": reason.strip()})
