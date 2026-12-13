---
name: reading-drawings
description: How to read a mechanical engineering drawing exactly (views, projection, dimensions, symbols, tolerances) before writing analysis.json in DrawCAD.
---

# Reading engineering drawings

Goal: every number that defines the part ends up in the dimension table, with the right
meaning. A wrong reading here produces a wrong part that still "passes" verification, so read
slowly and cross-check.

## 1. Orientation

- Page images are large (PDF pages are rasterised at 300 dpi). When you Read a whole page
  it is scaled down, and small text becomes guesswork. Read the page once for the layout,
  then use `zoom_drawing` on each view and on every number, tolerance or symbol you are not
  completely sure about. Never record a value you could not read clearly: zoom in, and if
  it is still unreadable, make it a `missing` dimension with an issue.

- Title block (usually bottom right): part name, drawing number, revision, material, scale,
  general tolerance (e.g. "ISO 2768-mK"), units, projection symbol.
- Projection symbol: truncated cone. First angle (ISO E, Europe): the cone's circle view is to
  the RIGHT of the side view; top view is drawn BELOW the front view, left view on the right.
  Third angle (ISO A, US): top view ABOVE the front view, right view on the right. If there is
  no symbol, infer from the view arrangement and record `projection` with that reasoning in a
  `drawing.scale.note` or as an `ambiguous` warning issue.
- Map drawing axes to model axes: front view shows X (width, to the right) and Z (height, up);
  top view shows X and Y (front side at the bottom); right view shows Y (to the right) and Z.
  Record which view is which in `views` with its type and pixel `region`.
- `region` is the TIGHT pixel box around the part's outline in that view, without dimension
  lines, arrows, text or centre lines sticking out. DrawCAD scales the model's projected
  outline into exactly this box to overlay it on the drawing (`draw_views`), so a loose box
  makes the overlay look wrong. Measure it on the page image you read (pixels of that image,
  origin top left).
- Section views (A-A) and detail views (Z, scale 5:1) carry their own scale. Hatching marks
  cut material. Hidden lines (dashed) show internal features: holes, pockets.

## 2. Dimensions

- Read every dimension in every view. The same dimension is normally shown once; if it
  appears twice with different values, that is a `conflict` issue.
- Symbols: ⌀ diameter, R radius, SR spherical radius, □ square, M thread, ⌴ counterbore,
  ⌵ countersink, ↧ depth, "x45°" chamfer, "2x" / "4x" count, "TYP." typical (applies to all
  identical features), "EQS" equally spaced, "THRU" / "DURCHGANG" through, "( )" reference
  dimension (not toleranced; still a valid value).
- Hole callouts are often one line: "4x ⌀6.6 THRU ⌴11 ↧6.4" means four through holes 6.6 with
  counterbore 11 deep 6.4. Make one feature with count 4 and one dimension per number.
- Thread callouts: "M8x1.25 - 6H ↧12" = internal thread M8 pitch 1.25, tolerance class 6H,
  thread depth 12. A drill depth may be given separately (↧15 for the core hole).
- Chain and baseline dimensioning: positions may only be defined as a chain. Do not add the
  chain up yourself as a new drawing dimension; add the derived value with `source: derived`
  and the reasoning ("15 + 90 = 105").
- Angular dimensions: kind `angle`, value in degrees.
- Inch drawings: convert to mm with 25.4 exactly and set `units.source: inch`.

## 3. Tolerances

- Explicit: "±0.1" -> symmetric plus 0.1; "+0.1/0" -> limits upper 0.1 lower 0;
  "⌀10 H7" -> fit, resolve with `lookup_standard` table `fit`.
- No explicit tolerance -> `type: general` (the title block's general tolerance applies).
- Geometric tolerances (frames with ⏥ ⌖ ⊥ ∥ ⌭ ...) and surface finish (Ra) are not modelled;
  mention them in the part description so they reach the report.

## 4. Check the scale

Pick a long, clearly dimensioned length, measure it in pixels in the image, and compare with
another dimension in the same view. If the ratio differs by more than about 2 %, the drawing
is not to scale or you misread a number: say so in `drawing.scale.note`. Never take a
dimension from pixels when the drawing gives it; pixels are only for checking and for
estimates later.

## 5. What is missing

The model needs every size and every position. Go feature by feature and ask: can I place and
size this exactly from the given dimensions (directly or by exact derivation, including
symmetry that the drawing clearly shows)? If not, it is a blocking `missing` issue. Typical
gaps: depth of blind holes and pockets, position of a feature in the third direction,
fillet radii shown but not dimensioned, slot end shape.

## Common mistakes

- Reading R as ⌀ (or the reverse): halves or doubles the size.
- Mirroring: in first-angle projection the left view is drawn on the RIGHT.
- Taking a dimension from a detail view at the wrong scale (the number is still true size;
  only the picture is scaled).
- Missing "2x" in front of a callout.
- Treating hidden-line features as through when a depth is given.
