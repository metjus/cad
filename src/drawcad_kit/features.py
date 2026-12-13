"""Record which faces each modelling step (feature) created.

Usage inside model.py:

    with BuildPart() as p:
        with feature("F1"):
            Box(100, 40, 10)
        with feature("F2"):
            with Locations((20, 0, 0)):
                Hole(3)

On exit, the faces present in the active BuildPart that were not there on
entry are recorded for the feature id. Faces are stored as geometric
fingerprints, so they can be matched on the final part later. A face that a
later step modifies (for example by a fillet) may no longer match; this is
only used for colouring, never for verification.
"""

from __future__ import annotations

from collections.abc import Iterator
from contextlib import contextmanager

Fingerprint = tuple[str, float, float, float, float]

_RECORDED: dict[str, list[Fingerprint]] = {}


def fingerprint(face) -> Fingerprint:
    c = face.center()
    return (
        str(face.geom_type).split(".")[-1],
        round(face.area, 3),
        round(c.X, 3),
        round(c.Y, 3),
        round(c.Z, 3),
    )


def surface_key(face) -> tuple:
    """Identity of the underlying surface, independent of the face's trimming.

    A face whose surface already existed before a step was only trimmed by
    that step (e.g. the top face around a new pocket); it was not created by it.
    """
    kind = str(face.geom_type).split(".")[-1]
    try:
        if kind == "PLANE":
            n = face.normal_at(face.center()).normalized()
            d = n.dot(face.center())
            return (kind, round(n.X, 4), round(n.Y, 4), round(n.Z, 4), round(d, 3))
        if kind == "CYLINDER":
            axis = face.axis_of_rotation
            direction = axis.direction.normalized()
            p = axis.position
            foot = p - direction * p.dot(direction)  # axis point closest to the origin
            sign = 1 if (direction.X, direction.Y, direction.Z) >= (0, 0, 0) else -1
            return (
                kind,
                round(face.radius, 4),
                *(round(sign * c, 4) for c in (direction.X, direction.Y, direction.Z)),
                round(foot.X, 3),
                round(foot.Y, 3),
                round(foot.Z, 3),
            )
    except Exception:
        pass
    return ("FACE", *fingerprint(face))


def _active_faces() -> list:
    from build123d import BuildPart

    ctx = BuildPart._get_context()
    if ctx is None or ctx.part is None:
        return []
    try:
        return list(ctx.part.faces())
    except Exception:  # an empty part has no faces yet
        return []


@contextmanager
def feature(feature_id: str) -> Iterator[None]:
    before = _active_faces()
    before_prints = {fingerprint(f) for f in before}
    before_surfaces = {surface_key(f) for f in before}
    yield
    created = [
        fingerprint(f)
        for f in _active_faces()
        if fingerprint(f) not in before_prints and surface_key(f) not in before_surfaces
    ]
    _RECORDED.setdefault(feature_id, []).extend(sorted(created))


def recorded_features() -> dict[str, list[Fingerprint]]:
    return {k: list(v) for k, v in _RECORDED.items()}


def reset_features() -> None:
    _RECORDED.clear()
