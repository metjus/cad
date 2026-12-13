"""Geometric measurements on a built solid (the "virtual caliper").

Used by the verifier for CHECKS and, through the MCP server, by Claude while
modelling. Everything works on the exact B-rep, never on a mesh.
"""

from __future__ import annotations

from dataclasses import dataclass

from build123d import Axis, GeomType, Shape, Vector
from OCP.gp import gp_Dir, gp_Lin, gp_Pnt
from OCP.IntCurvesFace import IntCurvesFace_ShapeIntersector

AXIS_VECTORS = {
    "X": Vector(1, 0, 0),
    "Y": Vector(0, 1, 0),
    "Z": Vector(0, 0, 1),
}
PARALLEL_TOL = 1e-6
RAY_RANGE = 1e7


class MeasureError(ValueError):
    """The requested measurement cannot be made on this shape."""


def direction_vector(direction: str) -> Vector:
    sign = -1.0 if direction.startswith("-") else 1.0
    return AXIS_VECTORS[direction.lstrip("-")] * sign


def _is_parallel(a: Vector, b: Vector) -> bool:
    return a.normalized().cross(b.normalized()).length < PARALLEL_TOL


# --- simple measurements ----------------------------------------------------


def bbox_size(shape: Shape, axis: str) -> float:
    bb = shape.bounding_box(optimal=True)
    return {"X": bb.size.X, "Y": bb.size.Y, "Z": bb.size.Z}[axis]


@dataclass(frozen=True)
class Cylinder:
    radius: float
    axis: Axis
    distance: float  # from the query point to the face


def nearest_cylinder(shape: Shape, near: tuple[float, float, float], axis: str | None) -> Cylinder:
    """Cylindrical face closest to `near`, optionally parallel to an axis."""
    point = Vector(*near)
    best: Cylinder | None = None
    for face in shape.faces():
        if face.geom_type != GeomType.CYLINDER:
            continue
        face_axis = face.axis_of_rotation
        if axis is not None and not _is_parallel(face_axis.direction, AXIS_VECTORS[axis]):
            continue
        dist = face.distance_to(point)
        if best is None or dist < best.distance - 1e-9:
            best = Cylinder(face.radius, face_axis, dist)
    if best is None:
        where = f" parallel to {axis}" if axis else ""
        raise MeasureError(f"no cylindrical face{where} found")
    return best


# --- references for distance ------------------------------------------------


@dataclass(frozen=True)
class ResolvedRef:
    kind: str  # "point" | "line" | "plane"
    origin: Vector
    direction: Vector | None = None  # line direction or plane normal


def resolve_ref(shape: Shape, ref: dict) -> ResolvedRef:
    kind = ref["kind"]
    if kind == "point":
        return ResolvedRef("point", Vector(*ref["near"]))
    if kind == "hole_axis":
        cyl = nearest_cylinder(shape, tuple(ref["near"]), None)
        return ResolvedRef("line", cyl.axis.position, cyl.axis.direction.normalized())
    if kind == "plane":
        normal = AXIS_VECTORS[ref["axis"]]
        return ResolvedRef("plane", normal * float(ref["offset"]), normal)
    if kind == "face":
        point = Vector(*ref["near"])
        planes = [f for f in shape.faces() if f.geom_type == GeomType.PLANE]
        if not planes:
            raise MeasureError("no planar face found")
        face = min(planes, key=lambda f: f.distance_to(point))
        return ResolvedRef("plane", face.center(), face.normal_at(face.center()).normalized())
    raise MeasureError(f"unknown reference kind: {kind}")


def _closest_points(a: ResolvedRef, b: ResolvedRef) -> tuple[Vector, Vector]:
    """A pair of points realising the distance between two references."""
    if a.kind == "point" and b.kind == "point":
        return a.origin, b.origin
    if a.kind in ("line", "plane") and b.kind == "point":
        pb, pa = _closest_points(b, a)
        return pa, pb
    if a.kind == "point" and b.kind == "line":
        d = b.direction
        foot = b.origin + d * (a.origin - b.origin).dot(d)
        return a.origin, foot
    if a.kind == "point" and b.kind == "plane":
        n = b.direction
        foot = a.origin - n * (a.origin - b.origin).dot(n)
        return a.origin, foot
    if a.kind == "line" and b.kind == "line":
        if not _is_parallel(a.direction, b.direction):
            raise MeasureError("distance between non-parallel axes is not supported")
        return _closest_points(ResolvedRef("point", a.origin), b)
    if a.kind == "plane" and b.kind == "plane":
        if not _is_parallel(a.direction, b.direction):
            raise MeasureError("distance between non-parallel planes is not supported")
        return _closest_points(ResolvedRef("point", a.origin), b)
    if {a.kind, b.kind} == {"line", "plane"}:
        line, plane = (a, b) if a.kind == "line" else (b, a)
        if abs(line.direction.dot(plane.direction)) > PARALLEL_TOL:
            raise MeasureError("an axis that crosses a plane has no constant distance to it")
        pl, pp = _closest_points(ResolvedRef("point", line.origin), plane)
        return (pl, pp) if a.kind == "line" else (pp, pl)
    raise MeasureError(f"unsupported reference pair: {a.kind}, {b.kind}")


def distance(shape: Shape, a: dict, b: dict, axis: str | None) -> float:
    ra, rb = resolve_ref(shape, a), resolve_ref(shape, b)
    pa, pb = _closest_points(ra, rb)
    if axis is None:
        return (pb - pa).length
    # along a hole axis the position on the axis is arbitrary
    for r in (ra, rb):
        if r.kind == "line" and _is_parallel(r.direction, AXIS_VECTORS[axis]):
            raise MeasureError(f"axis {axis} is parallel to a hole axis")
    return abs((pb - pa).dot(AXIS_VECTORS[axis]))


# --- ray based measurements -------------------------------------------------


def ray_hits(shape: Shape, origin: Vector, direction: Vector) -> list[float]:
    """Sorted, de-duplicated line parameters where the infinite line meets the shape."""
    inter = IntCurvesFace_ShapeIntersector()
    inter.Load(shape.wrapped, 1e-7)
    d = direction.normalized()
    line = gp_Lin(gp_Pnt(origin.X, origin.Y, origin.Z), gp_Dir(d.X, d.Y, d.Z))
    inter.Perform(line, -RAY_RANGE, RAY_RANGE)
    params = sorted(inter.WParameter(i) for i in range(1, inter.NbPnt() + 1))
    unique: list[float] = []
    for p in params:
        if not unique or abs(p - unique[-1]) > 1e-6:
            unique.append(p)
    return unique


def _inside(shape: Shape, point: Vector) -> bool:
    return any(solid.is_inside(point) for solid in shape.solids())


def thickness(shape: Shape, at: tuple[float, float, float], direction: str) -> float:
    origin = Vector(*at)
    if not _inside(shape, origin):
        raise MeasureError(f"point {at} is not inside material")
    d = direction_vector(direction)
    hits = ray_hits(shape, origin, d)
    before = [p for p in hits if p < 0]
    after = [p for p in hits if p > 0]
    if not before or not after:
        raise MeasureError("the line through the point does not leave the material")
    return after[0] - before[-1]


def depth(shape: Shape, at: tuple[float, float, float], direction: str) -> float:
    origin = Vector(*at)
    d = direction_vector(direction)
    if _inside(shape, origin + d * 1e-4):
        raise MeasureError(f"point {at} must be in empty space at the opening, not in material")
    after = [p for p in ray_hits(shape, origin, d) if p > 1e-9]
    if not after:
        raise MeasureError(f"no material found from {at} in direction {direction}")
    return after[0]


# --- dispatcher -------------------------------------------------------------


def measure_check(shape: Shape, check: dict) -> float:
    """Evaluate one check (as produced by drawcad_kit.check ... .to_dict())."""
    kind = check["kind"]
    p = check.get("params", {})
    if kind == "bbox":
        return bbox_size(shape, p["axis"])
    if kind == "diameter":
        return 2 * nearest_cylinder(shape, tuple(p["near"]), p.get("axis")).radius
    if kind == "radius":
        return nearest_cylinder(shape, tuple(p["near"]), p.get("axis")).radius
    if kind == "distance":
        return distance(shape, p["a"], p["b"], p.get("axis"))
    if kind == "thickness":
        return thickness(shape, tuple(p["at"]), p["direction"])
    if kind == "depth":
        return depth(shape, tuple(p["at"]), p["direction"])
    raise MeasureError(f"check kind '{kind}' cannot be measured")
