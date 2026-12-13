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


def _active_faces() -> set[Fingerprint]:
    from build123d import BuildPart

    ctx = BuildPart._get_context()
    if ctx is None or ctx.part is None:
        return set()
    try:
        return {fingerprint(f) for f in ctx.part.faces()}
    except Exception:  # an empty part has no faces yet
        return set()


@contextmanager
def feature(feature_id: str) -> Iterator[None]:
    before = _active_faces()
    yield
    after = _active_faces()
    _RECORDED.setdefault(feature_id, []).extend(sorted(after - before))


def recorded_features() -> dict[str, list[Fingerprint]]:
    return {k: list(v) for k, v in _RECORDED.items()}


def reset_features() -> None:
    _RECORDED.clear()
