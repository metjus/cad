"""Test bracket: plate with two through holes and a pocket."""
from build123d import *

from drawcad_kit import check, feature

# === PARAMETERS (mm) ===
LENGTH = 120.0          # [D1] overall length
WIDTH = 40.0            # [D2] width
THICKNESS = 10.0        # [D3] plate thickness
HOLE_D = 6.6            # [D4] mounting hole diameter
HOLE_X = 15.0           # [D5] hole distance from the left edge
POCKET_DEPTH = 4.0      # [D6] pocket depth
# === END PARAMETERS ===

HOLE_PITCH = LENGTH - 2 * HOLE_X


def build() -> Part:
    with BuildPart() as p:
        with feature("F1"):
            Box(LENGTH, WIDTH, THICKNESS, align=(Align.MIN, Align.MIN, Align.MIN))
        with feature("F2"):
            with Locations((HOLE_X, WIDTH / 2, THICKNESS), (HOLE_X + HOLE_PITCH, WIDTH / 2, THICKNESS)):
                Hole(HOLE_D / 2)
        with feature("F3"):
            with Locations((LENGTH / 2, WIDTH / 2, THICKNESS)):
                Box(30, 20, POCKET_DEPTH, align=(Align.CENTER, Align.CENTER, Align.MAX),
                    mode=Mode.SUBTRACT)
    return p.part


CHECKS = [
    check.bbox("D1", axis="X"),
    check.bbox("D2", axis="Y"),
    check.thickness("D3", at=(5, 5, 5), direction="Z"),
    check.diameter("D4", near=(15, 20, 5), axis="Z"),
    check.distance("D5", a=check.plane("X", 0), b=check.hole_axis(near=(15, 20, 5)), axis="X"),
    check.depth("D6", at=(60, 20, 10), direction="-Z"),
    check.distance("D7", a=check.hole_axis(near=(15, 20, 5)),
                   b=check.hole_axis(near=(105, 20, 5))),
]

if __name__ == "__main__":
    export_step(build(), "model.step")
