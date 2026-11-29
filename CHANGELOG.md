# Changelog

## 0.5.0-alpha — unreleased

Phases 4 and 5 in one alpha build. Built on top of 0.3.0-alpha; no interim
installers were handed out.

### Sketch: lines, arcs and constraints

- New sketch tools **Line** (L) and **Arc** (A). Lines chain from click to
  click; clicking the first point again closes the shape. Points snap to
  existing points, and new lines get automatic Coincident and
  Horizontal / Vertical rules. Polygon moved to P.
- **Construction geometry** (X): selected lines and arcs become dashed
  helper geometry that is not part of the profile.
- **Rules** (second sketch toolbar row and the Sketch menu): Coincident,
  Horizontal (H), Vertical (V), Parallel, Perpendicular, Equal (=),
  Tangent (T), Midpoint, Concentric, Fix.
- **Dimension** (D) picks the type from the selection: line length,
  distance between two points, point to line, two parallel lines, angle
  between two lines, circle diameter, arc radius. Horizontal and Vertical
  Distance are separate commands. The value field opens at once and takes
  a number or an expression.
- The status bar of the sketch shows "Under-constrained: N degrees of
  freedom left", "Fully constrained" or "Over-constrained".
  Fully defined geometry is drawn in white.
- A rule that conflicts with the others, or that is already implied, is
  refused with a message instead of breaking the sketch.
- Properties of a sketch list its rules and dimensions; each has a delete
  button.
- Open chains of lines and arcs are kept (for sweep paths and revolve
  axes); only closed shapes become profiles.

### New model steps (Create menu and toolbar)

- **Shell**: hollows a body with a wall thickness; the selected faces are
  left open.
- **Draft**: tilts the selected faces by an angle; the last picked flat face
  stays fixed.
- **Sweep**: moves a closed profile sketch along an open path sketch.
- **Loft**: joins two or more profile sketches into one solid (smooth or
  ruled).
- **Combine**: joins, cuts or intersects one body with another; the tool
  body can be kept.
- **Linear and Circular Pattern**: repeats the whole body or one step
  (for example a hole) Count times with a spacing, or around an axis over a
  total angle.
- **Mirror**: mirrors the whole body or one step about XY, XZ, YZ, a
  construction plane or a selected flat face.
- All new steps support New Body / Join / Cut / Intersect where it makes
  sense, are editable in Properties, can be suppressed and take
  expressions.

### Construction geometry (Construct menu)

- **Construction Plane**: offset from XY / XZ / YZ and tilted about one of
  its axes, or offset from a selected flat face. A new sketch can be put on
  it; Mirror can use it.
- **Construction Axis**: X, Y, Z, or through a selected straight edge,
  circular edge, cylinder or cone face. Usable by Revolve and Circular
  Pattern.
- Revolve can also turn about a line of the sketch.

### Parameters and recompute

- **Parameter manager** (Edit > Parameters…, Ctrl+Shift+P): name,
  expression, value, comment and the steps that use each parameter. Add,
  rename (expressions that use it follow) and delete (refused while in
  use).
- **Partial recompute**: after an edit only the changed step and the steps
  after it that depend on it are rebuilt. The status bar shows how many
  steps were rebuilt and how many were reused.
- Face and edge names survive upstream edits, also through patterns,
  mirrors, shell and draft, so fillets and sketches on faces keep their
  references.

### Project format

- Format version 4 (lines, arcs, constraints and all new steps). Older
  builds refuse such files with "saved by a newer HybridCAD".

## 0.3.0-alpha — unreleased

Phase 3 alpha: one build with everything below. Built in internal steps
0.2.4 to 0.2.7, which were not handed out separately.

### Sketches and export

- Sketch shapes that touch or overlap now work: the sketch is split into
  regions, and regions that share an edge become one face. Nested shapes
  still make holes.
- File > Export STL… writes the selected bodies (or all bodies when nothing
  is selected) for 3D printing, with Low / Medium / High quality and binary
  or ASCII output. The last choice is remembered.
- File > Export STEP… writes exact B-Rep geometry (AP214, millimetres) for
  other CAD applications.
- Sketches and mesh references are never exported.

### Editing sketches in the viewport

- New Select tool in the sketch toolbar. Esc leaves a drawing tool for
  Select; Esc again with nothing selected finishes the sketch. An existing
  sketch opens in Select, an empty one in Rectangle.
- Hover highlights a shape, click selects it. Drag a shape to move it, drag
  a grip (rectangle corners, circle centre and rim, polygon corners) to
  reshape it. Moves follow the snap step; Ctrl is free. Each drag is one
  undo step.
- The selected rectangle shows its width and height, a circle its
  diameter. Click a dimension to type a value or an expression.
- Delete or Backspace removes the selected shape.
- Values driven by an expression are never overwritten by dragging; the
  status bar says to change them in Properties.
- Double-click a sketch in the model to edit it.

### Extrude directions and Revolve

- Extrude has a Direction: One Side, Symmetric (Distance to both sides) or
  Two Sides (a second distance for the other side). It can be changed
  later in Properties.
- Create > Revolve… (Shift+R) turns the sketch profiles about the sketch's
  horizontal or vertical axis, by any angle up to 360 degrees, as a new body
  or joined with / cut from a body. A profile that touches or crosses the
  axis is rejected with a clear message.
- Angles accept "deg" (e.g. "90 deg").
- Project format 3 (older versions refuse files that use these features).

### Measure and section

- Inspect > Measure (M) opens a Measure panel that follows the selection.
  One item: point position, edge length (radius and diameter for arcs),
  face area (radius for cylinders, normal for flat faces), body volume and
  area. Two items (Shift+click the second): minimum distance with its X/Y/Z
  parts, drawn as a dashed line with the value in the view, and the angle
  between two flat faces or two straight edges.
- Inspect > Section View (Ctrl+Shift+C) cuts the view with the XY, XZ or YZ
  plane at an offset; the cut faces are filled in orange. Only the view is
  cut, the model stays as it is.

### Reference pictures

- File > Insert Reference Picture… puts a PNG or JPEG on the XY, XZ or YZ
  plane to trace over. Its lower-left corner starts on the origin, 100 mm
  wide; the height follows the picture.
- Properties: plane, offset, centre, width, opacity slider, visible, Delete.
- Calibrate…: click two points on the picture whose real distance you know
  and type that distance; the picture is scaled about the first point.
- Pictures are saved inside the project, take part in undo, are never
  selectable as geometry and are never exported.

## 0.2.3-alpha — unreleased

Smoother interaction, after the owner's test of 0.2.2.

- The camera moves smoothly (about a third of a second) into a sketch, back
  to the previous view when the sketch is finished, and for the standard
  views (7, 8, 9, 0, view cube). Any mouse action ends the move at once.
- No more blinking while a value is previewed: the viewport is redrawn once
  per change, never half-built.
- Drag arrow for Extrude (sketch or face), Fillet and Chamfer: drag it in
  the view and the model updates live; the value is shown at the arrow tip
  and written into the dialog. Ctrl while dragging gives 0.01 mm steps.
  Typing a value still works.
- The feature dialog no longer blocks the viewport: you can orbit, pan and
  zoom while it is open. Other commands wait until it is closed.

## 0.2.2-alpha — unreleased

Fixes after the owner's test of 0.2.1.

- Sketch on a face: select a flat face (3, click) and press S. The sketch
  follows the face when earlier steps change (the face is stored by its
  persistent name). Edges and vertices are not used as sketch planes.
- The sketch being edited and the shape being drawn are always drawn on top
  of the model, so a sketch inside or on a body is never hidden.
- An amber cross marks the snapped point under the mouse.
- Snap step in the sketch toolbar: 0.5, 1, 2, 5 or 10 mm. The grid lines
  follow the snap step while sketching.
- Extrude a face: select a flat face of a body and press E. Join pulls the
  face out, Cut pushes it in, New Body makes a separate solid.
- Project format version 2 (sketches on faces, face extrudes). Older
  HybridCAD versions refuse these files with a clear message instead of
  opening them wrongly.

## 0.2.0-alpha — unreleased

Phase 2: projects, history and the first modelling tools.

- Project files (`.hcad`): New, Open, Open Recent, Save (Ctrl+S), Save As
  (Ctrl+Shift+S). Imported meshes are stored inside the project. Saving is
  atomic (temporary file, then rename).
- Asks to save unsaved changes before closing, opening or starting a new
  project; the title bar shows `*` while there are unsaved changes.
- Autosave every minute into the user data folder; after a crash the next
  start offers to recover the work.
- Undo / Redo (Ctrl+Z, Ctrl+Y or Ctrl+Shift+Z) for every change. Undo is not
  a modelling step and never appears in the timeline.
- Timeline at the bottom: one icon per step, details on hover, drag the
  amber marker to roll the model back, edit an old step and everything after
  it is recomputed, new steps are inserted at the marker, broken steps turn
  red and are never deleted automatically, Suppress, Delete, Delete Steps
  After Marker.
- Sketch (S) on the XY, XZ or YZ plane with an optional offset: rectangle
  (R), circle (C) and polygon (L), 1 mm snapping (Ctrl = free). Profiles
  inside other profiles become holes. Every dimension is an editable
  expression.
- Extrude (E): new body, join, cut or intersect, with live preview.
- Fillet (F) and Chamfer (Ctrl+B) on the selected edges, with live preview.
- Edge references survive upstream edits (e.g. changing the sketch width
  keeps the chamfer on the same edge).
- New SVG icon set across the app.
- Windows crash reports (minidumps) in the user data folder; the next start
  says so.
- Fix: top/bottom view could appear rotated after orbiting; standard views
  now keep Y (top) or Z (side views) pointing up.

- Fix: installing showed "HybridCAD: Unknown option 'veloapp-install'".
  The installer's hook arguments were hidden from Velopack and reached the
  app's own option parser. The CI install test now runs the hooks directly.
- View cube and axis indicator stay square-on in perspective (OCCT 7.8+).
- Shortcuts: 1 vertices, 2 edges, 3 faces, 4 objects; 7 front, 8 top,
  9 right, Ctrl+7/8/9 the opposite sides, 0 isometric.
- CAD-style navigation only (MMB pan, Shift+MMB orbit); the Blender-style
  preset is removed from Preferences and the welcome screen.
- Orbit is a turntable around the model centre (Z stays up) and behaves the
  same in orthographic and perspective views.
- Imported meshes are opaque; View > See-Through Meshes (Shift+T) toggles it.

## 0.1.1-alpha — 2026-11-27

Same code as 0.1.0-alpha. Built by CI only to prove that an installed
0.1.0-alpha updates itself in place (delta package) without losing user data.

## 0.1.0-alpha — 2026-11-27

Phase 1: UI foundation, installer and in-app updates.

- Command registry: menus, toolbar, tooltips, shortcut sheet and the command
  palette (F3 / Ctrl+K, fuzzy search, recently used first) are generated from
  one list of commands. No menu item without an implemented command.
- Original vector icon set (24 px grid, normal / hover / checked / disabled).
- Viewport: orientation cube, grid, axes and perspective toggles, seven
  standard views, Blender-style and CAD-style navigation presets.
- First-launch welcome (navigation style, units, first steps), Preferences
  dialog, example project and empty project.
- Log file with rotation; program files and user data kept in separate places.
- Velopack installer (per-user, no admin) and in-app updates: check, delta
  download with progress, restart to install, status bar indicator.
- Executable renamed to `HybridCAD.exe`.
- Tests: 52 automated tests plus UI smoke test; Windows CI installs
  0.1.0-alpha, updates it to 0.1.1-alpha from inside the app and uninstalls.

## 0.0.1-phase0 — 2026-11-27

Phase 0 technical proof of concept (not a product release).

- Layered C++20/CMake skeleton: core, mesh, kernel (OCCT), document, app (Qt).
- Named parameters with unit-aware expressions and cycle detection.
- Parametric history: Box, Chamfer, Fillet, NURBS Surface, Move Control Point;
  recompute, suppression, rollback, error propagation.
- Persistent topological naming (generator-role face names, history
  propagation, face-set edge/vertex references).
- NURBS: rational B-spline surfaces from editable definitions, control cage.
- STL (ASCII/binary) and OBJ import as reference meshes with analysis report.
- Qt Widgets UI with OCCT viewport, Object/Vertex/Edge/Face selection,
  context-sensitive properties, history and project browser, dark theme.
- 32 unit/geometry tests, scripted UI smoke test, Linux and Windows CI.
- Phase 0 documentation set in `docs/`.
