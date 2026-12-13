---
name: build123d-modeling
description: Reliable build123d (0.14) patterns for single machined or printed parts in DrawCAD model.py files, with the usual pitfalls and OpenCascade error meanings.
---

# Modelling with build123d

## Coordinate system

- Units mm. Put the part in the positive octant with one corner at the origin unless the
  drawing's datum suggests otherwise (e.g. a turned part: axis on Z). Then drawing positions
  measured from the left/front/bottom edge are plain coordinates, and CHECKS stay simple.
- `Box(l, w, h, align=(Align.MIN, Align.MIN, Align.MIN))` puts the box from (0,0,0) to (l,w,h).
- Orient the part like the drawing: the drawing's front view looks along +Y (seen from -Y),
  with X to the right and Z up; the top view looks down -Z. `draw_views` and `render_views`
  use exactly these directions, so a part modelled in another orientation will not line up
  with the drawing in the overlay.

## Builder mode skeleton

```python
with BuildPart() as p:
    with feature("F1"):
        Box(LENGTH, WIDTH, THICKNESS, align=(Align.MIN, Align.MIN, Align.MIN))
    with feature("F2"):
        with Locations((HOLE_X, WIDTH / 2, THICKNESS)):
            Hole(HOLE_D / 2)  # through, drilled along -Z from the location
    with feature("F3"):
        with Locations((x, y, THICKNESS)):
            Box(
                30,
                20,
                POCKET_DEPTH,
                align=(Align.CENTER, Align.CENTER, Align.MAX),
                mode=Mode.SUBTRACT,
            )
return p.part
```

- Holes: `Hole(radius, depth=None)` (through when depth is None), `CounterBoreHole(radius,
  counter_bore_radius, counter_bore_depth, depth=None)`, `CounterSinkHole(radius,
  counter_sink_radius, depth=None, counter_sink_angle=82)`; set `counter_sink_angle=90` for
  ISO 10642. Note: these take RADII. They drill along -Z of the current location's plane, so
  place the location on the entry face.
- Holes on other faces: `with Locations(Plane.XZ.offset(...))` or select a face:
  `with Locations(p.faces().sort_by(Axis.X)[-1]):` then local coordinates on that face.
- Patterns: `GridLocations(x_spacing, y_spacing, x_count, y_count)`,
  `PolarLocations(radius, count, start_angle=0)`, or several points in one `Locations(...)`.
- Profiles: `with BuildSketch(Plane.XY.offset(z)):` draw `Rectangle`, `Circle`, `SlotCenterToCenter`,
  `Polygon`, `make_face` from `BuildLine`; then `extrude(amount=...)` or
  `extrude(amount=..., mode=Mode.SUBTRACT)`. Turned parts: sketch half profile on `Plane.XZ`
  and `revolve(axis=Axis.Z)`.
- Threads: model the hole at the core diameter from analysis (`lookup_standard`
  metric_thread minor_diameter_internal); do not model helices.

## Fillets and chamfers (always last)

- `fillet(edges, radius)`, `chamfer(edges, length)`. Select edges precisely:
  `p.edges().filter_by(Axis.Z)` (vertical edges), `p.edges().group_by(Axis.Z)[-1]` (top edges),
  `p.edges(Select.LAST)` (edges made by the last operation).
- A fillet larger than the adjacent face fails with "BRep_API: command not done": the radius
  or edge selection is wrong; check the selection count first.
- Fillet before holes only if the drawing's hole sits on a filleted area anyway; otherwise
  holes first, fillets last.

## Selecting things

- `p.faces().sort_by(Axis.Z)[-1]` top face; `.filter_by(GeomType.CYLINDER)`;
  `.group_by(Axis.Z)` groups by height. Prefer sort/group/filter over hard-coded indices.

## Errors and what they mean

- "StdFail_NotDone" / "command not done": the boolean or fillet failed; usually a
  degenerate size (zero or negative), a tangent coincidence, or a fillet too large.
- Result has 2 solids: a cut split the part or an added feature does not touch the body.
  Check positions.
- "No pending ... to extrude": the sketch was empty or on the wrong plane.
- Coincident faces in a SUBTRACT can leave a paper-thin skin: extend the cutting tool 0.01
  past the face it should open (keep the parameter itself exact).
