"""Log of the steps of the current run."""

from __future__ import annotations

from datetime import datetime

from PySide6.QtGui import QColor
from PySide6.QtWidgets import QListWidget, QListWidgetItem

from drawcad.ui import theme


class StepLog(QListWidget):
    def __init__(self, parent=None):
        super().__init__(parent)
        self.setObjectName("stepLog")
        self.setWordWrap(True)
        self.setUniformItemSizes(False)
        self.setSelectionMode(QListWidget.SelectionMode.NoSelection)

    def add(self, text: str, kind: str = "app") -> None:
        for i, line in enumerate(text.strip().splitlines() or [""]):
            stamp = datetime.now().strftime("%H:%M:%S") if i == 0 else "        "
            item = QListWidgetItem(f"{stamp}  {line}")
            item.setForeground(QColor(theme.LOG_COLOURS.get(kind, theme.TEXT)))
            self.addItem(item)
        self.scrollToBottom()

    def lines(self) -> list[str]:
        return [self.item(i).text() for i in range(self.count())]
