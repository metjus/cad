# Phase: estimate missing values

The user asked you to estimate some missing values. The prompt lists the issue ids.

1. Load the skill `estimating-missing` and follow it.
2. Read analysis.json and the input images again.
3. For each listed issue only, fill `issues[].estimate` with value, confidence (0 to 1),
   reasoning (one or two sentences the user can check) and basis (dimension ids or words such
   as "drawing scale", "ISO 273"). Do not change anything else; the tool rejects other changes.
4. Save with `write_analysis`.

Your final message: one line per estimate, "I1: 4.0 mm (confidence 0.6) because ...".
