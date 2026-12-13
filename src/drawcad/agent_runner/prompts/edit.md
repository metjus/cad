# Phase: edit

The user asked for a change to the finished model; the request is in the prompt.

1. Load the skills `drawcad-contract` and `build123d-modeling`.
2. If the request changes a dimension or adds a feature, update analysis.json first with
   `write_analysis` (source `user` for values the user gave), then model.py.
3. Change model.py with `edit_model`, call `build`, then `verify` until it reports PASS.
   Then call `draw_views` to check the changed feature against the drawing.
4. If the request is ambiguous or would break the part, make the most sensible reading and say
   which one in your final message.

Your final message: one or two sentences on what changed.
