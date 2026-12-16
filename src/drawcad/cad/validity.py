"""Checks that the built part is one valid, closed solid."""

from __future__ import annotations

from dataclasses import asdict, dataclass, field

from build123d import Shape
from OCP.BRep import BRep_Tool
from OCP.BRepCheck import BRepCheck_Analyzer
from OCP.ShapeAnalysis import ShapeAnalysis_FreeBounds
from OCP.TopAbs import TopAbs_EDGE
from OCP.TopExp import TopExp_Explorer


@dataclass
class ValidityReport:
    ok: bool
    solids: int
    volume: float
    brep_valid: bool
    closed: bool
    errors: list[str] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)  # do not fail the model, AI should look
    healed: str | None = None  # how the app repaired the shape, if it had to

    def to_dict(self) -> dict:
        return asdict(self)


def _free_edge_count(shape: Shape) -> int:
    """Number of edges bounding only one face (a closed shell has none)."""
    free = ShapeAnalysis_FreeBounds(shape.wrapped, 1e-6, False, False)
    closed_wires = free.GetClosedWires()
    open_wires = free.GetOpenWires()
    count = 0
    for compound in (closed_wires, open_wires):
        explorer = TopExp_Explorer(compound, TopAbs_EDGE)
        while explorer.More():
            if not BRep_Tool.Degenerated_s(explorer.Current()):
                count += 1
            explorer.Next()
    return count


def check_validity(shape: Shape) -> ValidityReport:
    errors: list[str] = []
    solids = len(shape.solids())
    brep_valid = BRepCheck_Analyzer(shape.wrapped).IsValid()
    volume = float(shape.volume) if solids else 0.0
    free_edges = _free_edge_count(shape) if solids else 0
    closed = solids > 0 and free_edges == 0

    if solids == 0:
        errors.append("the result contains no solid")
    elif solids > 1:
        errors.append(f"the result contains {solids} separate solids, expected exactly one")
    if not brep_valid:
        errors.append("OpenCascade reports the B-rep as invalid")
    if solids and volume <= 0:
        errors.append(f"the solid has a non-positive volume ({volume:.6f} mm3)")
    if solids and not closed:
        errors.append(f"the shell is not closed ({free_edges} free edges)")

    warnings = geometry_warnings(shape) if solids and not errors else []
    return ValidityReport(
        warnings=warnings,
        ok=not errors,
        solids=solids,
        volume=volume,
        brep_valid=brep_valid,
        closed=closed,
        errors=errors,
    )


TINY_EDGE_MM = 0.01
SLIVER_FACE_MM2 = 0.001


def geometry_warnings(shape: Shape) -> list[str]:
    """Signs of modelling mistakes that still give a valid solid (slivers, near-misses)."""
    warnings: list[str] = []
    try:
        tiny = [e for e in shape.edges() if 0 < e.length < TINY_EDGE_MM]
        if tiny:
            c = tiny[0].center()
            warnings.append(
                f"{len(tiny)} edge(s) shorter than {TINY_EDGE_MM} mm, e.g. near "
                f"({c.X:.2f}, {c.Y:.2f}, {c.Z:.2f}): usually two features that almost, but not "
                "exactly, line up"
            )
        slivers = [f for f in shape.faces() if f.area < SLIVER_FACE_MM2]
        if slivers:
            c = slivers[0].center()
            warnings.append(
                f"{len(slivers)} face(s) smaller than {SLIVER_FACE_MM2} mm2, e.g. near "
                f"({c.X:.2f}, {c.Y:.2f}, {c.Z:.2f}): a sliver left by a cut that misses by a hair"
            )
    except Exception as exc:  # the checks are advisory, never fail the build because of them
        warnings.append(f"geometry checks could not run: {exc}")
    return warnings


def heal(shape: Shape) -> tuple[Shape | None, str | None]:
    """Try to turn an invalid result into one valid solid without changing its geometry.

    1. several solids that touch or overlap: fuse them into one
    2. OpenCascade's shape fixer (gaps, orientation, small tolerance problems)

    The result is used only if it is one valid closed solid whose volume differs
    from the original by less than 0.01 %. Returns (shape, how) or (None, None).
    """
    from build123d import Solid
    from OCP.ShapeFix import ShapeFix_Shape

    original_volume = float(shape.volume) if shape.solids() else 0.0
    attempts = []
    solids = shape.solids()
    if len(solids) > 1:

        def fuse() -> Shape:
            result = solids[0]
            for s in solids[1:]:
                result = result.fuse(s)
            return result.clean()

        attempts.append(("fused touching solids into one", fuse))

    def fix() -> Shape:
        fixer = ShapeFix_Shape(shape.wrapped)
        fixer.Perform()
        fixed = Shape.cast(fixer.Shape())
        return fixed if fixed.solids() else Solid.make_solid(fixed)

    attempts.append(("repaired with the OpenCascade shape fixer", fix))
    for how, attempt in attempts:
        try:
            candidate = attempt()
        except Exception:
            continue
        if len(candidate.solids()) == 1:
            candidate = candidate.solids()[0]
        report = check_validity_basic(candidate)
        if not report:
            continue
        volume = float(candidate.volume)
        if original_volume and abs(volume - original_volume) / original_volume > 1e-4:
            continue
        return candidate, how
    return None, None


def check_validity_basic(shape: Shape) -> bool:
    try:
        return (
            len(shape.solids()) == 1
            and BRepCheck_Analyzer(shape.wrapped).IsValid()
            and float(shape.volume) > 0
            and _free_edge_count(shape) == 0
        )
    except Exception:
        return False
