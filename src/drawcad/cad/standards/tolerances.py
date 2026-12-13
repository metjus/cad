"""General tolerances (ISO 2768-1) and ISO 286 fits.

ISO 286 support is deliberately limited to the fits that cover most drawings:
holes H, G, F, JS and shafts f, g, h, js, k, m, n, p, grades IT5 to IT11,
nominal sizes up to 500 mm. Anything else raises ToleranceError so the
caller asks for explicit limits instead of guessing.
"""

from __future__ import annotations

import bisect
import re
from dataclasses import asdict, dataclass

# --- ISO 2768-1 -------------------------------------------------------------

# upper limits of the nominal size ranges for linear dimensions
LINEAR_RANGES = (3, 6, 30, 120, 400, 1000, 2000, 4000)
LINEAR = {
    "f": (0.05, 0.05, 0.1, 0.15, 0.2, 0.3, 0.5, None),
    "m": (0.1, 0.1, 0.2, 0.3, 0.5, 0.8, 1.2, 2.0),
    "c": (0.2, 0.3, 0.5, 0.8, 1.2, 2.0, 3.0, 4.0),
    "v": (None, 0.5, 1.0, 1.5, 2.5, 4.0, 6.0, 8.0),
}
# radii and chamfer heights: ranges 0.5-3, 3-6, over 6
RADIUS_RANGES = (3, 6, float("inf"))
RADIUS = {"f": (0.2, 0.5, 1.0), "m": (0.2, 0.5, 1.0), "c": (0.4, 1.0, 2.0), "v": (0.4, 1.0, 2.0)}
# angles, by length of the shorter leg: up to 10, 10-50, 50-120, 120-400, over 400 (degrees)
ANGLE_RANGES = (10, 50, 120, 400, float("inf"))
ANGLE = {
    "f": (1.0, 0.5, 1 / 3, 1 / 6, 1 / 12),
    "m": (1.0, 0.5, 1 / 3, 1 / 6, 1 / 12),
    "c": (1.5, 1.0, 0.5, 0.25, 1 / 6),
    "v": (3.0, 2.0, 1.0, 0.5, 1 / 3),
}

GENERAL_RE = re.compile(r"ISO\s*2768\s*-?\s*(?:1\s*-?\s*)?([fmcv])", re.IGNORECASE)


class ToleranceError(ValueError):
    pass


def general_class(text: str) -> str:
    """'ISO 2768-m' -> 'm'; also accepts 'ISO 2768-mK' and bare 'm'."""
    text = text.strip()
    if text.lower() in LINEAR:
        return text.lower()
    match = GENERAL_RE.search(text)
    if not match:
        raise ToleranceError(f"not an ISO 2768 general tolerance: {text!r}")
    return match.group(1).lower()


def _range_index(ranges: tuple, value: float, lower_limit: float) -> int:
    if value < lower_limit:
        raise ToleranceError(f"{value} mm is below the ISO 2768 range (from {lower_limit} mm)")
    index = bisect.bisect_left(ranges, value)
    if index >= len(ranges):
        raise ToleranceError(f"{value} mm is above the ISO 2768 range")
    return index


def general_linear(value: float, tol_class: str) -> float:
    """Permissible deviation (+/-) for a linear dimension."""
    c = general_class(tol_class)
    dev = LINEAR[c][_range_index(LINEAR_RANGES, abs(value), 0.5)]
    if dev is None:
        raise ToleranceError(f"ISO 2768-{c} defines no tolerance for {value} mm")
    return dev


def general_radius(value: float, tol_class: str) -> float:
    c = general_class(tol_class)
    return RADIUS[c][_range_index(RADIUS_RANGES, abs(value), 0.5)]


def general_angle(shorter_leg: float, tol_class: str) -> float:
    """Permissible deviation (+/-) of an angle in degrees."""
    c = general_class(tol_class)
    return ANGLE[c][_range_index(ANGLE_RANGES, abs(shorter_leg), 0.0)]


# --- ISO 286 ----------------------------------------------------------------

# upper limits of the nominal size steps (over previous, up to and including)
STEPS = (3, 6, 10, 18, 30, 50, 80, 120, 180, 250, 315, 400, 500)

# standard tolerance grades in micrometres, ISO 286-1 table 1
IT = {
    5: (4, 5, 6, 8, 9, 11, 13, 15, 18, 20, 23, 25, 27),
    6: (6, 8, 9, 11, 13, 16, 19, 22, 25, 29, 32, 36, 40),
    7: (10, 12, 15, 18, 21, 25, 30, 35, 40, 46, 52, 57, 63),
    8: (14, 18, 22, 27, 33, 39, 46, 54, 63, 72, 81, 89, 97),
    9: (25, 30, 36, 43, 52, 62, 74, 87, 100, 115, 130, 140, 155),
    10: (40, 48, 58, 70, 84, 100, 120, 140, 160, 185, 210, 230, 250),
    11: (60, 75, 90, 110, 130, 160, 190, 220, 250, 290, 320, 360, 400),
}

# shaft fundamental deviations in micrometres, ISO 286-2
# upper deviation es (shaft below zero line)
SHAFT_ES = {
    "f": (-6, -10, -13, -16, -20, -25, -30, -36, -43, -50, -56, -62, -68),
    "g": (-2, -4, -5, -6, -7, -9, -10, -12, -14, -15, -17, -18, -20),
    "h": (0,) * 13,
}
# lower deviation ei (shaft above zero line); k is valid for grades 4 to 7
SHAFT_EI = {
    "k": (0, 1, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4, 5),
    "m": (2, 4, 6, 7, 8, 9, 11, 13, 15, 17, 20, 21, 23),
    "n": (4, 8, 10, 12, 15, 17, 20, 23, 27, 31, 34, 37, 40),
    "p": (6, 12, 15, 18, 22, 26, 32, 37, 43, 50, 56, 62, 68),
}

FIT_RE = re.compile(r"^\s*([A-Za-z]{1,2})\s*(\d{1,2})\s*$")


@dataclass(frozen=True)
class FitDeviation:
    fit: str
    nominal: float
    upper: float  # mm
    lower: float  # mm
    standard: str = "ISO 286"

    def to_dict(self) -> dict:
        return asdict(self)


def _step(nominal: float) -> int:
    if nominal <= 0 or nominal > STEPS[-1]:
        raise ToleranceError(f"ISO 286 support covers sizes up to {STEPS[-1]} mm, got {nominal}")
    return bisect.bisect_left(STEPS, nominal)


def fit_deviation(fit: str, nominal: float) -> FitDeviation:
    """Upper and lower deviation in mm, for example fit_deviation('H7', 10)."""
    match = FIT_RE.match(fit)
    if not match:
        raise ToleranceError(f"not an ISO 286 tolerance class: {fit!r}")
    letter, grade = match.group(1), int(match.group(2))
    if grade not in IT:
        raise ToleranceError(f"grade IT{grade} is not supported (IT5 to IT11)")
    i = _step(nominal)
    it = IT[grade][i]
    is_hole = letter.isupper()
    key = letter.lower()

    if key == "js":
        upper, lower = it / 2, -it / 2
    elif key in SHAFT_ES:
        es = SHAFT_ES[key][i]
        upper, lower = es, es - it
    elif key in SHAFT_EI and not is_hole:
        if key == "k" and grade > 7:
            raise ToleranceError("k is supported for grades up to IT7")
        ei = SHAFT_EI[key][i]
        upper, lower = ei + it, ei
    else:
        raise ToleranceError(
            f"{fit} is not supported; supported: holes H G F JS, shafts f g h js k m n p"
        )
    if is_hole and key != "js":
        # holes H, G, F mirror shafts h, g, f: EI = -es
        upper, lower = -lower, -upper

    def mm(um: float) -> float:
        return round(um / 1000, 4) + 0.0

    return FitDeviation(fit=f"{letter}{grade}", nominal=nominal, upper=mm(upper), lower=mm(lower))
