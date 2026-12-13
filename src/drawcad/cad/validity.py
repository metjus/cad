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

    return ValidityReport(
        ok=not errors,
        solids=solids,
        volume=volume,
        brep_valid=brep_valid,
        closed=closed,
        errors=errors,
    )
