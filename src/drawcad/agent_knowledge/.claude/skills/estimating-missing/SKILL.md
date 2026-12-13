---
name: estimating-missing
description: How to estimate a missing or unreadable dimension on a drawing or photo for DrawCAD, with an honest confidence and reasoning the user can check.
---

# Estimating missing values

An estimate is a proposal the user confirms. Make it as good as possible and as honest as
possible.

## Sources, from strongest to weakest

1. **Exact derivation** that the analysis did not do: chain of dimensions, symmetry the drawing
   clearly shows, "TYP." on another instance. Confidence 0.9 to 1.0. (If it is exact, say so;
   the user may then accept it as derived.)
2. **Standards**: a hole for an M4 screw is ISO 273 4.5 medium; a tapped M6 core is the
   metric_thread minor diameter; a counterbore for M6 ISO 4762 is 11 diameter. Always use
   `lookup_standard`. Confidence 0.8 to 0.9 when the drawing makes the purpose clear.
3. **Drawing scale in pixels**: measure the feature in pixels, convert with the scale derived
   from two known dimensions in the same view (not from the title block alone). Round to a
   sensible manufacturing value (0.5 mm for most features, 0.1 mm for small ones). Confidence
   0.5 to 0.8 depending on how clean the lines are and how large the feature is in pixels.
4. **Proportions and common practice**: depth of a pocket similar to an identical pocket
   elsewhere, fillet radius equal to the other fillets, wall thickness for FDM a multiple of
   0.4 mm. Confidence 0.3 to 0.6.

## Reasoning

One or two sentences naming the source and the numbers, so the user can check it in
seconds: "Measured 112 px against D1 = 120 mm (1416 px) in the front view: 9.5 mm, rounded to
9.5." List the dimension ids or standards in `basis`.

Never present a guess as a measurement. If you cannot do better than a rough proportion, give
a low confidence and say why.
