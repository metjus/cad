"""3D printing check (FDM). Only advice: it never fails a model.

- fits the build volume (in the best of the six axis-aligned orientations)
- thinnest wall, found by casting rays from sample points on every face into the material
- overhangs: downward faces steeper than 45 degrees that are not on the bed
- small holes and pins that a nozzle cannot reproduce well
"""

from __future__ import annotations

import itertools
import math
from dataclasses import asdict, dataclass, field

from build123d import GeomType, Shape, Vector
from OCP.gp import gp_Dir, gp_Lin, gp_Pnt
from OCP.IntCurvesFace import IntCurvesFace_ShapeIntersector

DEFAULT_PRINTER_MM = (256.0, 256.0, 256.0)
MIN_WALL_MM = 0.8  # two perimeters of a 0.4 mm nozzle
MIN_HOLE_DIAMETER_MM = 1.0
OVERHANG_DEG = 45.0
MAX_SAMPLES = 1500


@dataclass
class PrintReport:
    ok: bool
    fits: bool
    size: list[float]
    printer: list[float]
    min_wall_mm: float | None
    min_wall_at: list[float] | None
    overhang_area_mm2: float
    overhang_pct: float
    small_holes: list[dict] = field(default_factory=list)
    issues: list[str] = field(default_factory=list)
    tips: list[str] = field(default_factory=list)

    def to_dict(self) -> dict:
        return asdict(self)


def _fits(size: list[float], printer: tuple[float, float, float]) -> bool:
    perms = itertools.permutations(size)
    return any(all(s <= p for s, p in zip(perm, printer, strict=True)) for perm in perms)


def _samples(face, n: int) -> list[tuple[Vector, Vector]]:
    """Points inside the (trimmed) face with their outward normals, on an n x n grid."""
    from OCP.BRepAdaptor import BRepAdaptor_Surface
    from OCP.BRepClass import BRepClass_FaceClassifier
    from OCP.BRepLProp import BRepLProp_SLProps
    from OCP.BRepTools import BRepTools
    from OCP.gp import gp_Pnt2d
    from OCP.TopAbs import TopAbs_IN, TopAbs_REVERSED

    topo = face.wrapped
    umin, umax, vmin, vmax = BRepTools.UVBounds_s(topo)
    surf = BRepAdaptor_Surface(topo)
    reversed_ = topo.Orientation() == TopAbs_REVERSED
    out = []
    for i, j in itertools.product(range(n), range(n)):
        u = umin + (umax - umin) * (i + 0.5) / n
        v = vmin + (vmax - vmin) * (j + 0.5) / n
        if BRepClass_FaceClassifier(topo, gp_Pnt2d(u, v), 1e-7).State() != TopAbs_IN:
            continue
        props = BRepLProp_SLProps(surf, u, v, 1, 1e-6)
        if not props.IsNormalDefined():
            continue
        p, nrm = props.Value(), props.Normal()
        if reversed_:
            nrm.Reverse()
        out.append((Vector(p.X(), p.Y(), p.Z()), Vector(nrm.X(), nrm.Y(), nrm.Z())))
    return out


def wall_thickness(
    shape: Shape, max_samples: int = MAX_SAMPLES
) -> tuple[float | None, Vector | None]:
    inter = IntCurvesFace_ShapeIntersector()
    inter.Load(shape.wrapped, 1e-6)
    faces = shape.faces()
    total = sum(f.area for f in faces) or 1.0
    best: float | None = None
    best_at: Vector | None = None
    for face in faces:
        share = max(1, round(max_samples * face.area / total))
        n = max(1, min(5, int(math.sqrt(share))))
        for p, nrm in _samples(face, n):
            d = (nrm * -1).normalized()
            start = p + d * 1e-4
            line = gp_Lin(gp_Pnt(start.X, start.Y, start.Z), gp_Dir(d.X, d.Y, d.Z))
            inter.Perform(line, 1e-4, 1e5)
            hits = [inter.WParameter(k) for k in range(1, inter.NbPnt() + 1)]
            hits = [h for h in hits if h > 1e-3]
            if not hits:
                continue
            t = min(hits) + 1e-4
            if best is None or t < best:
                best, best_at = t, p
    return best, best_at


def check_printability(
    shape: Shape,
    printer: tuple[float, float, float] = DEFAULT_PRINTER_MM,
    min_wall: float = MIN_WALL_MM,
) -> PrintReport:
    bb = shape.bounding_box()
    size = [bb.size.X, bb.size.Y, bb.size.Z]
    fits = _fits(size, printer)
    issues: list[str] = []
    tips: list[str] = []
    if not fits:
        issues.append(
            "the part ({:.1f} x {:.1f} x {:.1f} mm) does not fit the printer ({:.0f} x {:.0f} x "
            "{:.0f} mm) in any orientation".format(*size, *printer)
        )

    wall, at = wall_thickness(shape)
    if wall is not None and wall < min_wall:
        issues.append(
            f"thinnest wall is {wall:.2f} mm near ({at.X:.1f}, {at.Y:.1f}, {at.Z:.1f}); "
            f"walls under {min_wall} mm print poorly"
        )

    limit = -math.cos(math.radians(90 - OVERHANG_DEG))
    overhang = 0.0
    total = 0.0
    for face in shape.faces():
        total += face.area
        try:
            c = face.center()
            n = face.normal_at(c)
        except Exception:
            continue
        on_bed = abs(c.Z - bb.min.Z) < 1e-3 and n.Z < -0.999
        if limit > n.Z and not on_bed:
            overhang += face.area
    pct = overhang / total * 100 if total else 0.0
    if pct > 0.5:
        tips.append(
            f"{overhang:.0f} mm2 ({pct:.1f} % of the surface) hangs over steeper than "
            f"{OVERHANG_DEG:.0f} degrees in this orientation: supports needed, or turn the part"
        )

    small: list[dict] = []
    for face in shape.faces():
        if face.geom_type == GeomType.CYLINDER and 2 * face.radius < MIN_HOLE_DIAMETER_MM:
            c = face.center()
            small.append({"diameter": 2 * face.radius, "at": [c.X, c.Y, c.Z]})
    if small:
        tips.append(
            f"{len(small)} round feature(s) under {MIN_HOLE_DIAMETER_MM} mm diameter will not "
            "print accurately; drill them afterwards"
        )

    return PrintReport(
        ok=not issues,
        fits=fits,
        size=size,
        printer=list(printer),
        min_wall_mm=wall,
        min_wall_at=[at.X, at.Y, at.Z] if at is not None else None,
        overhang_area_mm2=overhang,
        overhang_pct=pct,
        small_holes=small,
        issues=issues,
        tips=tips,
    )


def describe(report: dict) -> str:
    lines = [
        "PRINTABLE" if report["ok"] else "PRINT PROBLEMS",
        "Size: {:.1f} x {:.1f} x {:.1f} mm, fits the printer: {}.".format(
            *report["size"], "yes" if report["fits"] else "no"
        ),
    ]
    if report["min_wall_mm"] is not None:
        lines.append(f"Thinnest wall: {report['min_wall_mm']:.2f} mm.")
    lines += [f"Problem: {i}" for i in report["issues"]]
    lines += [f"Tip: {t}" for t in report["tips"]]
    return "\n".join(lines)
