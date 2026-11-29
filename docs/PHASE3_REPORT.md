# Phase 3 report: complete alpha

Version: **0.3.0-alpha** (CI also builds 0.2.7-alpha to test the in-app update to 0.3.0).
Date: 2026-11-29. Branch: `claude/project-thread-9yonsn`, pull request #5.

Phase 3 turns the Phase 2 modeller into a usable alpha: parts can be
exported for printing and for other CAD tools, sketches can be edited on the
canvas, more solid tools exist, parts can be measured and cut open in the
view, and a picture can be traced over at its real scale. The owner asked
for one alpha build instead of small interim installers; the internal steps
0.2.4 to 0.2.7 were not handed out.

## 1. What was implemented

### Owner bug fixed first
- Two sketch shapes that touch or overlap gave "Profiles cross or touch".
  The sketch is now split into regions (OCCT general fuse), regions that
  share an edge are merged into one face, nested shapes still make holes.
  Edge names follow the split, so later steps keep their references.

### Export (File menu)
- **Export STL…** (Ctrl+Shift+E): Low / Medium / High quality (0.2 / 0.05 /
  0.01 mm deviation, 30 / 15 / 6 degrees), binary or ASCII. Exports the
  selected bodies, or every body when nothing is selected.
- **Export STEP…**: exact B-Rep, AP214, millimetres.
- Sketches, mesh references and pictures are never exported.

### Sketch editing on the canvas
- Select tool (also Esc after drawing). Hover highlight, click to select,
  drag to move, drag grips to reshape (rectangle corners, circle centre and
  rim, polygon corners). Snap step applies, Ctrl is free. One undo step per
  drag.
- The selected rectangle shows width and height, a circle its diameter.
  Click a value to type a number or an expression; invalid values are
  refused and leave no undo step.
- Delete / Backspace removes the selected shape.
- Values set by an expression are never overwritten by dragging.
- Double-click a sketch in the model to edit it; an existing sketch opens in
  Select, a new one in Rectangle.

### Solids
- Extrude **Direction**: One Side, Symmetric, Two Sides (second distance).
  Changeable later in Properties.
- **Revolve** (Shift+R) about the sketch's horizontal or vertical axis, any
  angle up to 360 degrees, New Body / Join / Cut / Intersect. Profiles that
  touch or cross the axis are refused. Faces are named like extrude faces.
- Expressions accept `deg`.

### Inspect menu
- **Measure** (M): panel that follows the selection. One item: point,
  length (+ radius/diameter for arcs), area (+ radius for cylinders, normal
  for flat faces), volume and area of a body. Two items (Shift+click):
  minimum distance with ΔX/ΔY/ΔZ, drawn in the view, and the angle between
  two flat faces or two straight edges.
- **Section View** (Ctrl+Shift+C): XY / XZ / YZ plane with offset, other
  side on request, cut faces filled in orange. Only the view is cut.

### Reference pictures
- File > **Insert Reference Picture…**: PNG / JPEG on XY, XZ or YZ.
- Properties: plane, offset, centre, width (height follows), opacity
  slider, visible, Calibrate…, Delete.
- **Calibrate**: two clicks on the picture plus the real distance; the
  picture is scaled about the first point.
- Stored inside the project (base64), part of undo, never selectable or
  exported.

### Project format
- Format version 3 (revolve, extrude direction, pictures). Older builds
  refuse such files with "saved by a newer HybridCAD".

## 2. What works (verified)

Automated, on Linux (Xvfb) and in Windows CI (Mesa llvmpipe), 100 tests:
- Kernel: sketch regions, export (triangle count by quality, binary size,
  STEP read-back volume), extrude with start offset, revolve (volume, caps,
  axis check), measure (area, volume, diameter, distance, angle).
- Document: save/load of extrude direction, revolve, pictures; picture
  calibration maths; undo of picture changes.
- UI without a window: export commands and files, sketch editor (select,
  move, corner drag across the fixed corner, rim drag, dimension typing,
  rejected values, expression protection, Delete, Esc chain), revolve
  command, measure and section commands, picture insert / calibrate / undo /
  save / reopen / delete.
- UI smoke test in a real window with real mouse events: corner drag to
  50 x 40 mm, shape move by 5 mm, click on the width label and typing 70,
  Delete, double-click to edit a sketch, revolve + symmetric cut, measuring
  two top faces 20 mm apart, section clip on and off, picture opacity and
  calibration clicks.

Not verified by me: the look on a real Windows GPU, and the native file and
input dialogs (they are switched off in automated runs).

## 3. Tests

`ctest` runs 100 tests (kernel, document, UI, smoke). New test files:
`tests/test_export.cpp`, `tests/test_measure.cpp`; new cases in
`test_sketch.cpp`, `test_document_io.cpp`, `test_ui.cpp` and the smoke test.

## 4. Screenshots

- Selected rectangle with grips and dimensions: `docs/images/p3_18_sketch_edit.png`
- Revolved flange with a symmetric cut: `docs/images/p3_20_revolve_symmetric_cut.png`
- Distance between two faces: `docs/images/p3_21_measure.png`
- Section view through two blocks: `docs/images/p3_22_section.png`
- Circle traced over a calibrated picture: `docs/images/p3_23_reference_picture.png`

## 5. Limits and deviations

- Sketches still have no constraints (parallel, perpendicular, equal ...),
  no arcs or open lines. Polygon side lengths are not shown as dimensions.
- Dimensions on the canvas are plain values next to the edge, without
  dimension lines and arrows.
- Revolve axis is a sketch axis only, not any edge or line.
- No "extrude up to face" and no taper.
- Section planes are XY / XZ / YZ with an offset, not any face or angle.
- Measure results are not saved in the project.
- Pictures go on the three standard planes only (not on a body face), no
  rotation.
- The installer still lacks the Qt and OCCT licence texts; they must be
  added before any public release.

## 6. Known issues

- With the 1 mm snap step the grid is dense and darkens a picture when
  zoomed out; a larger snap step (box in the sketch bar) gives a lighter
  grid.

## 7. How to build, install, update

Unchanged (`docs/UPDATES.md`). The Windows installer is the CI artifact
`HybridCAD-0.3.0-alpha-windows-x64-installer`.

## 8. Next steps (Phase 4 proposal, needs approval)

1. Owner test of 0.3.0 and fixes.
2. Sketch constraints and dimensions with a solver, lines and arcs.
3. Pattern / mirror, shell, hole.
4. Installer licence texts and the first public release (needs OK).
