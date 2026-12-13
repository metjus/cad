"""ISO metric threads (ISO 261 sizes and pitches, ISO 724 basic dimensions)."""

from __future__ import annotations

import re
from dataclasses import asdict, dataclass

# ISO 261, coarse pitch series (first and second choice sizes up to M64)
COARSE_PITCH: dict[float, float] = {
    1.0: 0.25,
    1.2: 0.25,
    1.4: 0.3,
    1.6: 0.35,
    1.8: 0.35,
    2.0: 0.4,
    2.5: 0.45,
    3.0: 0.5,
    3.5: 0.6,
    4.0: 0.7,
    5.0: 0.8,
    6.0: 1.0,
    7.0: 1.0,
    8.0: 1.25,
    10.0: 1.5,
    12.0: 1.75,
    14.0: 2.0,
    16.0: 2.0,
    18.0: 2.5,
    20.0: 2.5,
    22.0: 2.5,
    24.0: 3.0,
    27.0: 3.0,
    30.0: 3.5,
    33.0: 3.5,
    36.0: 4.0,
    39.0: 4.0,
    42.0: 4.5,
    45.0: 4.5,
    48.0: 5.0,
    52.0: 5.0,
    56.0: 5.5,
    60.0: 5.5,
    64.0: 6.0,
}

DESIGNATION_RE = re.compile(r"^\s*M\s*(\d+(?:[.,]\d+)?)\s*(?:[xX×]\s*(\d+(?:[.,]\d+)?))?\s*$")


class ThreadError(ValueError):
    pass


@dataclass(frozen=True)
class MetricThread:
    designation: str
    nominal_diameter: float  # d = D
    pitch: float  # P
    coarse: bool
    minor_diameter_internal: float  # D1 = D - 1.082532 P (core diameter of the nut thread)
    minor_diameter_external: float  # d3 = d - 1.226869 P (bolt core)
    pitch_diameter: float  # d2 = d - 0.649519 P
    tap_drill: float  # usual tap drill: D - P

    def to_dict(self) -> dict:
        return asdict(self)


def _num(text: str) -> float:
    return float(text.replace(",", "."))


def metric_thread(designation: str) -> MetricThread:
    """Basic dimensions of an ISO metric thread, e.g. 'M4', 'M8x1', 'M10 x 1.25'."""
    match = DESIGNATION_RE.match(designation)
    if not match:
        raise ThreadError(f"not an ISO metric thread designation: {designation!r}")
    d = _num(match.group(1))
    if match.group(2):
        pitch = _num(match.group(2))
        coarse = COARSE_PITCH.get(d) == pitch
    else:
        if d not in COARSE_PITCH:
            raise ThreadError(
                f"M{d:g} has no coarse pitch in ISO 261; give the pitch, e.g. M{d:g}x1"
            )
        pitch = COARSE_PITCH[d]
        coarse = True
    if pitch <= 0 or pitch >= d / 2:
        raise ThreadError(f"pitch {pitch} is not plausible for M{d:g}")
    return MetricThread(
        designation=f"M{d:g}x{pitch:g}",
        nominal_diameter=d,
        pitch=pitch,
        coarse=coarse,
        minor_diameter_internal=round(d - 1.082532 * pitch, 3),
        minor_diameter_external=round(d - 1.226869 * pitch, 3),
        pitch_diameter=round(d - 0.649519 * pitch, 3),
        tap_drill=round(d - pitch, 2),
    )
