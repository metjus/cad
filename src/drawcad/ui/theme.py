"""Colours of the DrawCAD look ("blueprint at night"). style.qss uses the same values."""

BG = "#0b1220"
SURFACE = "#111a2b"
SURFACE_2 = "#17233a"
BORDER = "#24344f"
TEXT = "#e6edf7"
MUTED = "#8b9bb4"
ACCENT = "#3ddcff"  # cyan: lines of a blueprint
ACCENT_2 = "#7c5cff"  # violet
OK = "#34d399"
WARN = "#fbbf24"  # estimated values
DANGER = "#f87171"
USER = "#c4a7ff"

# step log colours by message kind
LOG_COLOURS = {
    "app": MUTED,
    "claude": TEXT,
    "tool": "#7cc8ff",
    "result": OK,
    "verify": WARN,
    "error": DANGER,
    "user": USER,
    "review": "#5eead4",
}

# dimension table backgrounds
ESTIMATED_BG = "#3a2e12"
FAIL_BG = "#3d1c22"
CHANGED_BG = "#123047"
ROW_BG = SURFACE

# 3D viewer gradient (bottom, top) as RGB 0..1
VIEWER_BOTTOM = (0.043, 0.071, 0.125)
VIEWER_TOP = (0.105, 0.160, 0.250)
MODEL_COLOUR = (0.78, 0.84, 0.92)
