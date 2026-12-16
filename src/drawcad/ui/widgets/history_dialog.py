"""Version history of a project, with restore."""

from __future__ import annotations

from datetime import datetime

from PySide6.QtCore import Qt, Signal
from PySide6.QtGui import QColor
from PySide6.QtWidgets import (
    QAbstractItemView,
    QDialog,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QPushButton,
    QTableWidget,
    QTableWidgetItem,
    QVBoxLayout,
)

from drawcad.core.project import Project
from drawcad.core.versions import current_version, list_versions
from drawcad.ui import strings_en as S
from drawcad.ui import theme


def _time(created: str) -> str:
    try:
        return datetime.fromisoformat(created).strftime("%d %b %H:%M")
    except ValueError:
        return created


class HistoryDialog(QDialog):
    restore_requested = Signal(int)

    def __init__(self, project: Project, parent=None):
        super().__init__(parent)
        self.project = project
        self.setWindowTitle(S.HISTORY_TITLE)
        self.resize(820, 520)
        col = QVBoxLayout(self)
        col.setContentsMargins(18, 16, 18, 14)
        title = QLabel(S.HISTORY_TITLE)
        title.setObjectName("h2")
        col.addWidget(title)
        self.table = QTableWidget(0, len(S.HISTORY_HEADERS))
        self.table.setHorizontalHeaderLabels(S.HISTORY_HEADERS)
        self.table.verticalHeader().setVisible(False)
        self.table.setSelectionBehavior(QAbstractItemView.SelectionBehavior.SelectRows)
        self.table.setSelectionMode(QAbstractItemView.SelectionMode.SingleSelection)
        self.table.setEditTriggers(QAbstractItemView.EditTrigger.NoEditTriggers)
        self.table.setAlternatingRowColors(True)
        header = self.table.horizontalHeader()
        header.setSectionResizeMode(1, QHeaderView.ResizeMode.Stretch)
        for c in (0, 2, 3, 4):
            header.setSectionResizeMode(c, QHeaderView.ResizeMode.ResizeToContents)
        col.addWidget(self.table, 1)
        row = QHBoxLayout()
        hint = QLabel(S.HISTORY_RESTORE_TIP)
        hint.setObjectName("muted")
        row.addWidget(hint, 1)
        self.restore = QPushButton(S.HISTORY_RESTORE)
        self.restore.setObjectName("primary")
        self.restore.clicked.connect(self._restore)
        close = QPushButton(S.CANCEL)
        close.clicked.connect(self.reject)
        row.addWidget(close)
        row.addWidget(self.restore)
        col.addLayout(row)
        self.table.itemSelectionChanged.connect(self._on_select)
        self.reload()

    def reload(self) -> None:
        versions = list(reversed(list_versions(self.project)))
        current = current_version(self.project)
        self.table.setRowCount(len(versions))
        for r, v in enumerate(versions):
            result = v.result()
            ok = None if result is None else bool(result.get("ok"))
            cells = [
                v.name + ("  (current)" if current and v.number == current.number else ""),
                v.label,
                S.HISTORY_AUTHORS.get(v.author, v.author),
                _time(v.created),
                S.HISTORY_RESULT[ok],
            ]
            for c, text in enumerate(cells):
                item = QTableWidgetItem(text)
                item.setData(Qt.ItemDataRole.UserRole, v.number)
                if c == 4 and ok is not None:
                    item.setForeground(QColor(theme.OK if ok else theme.DANGER))
                self.table.setItem(r, c, item)
        self._on_select()

    def selected_version(self) -> int | None:
        items = self.table.selectedItems()
        return int(items[0].data(Qt.ItemDataRole.UserRole)) if items else None

    def _on_select(self) -> None:
        number = self.selected_version()
        current = current_version(self.project)
        self.restore.setEnabled(number is not None and (not current or number != current.number))

    def _restore(self) -> None:
        number = self.selected_version()
        if number is not None:
            self.restore_requested.emit(number)
            self.accept()
