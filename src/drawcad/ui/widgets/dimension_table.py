"""Dimension table: drawing value, model value, deviation, source and status."""

from __future__ import annotations

from PySide6.QtCore import Qt, Signal
from PySide6.QtGui import QColor, QFont
from PySide6.QtWidgets import QAbstractItemView, QHeaderView, QTableWidget, QTableWidgetItem

from drawcad.core.analysis_schema import Analysis, Dimension
from drawcad.ui import strings_en as S
from drawcad.ui import theme

VALUE_COLUMN = 2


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
    """Shows the dimensions; values of dimensions that drive a parameter can be edited.

    changes_changed(dict) is emitted whenever the set of edited values changes;
    the values are only applied when the screen calls pending_changes().
    """

    changes_changed = Signal(dict)

    def __init__(self, parent=None):
        super().__init__(0, len(S.TABLE_HEADERS), parent)
        self.setHorizontalHeaderLabels(S.TABLE_HEADERS)
        self.verticalHeader().hide()
        self.setEditTriggers(
            QAbstractItemView.EditTrigger.DoubleClicked
            | QAbstractItemView.EditTrigger.EditKeyPressed
        )
        self._editable: set[str] = set()
        self._units = "mm"  # display units of lengths; values are always stored in mm
        self._decimals = 3
        self._kinds: dict[str, str] = {}
        self._original: dict[str, float | None] = {}
        self._filling = False
        self.itemChanged.connect(self._on_item_changed)
        self.setSelectionBehavior(QAbstractItemView.SelectionBehavior.SelectRows)
        self.setAlternatingRowColors(True)
        header = self.horizontalHeader()
        header.setSectionResizeMode(QHeaderView.ResizeMode.ResizeToContents)
        header.setSectionResizeMode(1, QHeaderView.ResizeMode.Stretch)

    def set_units(self, units: str, decimals: int) -> None:
        self._units = units if units in ("mm", "in") else "mm"
        self._decimals = max(0, min(6, int(decimals)))
        labels = list(S.TABLE_HEADERS)
        for c in (VALUE_COLUMN, 4, 5):
            labels[c] = f"{labels[c]} ({self._units})"
        self.setHorizontalHeaderLabels(labels)

    def _factor(self, dim: str) -> float:
        """mm -> display units for lengths; angles stay in degrees."""
        if self._units == "in" and self._kinds.get(dim) != "angle":
            return 1 / 25.4
        return 1.0

    def set_editable(self, dims: set[str]) -> None:
        self._editable = set(dims)

    def _row_dim(self, row: int) -> str:
        item = self.item(row, 0)
        return item.text() if item else ""

    def pending_changes(self) -> dict[str, float | str]:
        """Edited values by dimension id; a str value means the text is not a number."""
        changes: dict[str, float | str] = {}
        for r in range(self.rowCount()):
            dim, item = self._row_dim(r), self.item(r, VALUE_COLUMN)
            if dim not in self._editable or item is None:
                continue
            text = item.text().strip().rstrip("°").replace(",", ".")
            try:
                value = float(text) / self._factor(dim)
            except ValueError:
                changes[dim] = item.text()
                continue
            old = self._original.get(dim)
            shown = None if old is None else self._shown(dim, old)
            if old is None or (text != shown and abs(value - old) > 1e-9):
                changes[dim] = value
        return changes

    def _on_item_changed(self, item: QTableWidgetItem) -> None:
        if self._filling or item.column() != VALUE_COLUMN:
            return
        changed = self.pending_changes()
        self._filling = True
        try:
            dim = self._row_dim(item.row())
            item.setBackground(QColor(theme.CHANGED_BG if dim in changed else theme.ROW_BG))
        finally:
            self._filling = False
        self.changes_changed.emit(changed)

    def show_analysis(self, analysis: Analysis, verify_rows: list[dict] | None = None) -> None:
        self._filling = True
        try:
            self._fill(analysis, verify_rows)
        finally:
            self._filling = False
        self.changes_changed.emit({})

    def _shown(self, dim: str, value: float) -> str:
        if self._factor(dim) == 1.0:
            return f"{value:g}"
        return f"{value * self._factor(dim):.{max(self._decimals, 4)}g}"

    def _fill(self, analysis: Analysis, verify_rows: list[dict] | None) -> None:
        self._original = {d.id: d.value for d in analysis.dimensions}
        self._kinds = {d.id: d.kind for d in analysis.dimensions}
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
            f, n = self._factor(dim.id), self._decimals
            values = [
                dim.id,
                dim.name,
                "" if dim.value is None else f"{self._shown(dim.id, dim.value)}{unit}",
                tolerance_text(dim, general),
                "" if measured is None else f"{measured * f:.{n}f}",
                "" if deviation is None else f"{deviation * f:+.{n + 1}f}",
                S.SOURCE_TEXT.get(dim.source, dim.source),
                S.STATUS_TEXT.get(check.get("status"), check.get("status", "")),
            ]
            tip = dim.reasoning or ""
            if check.get("message"):
                tip = (tip + "\n" + check["message"]).strip()
            editable = dim.id in self._editable
            for c, text in enumerate(values):
                item = QTableWidgetItem(text)
                flags = item.flags() & ~Qt.ItemFlag.ItemIsEditable
                if c == VALUE_COLUMN and editable:
                    flags |= Qt.ItemFlag.ItemIsEditable
                item.setFlags(flags)
                if editable:
                    font = QFont(item.font())
                    font.setBold(c == VALUE_COLUMN)
                    item.setFont(font)
                if c in (2, 4, 5):
                    item.setTextAlignment(
                        Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter
                    )
                if tip:
                    item.setToolTip(tip)
                if check.get("status") in ("fail", "error", "no_check"):
                    item.setBackground(QColor(theme.FAIL_BG))
                elif dim.source == "estimated":
                    item.setBackground(QColor(theme.ESTIMATED_BG))
                self.setItem(r, c, item)
