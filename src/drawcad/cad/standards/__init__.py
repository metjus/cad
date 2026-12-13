"""Engineering standards as data, so values never depend on recall.

`lookup(table, **kwargs)` is what the MCP tool `lookup_standard` calls.
"""

from __future__ import annotations

from typing import Any

from drawcad.cad.standards.holes import HoleError, clearance_hole, counterbore, countersink
from drawcad.cad.standards.threads import ThreadError, metric_thread
from drawcad.cad.standards.tolerances import (
    ToleranceError,
    fit_deviation,
    general_angle,
    general_linear,
    general_radius,
)

TABLES = {
    "metric_thread": "ISO 261/724 thread: designation='M4' or 'M8x1'",
    "clearance_hole": "ISO 273 clearance hole: size='M4', series='fine'|'medium'|'coarse'",
    "counterbore": "ISO 4762 / DIN 974-1 counterbore: size='M6'",
    "countersink": "ISO 10642 countersink: size='M6'",
    "general_tolerance": (
        "ISO 2768-1: tol_class='ISO 2768-m', value=mm, kind='linear'|'radius'|'angle'"
    ),
    "fit": "ISO 286: fit='H7', nominal=mm",
}


class StandardError(ValueError):
    pass


def lookup(table: str, **kwargs: Any) -> dict:
    try:
        if table == "metric_thread":
            return metric_thread(kwargs["designation"]).to_dict()
        if table == "clearance_hole":
            return clearance_hole(kwargs["size"], kwargs.get("series", "medium")).to_dict()
        if table == "counterbore":
            return counterbore(kwargs["size"]).to_dict()
        if table == "countersink":
            return countersink(kwargs["size"]).to_dict()
        if table == "general_tolerance":
            kind = kwargs.get("kind", "linear")
            functions = {"linear": general_linear, "radius": general_radius, "angle": general_angle}
            fn = functions.get(kind)
            if fn is None:
                raise StandardError(f"kind must be linear, radius or angle, got {kind!r}")
            value = float(kwargs["value"])
            unit = "deg" if kind == "angle" else "mm"
            return {
                "standard": "ISO 2768-1",
                "class": kwargs["tol_class"],
                "kind": kind,
                "value": value,
                "plus_minus": fn(value, kwargs["tol_class"]),
                "unit": unit,
            }
        if table == "fit":
            return fit_deviation(kwargs["fit"], float(kwargs["nominal"])).to_dict()
    except KeyError as exc:
        raise StandardError(f"{table}: missing argument {exc.args[0]!r}; {TABLES[table]}") from exc
    except (HoleError, ThreadError, ToleranceError) as exc:
        raise StandardError(str(exc)) from exc
    raise StandardError(f"unknown table {table!r}; available: {', '.join(TABLES)}")
