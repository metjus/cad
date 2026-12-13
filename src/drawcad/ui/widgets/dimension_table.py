"""Dimension table: drawing value, model value, deviation, source and status."""

from __future__ import annotations

from PySide6.QtCore import Qt
from PySide6.QtGui import QColor
from PySide6.QtWidgets import QAbstractItemView, QHeaderView, QTableWidget, QTableWidgetItem

from drawcad.core.analysis_schema import Analysis, Dimension
from drawcad.ui import strings_en as S

ESTIMATED_BG = QColor("#fde7cf")
FAIL_BG = QColor("#f8d4d2")


def tolerance_text(dim: Dimension, general: str | None) -> str:
    t = dim.tolerance
    if t.type == "symmetric":
        return f"±{t.plus:g}"
    if t.type == "limits":
        return f"{t.upper:+g} / {t.lower:+g}"
    if t.type == "fit":
        return f"{t.fit} ({t.upper:+g} / {t.lower:+g})" if t.upper is not None else t.fit or ""
    return general or "general"


class DimensionTable(QTableWidget):
    def __init__(self, parent=None):
        super().__init__(0, len(S.TABLE_HEADERS), parent)
        self.setHorizontalHeaderLabels(S.TABLE_HEADERS)
        self.verticalHeader().hide()
        self.setEditTriggers(QAbstractItemView.EditTrigger.NoEditTriggers)
        self.setSelectionBehavior(QAbstractItemView.SelectionBehavior.SelectRows)
        self.setAlternatingRowColors(True)
        header = self.horizontalHeader()
        header.setSectionResizeMode(QHeaderView.ResizeMode.ResizeToContents)
        header.setSectionResizeMode(1, QHeaderView.ResizeMode.Stretch)

    def show_analysis(self, analysis: Analysis, verify_rows: list[dict] | None = None) -> None:
        rows_by_dim: dict[str, dict] = {}
        for row in verify_rows or []:
            # a dimension can have several checks; show the worst one
            current = rows_by_dim.get(row["dim"])
            if current is None or row["status"] != "ok":
                rows_by_dim[row["dim"]] = row
        general = analysis.drawing.general_tolerance
        self.setRowCount(len(analysis.dimensions))
        for r, dim in enumerate(analysis.dimensions):
            check = rows_by_dim.get(dim.id, {})
            measured = check.get("measured")
            deviation = check.get("deviation")
            unit = "°" if dim.kind == "angle" else ""
            values = [
                dim.id,
                dim.name,
                "" if dim.value is None else f"{dim.value:g}{unit}",
                tolerance_text(dim, general),
                "" if measured is None else f"{measured:.3f}",
                "" if deviation is None else f"{deviation:+.4f}",
                S.SOURCE_TEXT.get(dim.source, dim.source),
                S.STATUS_TEXT.get(check.get("status"), check.get("status", "")),
            ]
            tip = dim.reasoning or ""
            if check.get("message"):
                tip = (tip + "\n" + check["message"]).strip()
            for c, text in enumerate(values):
                item = QTableWidgetItem(text)
                if c in (2, 4, 5):
                    item.setTextAlignment(
                        Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter
                    )
                if tip:
                    item.setToolTip(tip)
                if check.get("status") in ("fail", "error", "no_check"):
                    item.setBackground(FAIL_BG)
                elif dim.source == "estimated":
                    item.setBackground(ESTIMATED_BG)
                self.setItem(r, c, item)
