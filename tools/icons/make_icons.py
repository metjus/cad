#!/usr/bin/env python3
"""Generates the HybridCAD SVG icon set (original artwork).

Every icon is a 24x24 line icon drawn with stroke="currentColor" so the app
can recolour it. Run:  python3 tools/icons/make_icons.py <out_dir>
"""
import math
import os
import sys

FILL = 'fill="currentColor" fill-opacity="0.25" stroke="none"'
SOLID = 'fill="currentColor" stroke="none"'
DASH = 'stroke-dasharray="2 2"'
HI = 'stroke-width="2.4"'
THIN = 'stroke-width="1.2"'


def p(d, extra=""):
    return f'<path d="{d}" {extra}/>'


def circle(cx, cy, r, extra=""):
    return f'<circle cx="{cx:g}" cy="{cy:g}" r="{r:g}" {extra}/>'


def rect(x, y, w, h, rx=0, extra=""):
    r = f' rx="{rx:g}"' if rx else ""
    return f'<rect x="{x:g}" y="{y:g}" width="{w:g}" height="{h:g}"{r} {extra}/>'


def handle(x, y, s=2.8):
    return rect(x - s / 2, y - s / 2, s, s, 0, SOLID)


def f(v):
    return f"{v:.2f}".rstrip("0").rstrip(".")


def poly(pts, close=True):
    d = "M" + " L".join(f"{f(x)} {f(y)}" for x, y in pts)
    return d + ("Z" if close else "")


class Block:
    """Isometric box: top vertex (ox, oy), half width w, rise h, depth d."""

    def __init__(self, ox=12, oy=4, w=7, h=4, d=8):
        self.T = (ox, oy)
        self.R = (ox + w, oy + h)
        self.F = (ox, oy + 2 * h)
        self.L = (ox - w, oy + h)
        self.Rb = (ox + w, oy + h + d)
        self.Fb = (ox, oy + 2 * h + d)
        self.Lb = (ox - w, oy + h + d)

    def outline(self, extra=""):
        return p(poly([self.T, self.R, self.Rb, self.Fb, self.Lb, self.L]), extra) + \
            p(poly([self.L, self.F, self.R], False) + " " + poly([self.F, self.Fb], False), extra)

    def top(self):
        return poly([self.T, self.R, self.F, self.L])

    def left(self):
        return poly([self.L, self.F, self.Fb, self.Lb])

    def right(self):
        return poly([self.F, self.R, self.Rb, self.Fb])


B = Block()


def doc(x=6, y=3, w=12, h=18, fold=4):
    return p(f"M{x} {y}h{w-fold}l{fold} {fold}v{h-fold}H{x}Z") + p(f"M{x+w-fold} {y}v{fold}h{fold}")


def gear(cx=12, cy=12, ro=9, ri=6.8, teeth=6):
    pts = []
    for i in range(teeth):
        a = 2 * math.pi * i / teeth
        step = 2 * math.pi / teeth
        for da, r in ((-0.30, ri), (-0.17, ro), (0.17, ro), (0.30, ri)):
            ang = a + da * step * 1.6
            pts.append((cx + r * math.cos(ang), cy + r * math.sin(ang)))
    return p(poly(pts)) + circle(cx, cy, 2.8)


def letter(ch, x, y, s=3.0):
    """Stroke letters for axis labels, box (x, y) size s."""
    if ch == "X":
        return p(f"M{x} {y}l{s} {s}M{x+s} {y}l{-s} {s}", 'stroke-width="1.2"')
    if ch == "Y":
        return p(f"M{x} {y}l{s/2} {s/2}l{s/2} {-s/2}M{x+s/2} {y+s/2}v{s/2}", 'stroke-width="1.2"')
    if ch == "Z":
        return p(f"M{x} {y}h{s}l{-s} {s}h{s}", 'stroke-width="1.2"')
    raise ValueError(ch)


def edge_feature(rounded):
    """Block whose front-right top edge is chamfered or filleted (face filled)."""
    b = B
    k = 0.38
    Fp = (b.F[0] + k * (b.L[0] - b.F[0]), b.F[1] + k * (b.L[1] - b.F[1]))
    Rp = (b.R[0] + k * (b.T[0] - b.R[0]), b.R[1] + k * (b.T[1] - b.R[1]))
    Fd = (b.F[0], b.F[1] + 3.2)
    Rd = (b.R[0], b.R[1] + 3.2)
    if rounded:
        face = f"M{f(Fp[0])} {f(Fp[1])}L{f(Rp[0])} {f(Rp[1])}Q{f(b.R[0])} {f(b.R[1])} {f(Rd[0])} {f(Rd[1])}" \
               f"L{f(Fd[0])} {f(Fd[1])}Q{f(b.F[0])} {f(b.F[1])} {f(Fp[0])} {f(Fp[1])}Z"
    else:
        face = poly([Fp, Rp, Rd, Fd])
    outer = poly([b.T, Rp], False) + (f"Q{f(b.R[0])} {f(b.R[1])} {f(Rd[0])} {f(Rd[1])}" if rounded else f"L{f(Rd[0])} {f(Rd[1])}") + \
        poly([Rd, b.Rb, b.Fb, b.Lb, b.L, b.T], False).replace("M", "L", 1)
    inner = poly([b.L, Fp], False) + poly([Fd, b.Fb], False)
    return p(face, FILL) + p(face) + p(outer) + p(inner)


def iso_grid(top=(12, 4), w=10, h=5.77, n=3):
    t = top
    r = (t[0] + w, t[1] + h)
    b = (t[0], t[1] + 2 * h)
    l = (t[0] - w, t[1] + h)
    out = [p(poly([t, r, b, l]))]
    lerp = lambda a, c, k: (a[0] + (c[0] - a[0]) * k, a[1] + (c[1] - a[1]) * k)
    for i in range(1, n):
        k = i / n
        out.append(p(poly([lerp(t, r, k), lerp(l, b, k)], False), THIN))
        out.append(p(poly([lerp(t, l, k), lerp(r, b, k)], False), THIN))
    return "".join(out)


def cube_grid():
    b = B
    lerp = lambda a, c, k: (a[0] + (c[0] - a[0]) * k, a[1] + (c[1] - a[1]) * k)
    out = [b.outline()]
    for k in (1 / 3, 2 / 3):
        out.append(p(poly([lerp(b.T, b.R, k), lerp(b.L, b.F, k)], False), THIN))
        out.append(p(poly([lerp(b.T, b.L, k), lerp(b.R, b.F, k)], False), THIN))
    return "".join(out)


def ruler():
    a, b, c, d = (3, 16), (16, 3), (21, 8), (8, 21)
    out = [p(poly([a, b, c, d]))]
    for i, t in enumerate((0.2, 0.35, 0.5, 0.65, 0.8)):
        x = a[0] + (b[0] - a[0]) * t
        y = a[1] + (b[1] - a[1]) * t
        L = 3.2 if i % 2 == 0 else 2.0
        out.append(p(f"M{f(x)} {f(y)}l{f(L/1.414)} {f(L/1.414)}", THIN))
    return "".join(out)


yi = 12 - math.sqrt(27)  # circle intersection (circles at x=9 and x=15, r=6)
yb = 12 + math.sqrt(27)

small = Block(12, 6.7, 4, 2.3, 5)

ICONS = {
    # ---------------------------------------------------------------- File
    "file-new": doc() + p("M12 11v7M8.5 14.5h7"),
    "file-open": p("M3 19V5h6l2 2h8v4") + p("M3 19l3-8h16l-3 8Z"),
    "file-save": p("M12 3v11M8 10l4 4 4-4") + p("M4 15v5h16v-5"),
    "file-save-as": p("M9 3v11M5 10l4 4 4-4") + p("M3 15v5h9") + p("M14 21l.8-3.2 5.7-5.7 2.4 2.4-5.7 5.7Z"),
    "file-example": p("M4 3h7l3 3v3M4 3v17h4") + p("M11 3v3h3") + Block(16, 9.5, 5, 2.9, 6).outline(),
    "file-import-mesh": p("M10 6L21 8L20 18L9 17Z") +
        p("M15.5 7L14.5 17.5M9.5 11.5L20.5 13M10 6L20 18M15.5 7L20.5 13M9.5 11.5L14.5 17.5", THIN) +
        p("M2 12h5M4.5 9.5L7 12l-2.5 2.5"),
    "file-import-step": Block(15, 4.5, 6, 3.5, 7).outline() + p("M2 12h5M4.5 9.5L7 12l-2.5 2.5"),
    "insert-image": p("M3 5h18v14H3Z") + p("M3 16l5-5 4 4 3-3 6 6") + p("M16 9.5a1.5 1.5 0 1 0 0.01 0", THIN),
    "file-export": Block(9, 4.5, 6, 3.5, 7).outline() + p("M16 12h6M19.5 9.5L22 12l-2.5 2.5"),
    "file-preferences": gear(),
    "file-quit": p("M13 4H5v16h8") + p("M10 12h11M18 9l3 3-3 3"),
    # ---------------------------------------------------------------- Edit
    "edit-undo": p("M9 6L5 10l4 4") + p("M5 10h9.5a4.5 4.5 0 0 1 0 9H11"),
    "edit-redo": p("M15 6l4 4-4 4") + p("M19 10H9.5a4.5 4.5 0 0 0 0 9H13"),
    "edit-delete": p("M4 6h16M9 6V4h6v2") + p("M6 6l1 14h10l1-14") + p("M10 10v6M14 10v6"),
    "edit-feature": Block(10, 3, 6, 3.5, 7).outline() + p("M13 21l.8-3.2 6-6 2.4 2.4-6 6Z"),
    "edit-suppress": B.outline(DASH) + p("M4 21L20 3"),
    "edit-rollback": p("M15 3v18", HI) + p("M12.5 6H4.5M7 3.5L4.5 6 7 8.5") + rect(3.5, 13.5, 3, 3, 0, SOLID) + rect(8.5, 13.5, 3, 3, 0, SOLID) + rect(18, 13.5, 3, 3, 0, THIN),
    # ----------------------------------------------------------- Selection
    "select-object": p(Block(10, 3, 6, 3.5, 7).top(), FILL) + p(Block(10, 3, 6, 3.5, 7).left(), FILL) +
        p(Block(10, 3, 6, 3.5, 7).right(), FILL) + Block(10, 3, 6, 3.5, 7).outline() +
        p("M14.5 13.5l7 2.8-3 1.2-1.2 3Z"),
    "select-vertex": B.outline() + circle(12, 12, 2.5, SOLID),
    "select-edge": B.outline() + p("M12 12v8", HI),
    "select-face": p(B.top(), FILL) + B.outline(),
    "select-box": rect(3, 3, 14, 12, 0, DASH) + p("M13 11l8 3.2-3.4 1.4-1.4 3.4Z"),
    # -------------------------------------------------------------- Sketch
    "sketch-new": p("M2 15l10-5 10 5-10 5Z", THIN) + p("M12 15l.8-3.2 7-7 2.4 2.4-7 7Z"),
    "sketch-finish": p("M2 16l10-5 10 5-10 5Z", THIN) + p("M7.5 6.5l3 3 6-6"),
    "sketch-line": p("M5 19L19 5") + handle(5, 19) + handle(19, 5),
    "sketch-rectangle": rect(5, 7, 14, 10) + handle(5, 7) + handle(19, 17),
    "sketch-circle": circle(12, 12, 7.5) + circle(12, 12, 1.3, SOLID),
    "sketch-polygon": p("M12 4L20 9.5L17 19H7L4 9.5Z") + handle(12, 4) + handle(20, 9.5) + handle(17, 19) + handle(7, 19) + handle(4, 9.5),
    "sketch-construction": p("M4 20L20 4", DASH) + handle(4, 20) + handle(20, 4) + circle(12, 12, 5, DASH),
    "sketch-arc": p("M4 17a8 8 0 0 1 16 0") + handle(4, 17) + handle(12, 9) + handle(20, 17),
    "sketch-spline": p("M3 19C8 19 8 12 12 12S16 5 21 5") + handle(3, 19) + handle(12, 12) + handle(21, 5),
    "sketch-point": p("M12 5v14M5 12h14", THIN) + circle(12, 12, 2.2, SOLID),
    "sketch-trim": p("M3 6h18") + p("M12 3v3") + p("M12 6v5", DASH) +
        p("M9.5 17.5L14.5 12M14.5 17.5L9.5 12") + circle(8, 19.2, 2) + circle(16, 19.2, 2),
    "sketch-offset": p("M3 20C3 11 9 5 20 5") + p("M9 20C9 14 13 11 20 11") +
        p("M7.2 10.2l3.3 3.3", THIN) + p("M7.2 12.1v-1.9h1.9M10.5 11.6v1.9H8.6", THIN),
    "sketch-mirror": p("M12 3v18", DASH) + p("M9.5 7L4 17h5.5Z") + p("M14.5 7L20 17h-5.5Z"),
    "constraint-dimension": p("M5 5v14M19 5v14", THIN) + p("M5 12h14") + p("M8 10l-3 2 3 2M16 10l3 2-3 2"),
    "constraint-coincident": p("M4 6l8 6") + p("M12 12l6 8") + circle(12, 12, 2.5, SOLID),
    "constraint-horizontal": p("M3 16h18") + p("M8.5 9.5h7", HI),
    "constraint-vertical": p("M8 3v18") + p("M14.5 8.5v7", HI),
    "constraint-parallel": p("M4 17L12 5") + p("M12 19L20 7"),
    "constraint-perpendicular": p("M5 4v15h15") + p("M5 14.5h4.5V19"),
    "constraint-tangent": circle(10, 13.5, 6.5) + p("M2 7h20") + circle(10, 7, 1.8, SOLID),
    "constraint-equal": p("M4 8h16M4 16h16") + p("M11 10.5l2-5M11 18.5l2-5"),
    "constraint-midpoint": p("M3 17L21 7") + p("M12 7v10", THIN) + circle(12, 12, 2.3, SOLID),
    "constraint-concentric": circle(12, 12, 8) + circle(12, 12, 4) + circle(12, 12, 1.2, SOLID),
    "constraint-fix": rect(5.5, 11, 13, 9.5, 1.5) + p("M8.5 11V8a3.5 3.5 0 0 1 7 0v3") + p("M12 14.5v2.5"),
    # ------------------------------------------------------ Solid features
    "feature-extrude": p("M4 18l8-4 8 4-8 4Z", FILL) + p("M4 18l8-4 8 4-8 4Z") +
        p("M4 8l8-4 8 4-8 4Z") + p("M4 8v10M20 8v10", DASH) + p("M12 18V7.5M9.5 10l2.5-2.5 2.5 2.5"),
    "feature-revolve": p("M12 2v20", DASH) + p("M12 4H8v5l-2 2v5h6") + p("M5 18.5a7 2.5 0 0 0 14 0V16.4") + p("M17.2 18.2l1.8-1.8 1.8 1.8"),
    "feature-sweep": p("M2.5 18C2.5 8 16.5 12 16.5 5") + p("M7.5 18C7.5 13 21.5 15 21.5 5") +
        circle(5, 18, 2.5, FILL) + circle(5, 18, 2.5) + p("M16.5 5a2.5 1.2 0 0 1 5 0a2.5 1.2 0 0 1-5 0"),
    "feature-loft": p("M4 18l8-3.5 8 3.5-8 3.5Z") + p("M7 6a5 2.2 0 0 1 10 0a5 2.2 0 0 1-10 0") +
        p("M4 18L7 6M20 18L17 6"),
    "feature-fillet": edge_feature(True),
    "feature-chamfer": edge_feature(False),
    "feature-shell": p(B.top() + " M12 5.2L16.9 8L12 10.8L7.1 8Z", FILL + ' fill-rule="evenodd"') + B.outline() + p("M12 5.2L16.9 8L12 10.8L7.1 8Z") + p("M7.1 8v2.5L12 7.7l4.9 2.8V8M12 5.2v2.5", THIN),
    "feature-draft": p("M12 4l4 2-4 2-4-2Z") + p("M8 6L4 16l8 4 8-4-4-10") + p("M12 8v12"),
    "feature-hole": B.outline() + p("M8.5 8a3.5 2 0 0 0 7 0a3.5 2 0 0 1-7 0", FILL) + p("M8.5 8a3.5 2 0 0 1 7 0a3.5 2 0 0 1-7 0") + p("M8.5 8v2a3.5 2 0 0 1 7 0V8", THIN),
    "feature-pattern-linear": Block(6, 2.5, 3, 1.75, 3.5).outline() + Block(12, 6, 3, 1.75, 3.5).outline() +
        Block(18, 9.5, 3, 1.75, 3.5).outline() + p("M3 15.5l11 6", DASH) + p("M11.4 21.8l2.6-.3-.9-2.4"),
    "feature-pattern-circular": circle(12, 12, 1.2, SOLID) + circle(12, 5, 2) + circle(19, 12, 2) +
        circle(12, 19, 2) + circle(5, 12, 2) + p("M14.4 5.4A7 7 0 0 1 18.6 9.6") + p("M16.9 8.9l1.7.7.5-1.8"),
    "feature-mirror": p("M12 2v20", DASH) + Block(7, 7, 4, 2.3, 5).outline() + Block(17, 7, 4, 2.3, 5).outline(THIN),
    "feature-union": p(f"M12 {f(yi)}A6 6 0 1 1 12 {f(yb)}A6 6 0 1 1 12 {f(yi)}Z", FILL) +
        p(f"M12 {f(yi)}A6 6 0 1 1 12 {f(yb)}A6 6 0 1 1 12 {f(yi)}Z", HI),
    "feature-subtract": p(f"M12 {f(yi)}A6 6 0 1 0 12 {f(yb)}A6 6 0 0 1 12 {f(yi)}Z", FILL) +
        p(f"M12 {f(yi)}A6 6 0 1 0 12 {f(yb)}A6 6 0 0 1 12 {f(yi)}Z") + circle(15, 12, 6, DASH),
    "feature-intersect": circle(9, 12, 6) + circle(15, 12, 6) +
        p(f"M12 {f(yi)}A6 6 0 0 1 12 {f(yb)}A6 6 0 0 1 12 {f(yi)}Z", FILL),
    "feature-split": Block(12, 2, 7, 4, 3).outline() + Block(12, 10.5, 7, 4, 3).outline(),
    # ------------------------------------------------------------ Surfaces
    "surface-nurbs": p("M3 14C8 10 14 15 21 11L20 19C14 22 8 17 2 21Z") +
        p("M3 14L6 6L12 4L18 6L21 11", 'stroke-width="1" ' + DASH) + handle(6, 6, 2.4) + handle(12, 4, 2.4) + handle(18, 6, 2.4),
    "surface-patch": p("M4 7C9 4 15 8 20 5C21 10 19 14 21 18C15 20 9 16 3 19C5 15 3 11 4 7Z", FILL) +
        p("M4 7C9 4 15 8 20 5C21 10 19 14 21 18C15 20 9 16 3 19C5 15 3 11 4 7Z"),
    "surface-trim": p("M4 7C9 4 15 8 20 5C21 10 19 14 21 18C15 20 9 16 3 19C5 15 3 11 4 7Z"
                      "M15.5 12.5a3.5 3.5 0 1 0-7 0a3.5 3.5 0 1 0 7 0Z", FILL + ' fill-rule="evenodd"') +
        p("M4 7C9 4 15 8 20 5C21 10 19 14 21 18C15 20 9 16 3 19C5 15 3 11 4 7Z") + circle(12, 12.5, 3.5, DASH),
    "surface-extend": p("M3 8C7 6 11 9 14 7V18C11 19 7 16 3 18Z", FILL) + p("M3 8C7 6 11 9 14 7V18C11 19 7 16 3 18Z") +
        p("M14 7C17 5 19 8 21 7V18C19 17 17 19 14 18", DASH) + p("M15.5 12.5h4M18 10.5l2 2-2 2", THIN),
    "surface-thicken": p("M3 9C8 5 15 12 21 8V13C15 17 8 10 3 14Z", FILL) +
        p("M3 9C8 5 15 12 21 8") + p("M3 14C8 10 15 17 21 13") + p("M3 9v5M21 8v5"),
    # -------------------------------------------------------- Construction
    "construct-plane": p("M2 15l10-5 10 5-10 5Z", FILL) + p("M2 15l10-5 10 5-10 5Z", THIN) +
        p("M12 15V4M9.5 6.5L12 4l2.5 2.5"),
    "construct-axis": p("M4 20L18.5 5.5", DASH) + p("M13.5 5h5.5v5.5"),
    "construct-point": circle(12, 12, 4) + p("M12 4v16M4 12h16", THIN),
    # ------------------------------------------------------------- Inspect
    "inspect-measure": ruler(),
    "inspect-section": B.outline() + p("M8.5 6L15.5 10V18L8.5 14Z", FILL) + p("M8.5 6L15.5 10V18L8.5 14Z", HI.replace("2.4", "1.6")),
    # ---------------------------------------------------------------- View
    "view-fit": p("M3 8V3h5M16 3h5v5M21 16v5h-5M8 21H3v-5") + small.outline(),
    "view-iso": B.outline(),
    "view-top": p(B.top(), FILL) + B.outline(),
    "view-front": p(B.left(), FILL) + B.outline(),
    "view-right": p(B.right(), FILL) + B.outline(),
    "view-perspective": rect(3, 9, 12, 12) + rect(12, 4, 7, 7, 0, THIN) + p("M3 9l9-5M15 9l4-5M15 21l4-10"),
    "view-grid": iso_grid(),
    "view-axes": p("M12 14V4") + p("M12 14l-8 4.6") + p("M12 14l8 4.6") + circle(12, 14, 1.3, SOLID) +
        letter("Z", 14.5, 2.5) + letter("X", 1.5, 19.5) + letter("Y", 19.5, 19.5),
    "view-cube": cube_grid(),
    "view-history": rect(2, 8, 20, 8, 2) + rect(4.5, 10.5, 3, 3, 0, SOLID) + rect(9, 10.5, 3, 3, 0, SOLID) +
        rect(13.5, 10.5, 3, 3, 0, SOLID) + p("M18.3 5v14", HI),
    "view-parameters": rect(3, 5, 18, 14, 1.5) + p("M3 9.7h18M3 14.3h18M10 5v14", THIN),
    # ---------------------------------------------------------------- Help
    "help-search": circle(10, 10, 6) + p("M14.5 14.5L20 20"),
    "help-shortcuts": rect(2, 6, 20, 12, 2) +
        "".join(rect(x, 8.6, 1.8, 1.8, 0, SOLID) for x in (4.6, 7.8, 11.1, 14.4, 17.6)) +
        "".join(rect(x, 11.6, 1.8, 1.8, 0, SOLID) for x in (6.2, 9.5, 12.8, 16)) + p("M8 15.6h8"),
    "help-welcome": p("M3.5 11L12 4l8.5 7") + p("M6 9v11h12V9") + p("M10 20v-5h4v5"),
    "help-updates": p("M18.5 7.5A7.8 7.8 0 1 0 19.8 12") + p("M19 3.5v4.3h-4.3") + p("M12 8v7M9.5 12.5L12 15l2.5-2.5"),
    "help-logs": doc(5.5, 3, 13, 18, 4) + p("M8.5 10h7M8.5 13h7M8.5 16h7M8.5 19h4", THIN),
    "help-about": circle(12, 12, 9) + circle(12, 7.8, 1.2, SOLID) + p("M12 11v6.5"),
}

HEAD = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" '
        'stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round">')


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "icons"
    os.makedirs(out, exist_ok=True)
    for name, body in ICONS.items():
        with open(os.path.join(out, name + ".svg"), "w") as fh:
            fh.write(HEAD + body + "</svg>\n")
    print(f"{len(ICONS)} icons written to {out}")


if __name__ == "__main__":
    main()
