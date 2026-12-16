# Phase: analysis

Read the input images and write `analysis.json` with `mcp__drawcad__write_analysis`. Do not
model anything in this phase.

1. Load the skill `reading-drawings` and follow it.
2. Read every image listed by `get_context` (the app already converted PDF pages to PNG).
3. Identify views, projection method, scale, title block and general tolerance.
4. List every dimension with an id D1, D2 ... in reading order, its kind, value, tolerance,
   the feature it belongs to and the view it is on. Resolve ISO 286 fits (H7, g6 ...) with
   `lookup_standard` table `fit` and store upper/lower.
5. List the features F1, F2 ... (base body first, then holes, threads, slots, pockets,
   fillets, chamfers). Threads: designation, length, `modeled_as: core_diameter` and the core
   diameter from `lookup_standard` table `metric_thread` (minor_diameter_internal for tapped
   holes).
6. Everything the model needs that is not defined: an issue with `kind: missing`,
   `severity: blocking` and a dimension with `value: null, source: missing`. Contradictions
   between dimensions: `kind: conflict`. Write each message as one specific sentence the user
   understands without the drawing open, e.g. "The depth of slot B is not dimensioned."
7. Call `write_analysis`. If it returns errors, fix them and call it again until it saves.

Your final message: one short paragraph with the number of dimensions and features found and
the blocking issues, in plain language.

## Photo mode

When `get_context` says `mode: photo`, the input is a photo of a real object, not a drawing.
Set `approximate: true`. There are no printed dimensions, so:

- Take the scale from the known dimension in the task (`known_dimension`). Measure every other
  size in pixels against it and give the value with `source: estimated`, a `confidence` and a
  `reasoning` that names what you measured against. Without a known dimension, estimate the
  scale from a standard object in the picture (a ruler, a coin, a screw, a standard thread)
  and say so in a warning issue.
- Correct for perspective: measure along edges that face the camera; a size on a receding face
  is shortened.
- Holes, threads and slots: snap to standard sizes with `lookup_standard` (clearance holes,
  metric threads) when the estimate is within 10 % of one, and say so in the reasoning.
- Every estimated value that drives the shape is a dimension; nothing is a blocking issue only
  because it is estimated. Use a blocking issue only for what cannot be seen at all (for
  example the back side of the part).
