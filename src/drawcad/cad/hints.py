"""Plain advice for the build errors that AIs run into most often with build123d.

The advice is appended to the error text that the AI reads, so a repair starts
from the likely cause instead of guessing.
"""

from __future__ import annotations

import re

HINTS: list[tuple[str, str]] = [
    (
        r"BRep_API: command not done|StdFail_NotDone|fillet|chamfer",
        "Fillets and chamfers fail when the radius is too large for the adjacent faces or the "
        "edge selection is wrong. Apply them last, select only the intended edges (filter by "
        "position or axis, print the count with len()), and check the radius against the "
        "thinnest neighbouring wall.",
    ),
    (
        r"Null TopoDS_Shape|is null|BOPAlgo|boolean",
        "A boolean operation failed. Make the tool body overlap the part clearly (extend cuts "
        "0.01-1 mm beyond the faces they open), avoid faces that only touch, and avoid "
        "coincident faces between the part and the tool.",
    ),
    (
        r"NameError: name '(\w+)' is not defined",
        "A name is not defined: check the spelling, define the parameter in the parameter "
        "block, and import build123d with 'from build123d import *'.",
    ),
    (
        r"unexpected keyword argument|got multiple values for argument|missing \d+ required",
        "A build123d function was called with wrong arguments. Use the signatures from the "
        "build123d-modeling skill (e.g. Hole(radius, depth), Box(length, width, height, "
        "align=...), CounterBoreHole(radius, counter_bore_radius, counter_bore_depth)).",
    ),
    (
        r"No pending|pending (edges|faces|wires)|has no (part|sketch)",
        "An operation found nothing to work on: a sketch or a selection was empty. Create "
        "the sketch inside the BuildSketch on the right plane before extrude/revolve, and "
        "make sure selections are not empty.",
    ),
    (
        r"separate solids|contains \d+ separate|no solid",
        "The result is not one connected solid. A feature floats free of the body (wrong "
        "location or sign of an offset) or a cut splits the part. Check positions with "
        "measure and make every added feature overlap the body.",
    ),
    (
        r"not closed|free edges|invalid",
        "The solid is not watertight. Avoid zero-thickness walls, faces that only touch, and "
        "features that end exactly on another face; give them a small overlap.",
    ),
    (
        r"ZeroDivisionError|math domain error",
        "A derived value divides by zero or takes a square root of a negative number; check "
        "the formulas between the parameters.",
    ),
    (
        r"time limit",
        "The model is too slow. Avoid huge pattern counts, sweeps along complex paths and "
        "threads modelled as helices (model threads at their core/nominal diameter).",
    ),
]


def hints_for(text: str | None) -> list[str]:
    if not text:
        return []
    out: list[str] = []
    for pattern, hint in HINTS:
        if re.search(pattern, text, re.IGNORECASE) and hint not in out:
            out.append(hint)
    return out[:3]
