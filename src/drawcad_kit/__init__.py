"""Helpers imported by a generated model.py.

model.py stays runnable outside DrawCAD with only build123d and this package
installed. Nothing here measures anything: `check` only declares where the
DrawCAD verifier should measure, and `feature` only records which faces a
modelling step created.
"""

from drawcad_kit import check
from drawcad_kit.features import feature, recorded_features, reset_features

__all__ = ["check", "feature", "recorded_features", "reset_features"]
