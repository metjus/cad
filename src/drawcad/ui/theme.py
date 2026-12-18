"""Colours, light and dark, and the style sheet built from style.qss.

style.qss is written for the dark look ("blueprint at night"); the light look is the
same sheet with every colour mapped through LIGHT_MAP. Font sizes are scaled for the
font size setting. set_theme() switches the colours the widgets read from here.
"""

from __future__ import annotations

import re
from pathlib import Path

UI_DIR = Path(__file__).resolve().parent
ASSETS = UI_DIR / "assets"
THEMES = ("dark", "light")
FONT_SCALES = {"Small": 0.9, "Normal": 1.0, "Large": 1.15, "Extra large": 1.3}

DARK = {
    "BG": "#0b1220",
    "SURFACE": "#111a2b",
    "SURFACE_2": "#17233a",
    "BORDER": "#24344f",
    "TEXT": "#e6edf7",
    "MUTED": "#8b9bb4",
    "ACCENT": "#3ddcff",
    "ACCENT_2": "#7c5cff",
    "OK": "#34d399",
    "WARN": "#fbbf24",
    "DANGER": "#f87171",
    "USER": "#c4a7ff",
    "TOOL": "#7cc8ff",
    "REVIEW": "#5eead4",
    "ESTIMATED_BG": "#3a2e12",
    "FAIL_BG": "#3d1c22",
    "CHANGED_BG": "#123047",
    "ROW_BG": "#111a2b",
    "GRID": (61, 220, 255),
    "PAPER_TOP": "#0d1628",
    "VIEWER_BOTTOM": (0.043, 0.071, 0.125),
    "VIEWER_TOP": (0.13, 0.19, 0.29),
}
LIGHT = {
    **DARK,
    "BG": "#eef2f8",
    "SURFACE": "#ffffff",
    "SURFACE_2": "#f2f5fa",
    "BORDER": "#d5dce8",
    "TEXT": "#142033",
    "MUTED": "#5d6b82",
    "ACCENT": "#0891b2",
    "ACCENT_2": "#6d4aff",
    "OK": "#059669",
    "WARN": "#b45309",
    "DANGER": "#dc2626",
    "USER": "#7c3aed",
    "TOOL": "#1d6fb8",
    "REVIEW": "#0f766e",
    "ESTIMATED_BG": "#fdecc8",
    "FAIL_BG": "#fbd5d5",
    "CHANGED_BG": "#d6ecfa",
    "ROW_BG": "#ffffff",
    "GRID": (8, 145, 178),
    "PAPER_TOP": "#f7faff",
    "VIEWER_BOTTOM": (0.86, 0.89, 0.93),
    "VIEWER_TOP": (0.98, 0.99, 1.0),
}

# dark colour in style.qss -> light colour
LIGHT_MAP = {
    "#0b1220": "#eef2f8",
    "#111a2b": "#ffffff",
    "#17233a": "#f2f5fa",
    "#24344f": "#d5dce8",
    "#e6edf7": "#142033",
    "#8b9bb4": "#5d6b82",
    "#0e1626": "#f7f9fc",
    "#1d2c47": "#e7eef8",
    "#13203a": "#dde6f3",
    "#2b3d5c": "#c9d3e2",
    "#56647c": "#9aa6b8",
    "#121b2c": "#eef1f6",
    "#1f2b42": "#dde3ec",
    "#3ddcff": "#0891b2",
    "#6ae6ff": "#22b8d8",
    "#9a83ff": "#8b6cff",
    "#2f6f8a": "#67b7cf",
    "#3b4d6b": "#9aa9bf",
    "#142036": "#f6f8fc",
    "#1d2a42": "#e3e8f0",
    "#1d3a55": "#cfeaf3",
    "#c7d2e3": "#33435c",
    "#102a3a": "#e0f4fa",
    "#6b5418": "#e2c49b",
    "#6b2a31": "#f1b5b5",
    "#1f5c48": "#9bd8c0",
    "#f87171": "#dc2626",
    "#34d399": "#059669",
    "#fbbf24": "#b45309",
    "#06101c": "#ffffff",
}

current = "dark"


def _apply(values: dict) -> None:
    globals().update(values)
    globals()["LOG_COLOURS"] = {
        "app": values["MUTED"],
        "claude": values["TEXT"],
        "tool": values["TOOL"],
        "result": values["OK"],
        "verify": values["WARN"],
        "error": values["DANGER"],
        "user": values["USER"],
        "review": values["REVIEW"],
    }


def set_theme(name: str) -> None:
    global current
    current = name if name in THEMES else "dark"
    _apply(LIGHT if current == "light" else DARK)


def stylesheet(name: str = "dark", font_scale: float = 1.0) -> str:
    text = (UI_DIR / "style.qss").read_text(encoding="utf-8")
    arrow = "arrow-down-light.svg" if name == "light" else "arrow-down.svg"
    text = text.replace("ARROW_DOWN", (ASSETS / arrow).as_posix())
    if name == "light":
        text = re.sub(
            r"#[0-9a-fA-F]{6}\b", lambda m: LIGHT_MAP.get(m.group(0).lower(), m.group(0)), text
        )
    if abs(font_scale - 1.0) > 1e-6:
        text = re.sub(
            r"(\d+(?:\.\d+)?)pt", lambda m: f"{float(m.group(1)) * font_scale:.1f}pt", text
        )
    return text


_apply(DARK)
