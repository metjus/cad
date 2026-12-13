"""Holes for metric screws.

ISO 273   clearance holes (fine, medium, coarse series)
ISO 4762  socket head cap screws: head diameter and height, with the usual
          counterbore diameter (DIN 974-1, row for ISO 4762)
ISO 10642 countersunk socket screws: theoretical head diameter, 90 degrees
"""

from __future__ import annotations

from dataclasses import asdict, dataclass
from typing import Literal

Series = Literal["fine", "medium", "coarse"]

# ISO 273: nominal size -> (fine, medium, coarse) clearance hole diameter in mm
CLEARANCE_HOLES: dict[float, tuple[float, float, float]] = {
    1.6: (1.7, 1.8, 2.0),
    2.0: (2.2, 2.4, 2.6),
    2.5: (2.7, 2.9, 3.1),
    3.0: (3.2, 3.4, 3.6),
    4.0: (4.3, 4.5, 4.8),
    5.0: (5.3, 5.5, 5.8),
    6.0: (6.4, 6.6, 7.0),
    8.0: (8.4, 9.0, 10.0),
    10.0: (10.5, 11.0, 12.0),
    12.0: (13.0, 13.5, 14.5),
    14.0: (15.0, 15.5, 16.5),
    16.0: (17.0, 17.5, 18.5),
    20.0: (21.0, 22.0, 24.0),
    24.0: (25.0, 26.0, 28.0),
    30.0: (31.0, 33.0, 35.0),
    36.0: (37.0, 39.0, 42.0),
}

# ISO 4762: size -> (max head diameter dk, head height k); DIN 974-1 counterbore diameter
SOCKET_HEAD: dict[float, tuple[float, float, float]] = {
    3.0: (5.5, 3.0, 6.5),
    4.0: (7.0, 4.0, 8.0),
    5.0: (8.5, 5.0, 10.0),
    6.0: (10.0, 6.0, 11.0),
    8.0: (13.0, 8.0, 15.0),
    10.0: (16.0, 10.0, 18.0),
    12.0: (18.0, 12.0, 20.0),
    16.0: (24.0, 16.0, 26.0),
    20.0: (30.0, 20.0, 33.0),
}

# ISO 10642: size -> theoretical max head diameter dk (countersink angle 90 degrees)
COUNTERSUNK_HEAD: dict[float, float] = {
    3.0: 6.72,
    4.0: 8.96,
    5.0: 11.2,
    6.0: 13.44,
    8.0: 17.92,
    10.0: 22.4,
    12.0: 26.88,
    16.0: 33.6,
    20.0: 40.32,
}

COUNTERBORE_DEPTH_ALLOWANCE = 0.4  # mm below the surface, a common choice; not normative


class HoleError(ValueError):
    pass


def _size(size: str | float) -> float:
    text = str(size).strip().upper().removeprefix("M")
    try:
        return float(text.replace(",", "."))
    except ValueError as exc:
        raise HoleError(f"not a metric screw size: {size!r}") from exc


@dataclass(frozen=True)
class ClearanceHole:
    size: str
    series: Series
    diameter: float
    standard: str = "ISO 273"

    def to_dict(self) -> dict:
        return asdict(self)


def clearance_hole(size: str | float, series: Series = "medium") -> ClearanceHole:
    d = _size(size)
    if d not in CLEARANCE_HOLES:
        sizes = ", ".join(f"M{k:g}" for k in CLEARANCE_HOLES)
        raise HoleError(f"M{d:g} is not in the ISO 273 table ({sizes})")
    index = {"fine": 0, "medium": 1, "coarse": 2}.get(series)
    if index is None:
        raise HoleError(f"series must be fine, medium or coarse, got {series!r}")
    return ClearanceHole(f"M{d:g}", series, CLEARANCE_HOLES[d][index])


@dataclass(frozen=True)
class Counterbore:
    size: str
    clearance_diameter: float
    counterbore_diameter: float
    head_height: float
    typical_depth: float
    standard: str = "ISO 4762 screw, DIN 974-1 counterbore, ISO 273 medium clearance"
    note: str = "typical_depth = head height + 0.4 mm; adjust if the drawing says otherwise"

    def to_dict(self) -> dict:
        return asdict(self)


def counterbore(size: str | float) -> Counterbore:
    d = _size(size)
    if d not in SOCKET_HEAD:
        raise HoleError(f"M{d:g} is not in the ISO 4762 table")
    _, k, cb = SOCKET_HEAD[d]
    return Counterbore(
        size=f"M{d:g}",
        clearance_diameter=CLEARANCE_HOLES[d][1],
        counterbore_diameter=cb,
        head_height=k,
        typical_depth=round(k + COUNTERBORE_DEPTH_ALLOWANCE, 2),
    )


@dataclass(frozen=True)
class Countersink:
    size: str
    clearance_diameter: float
    head_diameter: float
    angle_deg: float = 90.0
    standard: str = "ISO 10642 screw, ISO 273 medium clearance"
    note: str = "model the countersink at least to head_diameter so the head sits flush"

    def to_dict(self) -> dict:
        return asdict(self)


def countersink(size: str | float) -> Countersink:
    d = _size(size)
    if d not in COUNTERSUNK_HEAD:
        raise HoleError(f"M{d:g} is not in the ISO 10642 table")
    return Countersink(
        size=f"M{d:g}", clearance_diameter=CLEARANCE_HOLES[d][1], head_diameter=COUNTERSUNK_HEAD[d]
    )
