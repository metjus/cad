"""Window that shows the model's 2D views drawn over the drawing (draw_views, no Claude)."""

from __future__ import annotations

import threading
from pathlib import Path

from PySide6.QtCore import QObject, Qt, Signal
from PySide6.QtGui import QPixmap
from PySide6.QtWidgets import QDialog, QLabel, QScrollArea, QTabWidget, QVBoxLayout

from drawcad.agent_tools.tools import ProjectTools, ToolFailure
from drawcad.core.project import Project
from drawcad.ui import strings_en as S


class _Done(QObject):
    done = Signal(object, str)  # ToolOutput | None, error


class CompareDialog(QDialog):
    def __init__(self, project: Project, python: str | None, timeout_s: float, parent=None):
        super().__init__(parent)
        self.setWindowTitle(S.COMPARE_TITLE)
        self.resize(1100, 760)
        col = QVBoxLayout(self)
        self.help = QLabel(S.COMPARE_RUNNING)
        self.help.setWordWrap(True)
        col.addWidget(self.help)
        self.tabs = QTabWidget()
        col.addWidget(self.tabs, 1)
        self._signal = _Done()
        self._signal.done.connect(self._show)
        tools = ProjectTools(project, "review", python=python, build_timeout_s=timeout_s)

        def work() -> None:
            try:
                self._signal.done.emit(tools.draw_views(None), "")
            except ToolFailure as exc:
                self._signal.done.emit(None, str(exc))

        threading.Thread(target=work, daemon=True).start()

    def _show(self, output, error: str) -> None:
        if output is None:
            self.help.setText(error)
            return
        overlays = [p for p in output.images if p.name.endswith("-overlay.png")]
        self.help.setText(S.COMPARE_HELP if overlays else S.COMPARE_NONE)
        lines = output.text.splitlines()
        for path in output.images:
            tag = Path(path).stem.replace("-overlay", "").replace("-model", "")
            label = QLabel()
            label.setPixmap(QPixmap(str(path)))
            label.setAlignment(Qt.AlignmentFlag.AlignCenter)
            info = next((line for line in lines if line.startswith(tag)), "")
            label.setToolTip(info)
            scroll = QScrollArea()
            scroll.setWidget(label)
            scroll.setWidgetResizable(True)
            self.tabs.addTab(scroll, tag)
