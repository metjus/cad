# Phase 2 report: projects, history timeline, first modelling tools

Version: **0.2.0-alpha** (CI also builds 0.2.1-alpha to test the in-app update).
Date: 2026-11-29. Branch: `claude/project-thread-9yonsn`.

Phase 2 makes HybridCAD usable for a first real part: draw a sketch, extrude
it, cut a pocket, round or bevel edges, save the project, go back in the
timeline and change an early dimension. It is still an alpha. The limits are
listed in section 5.

## 1. What was implemented

### Fixes from owner testing (0.1.x)
- View cube and axis indicator stay square-on in perspective (OCCT 7.8+).
- Shortcuts: 1 vertices, 2 edges, 3 faces, 4 objects; 7 front, 8 top,
  9 right, Ctrl+7/8/9 the opposite sides, 0 isometric.
- CAD-style navigation only (MMB pan, Shift+MMB orbit, wheel zoom).
- Turntable orbit around the model centre, the same in orthographic and
  perspective views.
- Imported meshes are opaque; View > See-Through Meshes (Shift+T).
- Found while testing: the top view could come out rotated after orbiting.
  Standard views now pin the up direction (Y up for top/bottom, Z up for
  the side views).

### Project files (`.hcad`)
- `src/document/Serialization.*`: UTF-8 JSON with a format name and format
  version. Parameters and every feature parameter are stored as
  expressions, so a reopened project recomputes exactly like the saved one.
  Imported meshes are embedded (base64), so a project does not depend on the
  original STL/OBJ file.
- Save is atomic: the file is written next to the target and renamed.
- Files from a newer HybridCAD, other JSON files and damaged files are
  rejected with a clear message; the open project is not touched.
- File menu: New, Open (Ctrl+O), Open Recent (8 entries), Save (Ctrl+S),
  Save As (Ctrl+Shift+S). Quit, New, Open and closing the window ask about
  unsaved changes (Save / Discard / Cancel). The title shows `*` while there
  are unsaved changes; undoing back to the saved state clears it.
- `HybridCAD.exe project.hcad` opens a project from the command line.

### Autosave and crash recovery
- Every minute, if there are unsaved changes, the project is written to the
  user data folder (`recovery/`), never into the install folder.
- Each running session holds a lock file. On start, a backup whose lock is
  stale (the session crashed or was killed) is offered for recovery. A backup
  of a session that is still running is never taken over.
- Windows crash handler: an unhandled crash writes a minidump to
  `crashes/` in the user data folder. The next start says so and offers to
  open the folder.

### Undo / redo
- Ctrl+Z, Ctrl+Y (or Ctrl+Shift+Z), Edit menu and toolbar. Every change is
  undoable: parameters, feature properties, new steps, sketch shapes,
  suppress, marker moves, deletes, mesh imports.
- Whole-document snapshots without mesh data (meshes are shared, immutable),
  200 levels. Undo is not a modelling step and never appears in the timeline.

### Timeline (bottom dock)
- One icon per step in history order (sketch, extrude, cut, intersect,
  fillet, chamfer, ...). Hovering a step shows its name, what it does,
  whether it is suppressed or after the marker, and its error.
- The amber marker sits after the last computed step. Drag it back to see
  the model as it was; steps after it are dimmed and not computed.
- New steps are inserted at the marker. If the new step modifies a body that
  later steps use, those steps now build on it (no side branches).
- Editing an old step (any expression, or a sketch) recomputes everything
  after it.
- Broken steps turn red and are never deleted automatically. The last valid
  body stays visible while later steps are broken.
- Right-click: Edit / Edit Sketch, Suppress, Move Marker Here, Move Marker
  to End, Delete, Delete Steps After Marker (asks first, undoable).

### Sketch and extrude
- Create > New Sketch (S): XY (top), XZ (front) or YZ (right) plane with an
  optional offset (an expression). The view turns to face the plane and the
  grid moves onto it.
- Tools: Rectangle (R), Circle (C), Polygon (L, closed by clicking the first
  corner or Enter). Points snap to 1 mm; hold Ctrl for free placement. Esc
  drops the shape being drawn, a second Esc (or Enter, or Ctrl+Enter)
  finishes the sketch. Dashed amber preview while drawing.
- Every dimension of every shape is a normal parameter ("R1 width",
  "C1 diameter", ...) in the properties panel, so it takes expressions and
  named parameters. Shapes can be deleted there.
- Shapes inside other shapes become holes. Crossing or touching shapes and
  self-crossing polygons are reported as errors.
- Create > Extrude (E): picks the selected or most recent unused sketch.
  New Body, Join, Cut or Intersect with a chosen body; negative distance
  goes to the other side. Live preview while typing; Cancel removes it.

### Fillet and chamfer
- Select edges (2, then click; Shift+click adds), then Fillet (F) or Chamfer
  (Ctrl+B). Live preview; the size takes expressions.
- Edges are stored by persistent names, e.g. `Edge(Extrude1.End.R1|Extrude1.R1.1)`
  ("the edge between the top of Extrude1 and the side made by side 1 of
  rectangle R1"). Changing the sketch width keeps the fillet on the same
  edge (tested).

### Icons
- 84 original SVG icons (`resources/icons`, generated by
  `tools/icons/make_icons.py`, 24 px grid, `currentColor` strokes) replace the
  icons drawn in code. Each icon gets normal, hover, checked and disabled
  states at 1x and 2x. QtSvg (LGPL, same terms as the rest of Qt) renders them.

## 2. What works (verified)

| Check | How |
|---|---|
| Sketch, extrude, pocket cut, fillet on a picked edge, timeline with 5 steps | UI smoke test, real OpenGL viewport, real clicks converted to plane points |
| Rectangle drawn with two viewport clicks snaps to 60 x 40 mm | smoke test |
| Top view of a sketch is not twisted (Y up) | smoke test |
| Marker rolls the model back; moving it to the end recomputes all | smoke test, UI test |
| Changing the first extrude keeps the later fillet valid | smoke test, document test |
| Save, reopen, all steps recompute; reopened project has no undo history | smoke test, UI test |
| Deleting a used step turns later steps red, the last valid body stays visible; Undo restores it | smoke test, UI test, document test |
| Unsaved-changes state follows edits, saves and undo | UI test |
| Recovery of a crashed session's autosave; running session's backup untouched | UI test |
| Editing an old sketch (adding a hole) updates the later extrude; marker returns to the end | UI test |
| Inserted fillet in the middle of the history feeds the later cut | document test |
| Holes, clockwise polygons, invalid profiles, XZ/YZ frames, negative extrude, booleans keep names | kernel tests |
| Mesh data survives save/load bit for bit | document test |
| Newer/foreign/damaged files rejected | document test |

## 3. Tests

- `hcad_tests` (kernel + document): 54 tests, all pass (new: 8 sketch,
  8 project file / undo / history).
- `hcad_ui_tests` (Qt, no OpenGL): 20 tests, all pass (new: 6 for sketching
  from the UI, undo/unsaved state, save/open/recent, timeline marker and
  deletes, editing an old sketch, crash recovery).
- UI smoke test with OpenGL: 68 checks, all pass on Linux (Xvfb). It also
  runs on Windows in CI with Mesa software OpenGL.
- Every menu and toolbar entry is still a registered command with a
  description; shortcuts are unique (tested). 50 commands.

## 4. Screenshots

- Sketch mode, top view, rectangle drawn, circle in progress:
  `docs/images/p2_11_sketch_mode.png`
- Plate with a through hole, a pocket and a fillet; timeline at the bottom:
  `docs/images/p2_12_model_and_timeline.png`
- Marker dragged back to step 2: `docs/images/p2_13_rolled_back.png`
- Sketch of the pocket deleted: cut and fillet are red, the plate stays
  visible: `docs/images/p2_14_broken_step.png`

## 5. Limits and deviations

- Sketches have no constraints yet and only closed shapes (rectangle,
  circle, polygon). No arcs, no open lines, no trimming. Dimensions are edited
  in the properties panel, not on the canvas.
- Sketches go on the three standard planes (with an offset) or on a flat
  face of a body (0.2.2). Not on an edge, a vertex or a curved face.
- Extrude goes one way by a distance. No symmetric / two-sided extrude, no
  "up to face", no taper.
- Fillet is constant radius, chamfer is equal distance. All edges of one
  fillet/chamfer must belong to the same body.
- The timeline marker cannot be placed before the first step.
- While a sketch from the middle of the history is being edited, the model is
  shown as it was at that sketch. Undo records made during that time include
  that temporary marker position.
- Crash minidumps are written on Windows only and stay on the computer
  (nothing is uploaded).
- Installer licence files: only the nlohmann/json licence is installed so
  far. The Qt and OCCT licence texts must be added to the installer before a
  public release (tracked; no change to linking, both stay dynamic).

## 6. Known issues

- None open from the automated tests. Windows CI results for this version
  are linked in the pull request.

## 7. How to build, install, update

Unchanged from Phase 1 (`docs/UPDATES.md`). Linux build additionally needs
`qt6-svg-dev`. The Windows installer is built by CI; the artifact
`HybridCAD-0.2.1-alpha-windows-x64-installer` contains it.

## 8. Next steps (Phase 3 proposal, needs approval)

1. Export for 3D printing and other tools: STL (with tessellation quality
   setting) and STEP. There is no export yet, so a modelled part cannot go
   to a slicer today.
2. Sketch on a model face, sketch constraints (horizontal, vertical,
   coincident, equal, dimension) and arcs/lines.
3. Extrude options: symmetric, two-sided, up to face; revolve.
4. Reference image on a plane with scale calibration from one known
   dimension and adjustable opacity (owner request, backlog).
5. Measure tool and section view.
