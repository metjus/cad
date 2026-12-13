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
