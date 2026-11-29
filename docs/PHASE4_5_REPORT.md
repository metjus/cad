# Phase 4 and 5 report: constraints, advanced steps, patterns, parameters

Version: **0.5.0-alpha** (CI also builds 0.3.0-alpha to test the in-app
update to 0.5.0). Date: 2026-11-29. Branch: `claude/project-thread-9yonsn`,
pull request #5.

The owner approved Phases 4 and 5 together and asked for one alpha build
with one check list. Phase 4 adds real sketching (lines, arcs, rules and
dimensions with a solver) and the advanced solid steps. Phase 5 adds
patterns, mirror, construction planes and axes, a parameter manager and
partial recompute. The full list of changes is in `CHANGELOG.md`
(0.5.0-alpha).

## 1. What was implemented

### Sketch
- Line (L) and Arc (A) tools, point snapping, automatic Coincident and
  Horizontal / Vertical rules while drawing, closing a chain on its first
  point.
- Construction lines and arcs (X), shown dashed, not part of profiles.
- Rules: Coincident (also point on curve), Horizontal, Vertical, Parallel,
  Perpendicular, Equal, Tangent, Midpoint, Concentric, Fix.
- Dimensions: one Dimension command (D) that picks length, distance,
  point-line distance, parallel-line distance, angle, diameter or radius
  from the selection; plus Horizontal / Vertical Distance. Values are
  parameters of the sketch and take expressions.
- Degrees of freedom in the sketch status, fully defined geometry in white,
  conflicting or redundant rules refused with a message.
- Open chains are kept for sweep paths and revolve axes.

### Solid steps
- Shell, Draft, Sweep, Loft (smooth or ruled), Combine (join / cut /
  intersect two bodies, tool optionally kept).
- Linear and Circular Pattern and Mirror, each of the whole body or of one
  step (the step's tool shape is repeated, so a patterned hole stays a
  hole).

### Construction geometry
- Construction planes (offset + tilt from XY / XZ / YZ, or offset from a
  flat face) and axes (X / Y / Z, straight or circular edge, cylinder or
  cone face). Sketches, Mirror, Revolve and Circular Pattern can use them.

### Parameters and recompute
- Parameter manager with name, expression, value, comment and "used by";
  rename updates every expression that uses the name; delete is refused
  while the parameter is used.
- Partial recompute: each step has a cache key from its definition, its
  parameter values and the keys of the steps it depends on; unchanged steps
  are reused.
- Topological naming: face names propagate through every new step; edges
  are named by their two adjacent faces; copies get `@N`, mirror images
  `@M`.

### Solver
- Own damped Gauss-Newton solver with Jacobian rank analysis (DOF,
  redundancy, conflicts), solved per independent group. This deviates from
  ADR-005 (PlaneGCS); the reasons and the benchmark are recorded in
  `docs/TECH_DECISIONS.md`.

## 2. What works (verified)

Automated, on Linux (Xvfb); Windows CI runs the same suite. 126 tests:
- Kernel and document: shell (volume, open rim faces), draft (angle,
  names kept), sweep, loft, combine, construction planes and axes, linear
  and circular patterns of a body and of holes, mirror of a body and of a
  step, edge references surviving an upstream width change, save and
  reopen of every new step, partial recompute (only changed steps rebuilt),
  parameter rename / delete / comments.
- Solver and sketch: small non-linear systems, DOF and redundancy, closed
  and open line chains, a rectangle becoming fully constrained, parallel /
  perpendicular / equal / angle, a slot from arcs and lines with tangents,
  conflicting and repeated rules refused, save and reopen, revolve about a
  sketch line.
- UI without a window: drawing lines and arcs, every rule and dimension
  command, construction toggle, shell / pattern / mirror / planes and the
  parameter manager from the UI.
- UI smoke test in a real window with real mouse clicks: drawing a closed
  4-line shape, two dimensions until "Fully constrained", typing 60 into
  the dimension field; then shell, construction plane, pattern and mirror.

Benchmark: a 200-line sketch with 400 rules recomputes in 0.06 s; adding
the 400 rules one by one takes 5.9 s in total.

Not verified by me: the look and speed on a real Windows GPU, and the
native file and input dialogs (switched off in automated runs).

## 3. Tests

New files `tests/test_constraints.cpp` and `tests/test_features45.cpp`;
new cases in `test_ui.cpp` and the smoke test (sections 24 and 25).

## 4. Screenshots

- Sketch with lines, rules and two dimensions: `docs/images/p45_24_constraints.png`
- Shelled tray, patterned and mirrored, with a construction plane:
  `docs/images/p45_25_shell_pattern_mirror.png`

## 5. Limits and deviations

- Own constraint solver instead of PlaneGCS (see ADR-005 deviation). Adding
  rules to very large sketches (hundreds of rules) takes a noticeable
  moment per rule.
- No Hole step (counterbore, countersink, thread); a circle with Extrude Cut
  does a plain hole.
- No trim / extend / offset / fillet tools inside the sketch, no splines in
  sketches.
- Dimensions on the canvas are values next to the geometry, without
  dimension lines and arrows.
- Patterns along a path or on a sketch's points are not available.
- Sweep has no twist or guide rail; loft has no guide curves.
- Draft needs a flat fixed face.
- The installer still lacks the Qt and OCCT licence texts; they must be
  added before any public release.

## 6. Known issues

- Rules can only be deleted in Properties, not by selecting the rule label
  on the canvas.
- The status bar keeps the last hint ("Sketch finished ...") until the
  next action.

## 7. How to build, install, update

Unchanged (`docs/UPDATES.md`). The Windows installer is the CI artifact
`HybridCAD-0.5.0-alpha-windows-x64-installer`.

## 8. Next steps (proposal, needs approval)

1. Owner test of 0.5.0 and fixes.
2. Hole step, sketch trim / offset / fillet.
3. Drawings (2D views with dimensions) or assemblies, whichever the owner
   needs first.
4. Installer licence texts and the first public release (needs OK).
