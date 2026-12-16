"""Dimension table: drawing value, model value, deviation, source and status."""

from __future__ import annotations

from PySide6.QtCore import Qt, Signal
from PySide6.QtGui import QColor, QFont
from PySide6.QtWidgets import QAbstractItemView, QHeaderView, QTableWidget, QTableWidgetItem

from drawcad.core.analysis_schema import Analysis, Dimension
from drawcad.ui import strings_en as S
from drawcad.ui import theme

ESTIMATED_BG = QColor(theme.ESTIMATED_BG)
FAIL_BG = QColor(theme.FAIL_BG)
CHANGED_BG = QColor(theme.CHANGED_BG)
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
        self._original: dict[str, float | None] = {}
        self._filling = False
        self.itemChanged.connect(self._on_item_changed)
        self.setSelectionBehavior(QAbstractItemView.SelectionBehavior.SelectRows)
        self.setAlternatingRowColors(True)
        header = self.horizontalHeader()
        header.setSectionResizeMode(QHeaderView.ResizeMode.ResizeToContents)
        header.setSectionResizeMode(1, QHeaderView.ResizeMode.Stretch)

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
                value = float(text)
            except ValueError:
                changes[dim] = item.text()
                continue
            old = self._original.get(dim)
            if old is None or abs(value - old) > 1e-12:
                changes[dim] = value
        return changes

    def _on_item_changed(self, item: QTableWidgetItem) -> None:
        if self._filling or item.column() != VALUE_COLUMN:
            return
        changed = self.pending_changes()
        self._filling = True
        try:
            dim = self._row_dim(item.row())
            item.setBackground(CHANGED_BG if dim in changed else QColor(theme.ROW_BG))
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

    def _fill(self, analysis: Analysis, verify_rows: list[dict] | None) -> None:
        self._original = {d.id: d.value for d in analysis.dimensions}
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
                    item.setBackground(FAIL_BG)
                elif dim.source == "estimated":
                    item.setBackground(ESTIMATED_BG)
                self.setItem(r, c, item)
