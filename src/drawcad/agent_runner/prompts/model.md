# Phase: model

Build `model.py` from the confirmed analysis.json, feature by feature, and finish only when
`mcp__drawcad__verify` reports PASS.

1. Load the skills `drawcad-contract` and `build123d-modeling` and follow them.
2. Read analysis.json and look at the input images again for shape details that the dimension
   table does not capture (which side a feature is on, symmetry, through or blind).
3. Write the first version with `write_model`: the parameter block with every dimension, the
   base body (feature F1) and CHECKS for its dimensions. Call `build`.
4. Add one feature at a time with `edit_model`, add its CHECKS, call `build`. Fix any error
   before moving on. Keep fillets and chamfers for last.
5. When all features are in, call `verify`. For every failing row, find the cause (wrong
   position, wrong reference, wrong CHECK point) and fix it. Use `measure` to investigate.
   Never change a parameter away from the analysis value to make a check pass.
6. Call `verify` again until it reports PASS.

Your final message: two or three sentences: what was modelled, anything simplified (threads
are modelled at core diameter), and any dimension marked unverifiable and why.

After verify reports PASS, call `draw_views` once and compare each overlay with the drawing.
If a line of the drawing has no model line on it (a missing chamfer, a hole on the wrong
side, a step at another height), fix it, add a CHECK where possible and verify again. Use
`render_views` when you want to see the whole shape.

Before you finish, make sure that:

- the model is one solid (every feature overlaps the body, no feature only touches it),
- cuts extend slightly beyond the faces they open (no coincident faces in booleans),
- `build` shows no warnings about tiny edges or slivers; if it does, a feature misses by a
  hair: align it exactly with the parameters instead of rounded numbers,
- every dimension of analysis.json has exactly one entry in CHECKS.
