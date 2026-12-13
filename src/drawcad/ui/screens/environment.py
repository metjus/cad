"""Shown when Claude Code is missing, too old or not signed in."""

from __future__ import annotations

from PySide6.QtCore import Qt, Signal
from PySide6.QtWidgets import QFrame, QHBoxLayout, QLabel, QPushButton, QVBoxLayout, QWidget

from drawcad.agent_runner.base import EnvironmentStatus
from drawcad.ui import strings_en as S


class EnvironmentScreen(QWidget):
    check_requested = Signal()
    sign_in_requested = Signal()

    def __init__(self, parent=None):
        super().__init__(parent)
        outer = QVBoxLayout(self)
        outer.setAlignment(Qt.AlignmentFlag.AlignCenter)
        card = QFrame()
        card.setObjectName("card")
        card.setMaximumWidth(620)
        layout = QVBoxLayout(card)
        layout.setContentsMargins(28, 24, 28, 24)
        title = QLabel(S.ENV_TITLE)
        title.setObjectName("h1")
        layout.addWidget(title)
        self.message = QLabel(S.ENV_CHECKING)
        self.message.setWordWrap(True)
        self.message.setTextInteractionFlags(Qt.TextInteractionFlag.TextSelectableByMouse)
        self.message.setObjectName("envMessage")
        layout.addWidget(self.message)
        row = QHBoxLayout()
        self.sign_in = QPushButton(S.ENV_SIGN_IN)
        self.sign_in.clicked.connect(self.sign_in_requested)
        check = QPushButton(S.ENV_CHECK)
        check.setObjectName("primary")
        check.clicked.connect(self.check_requested)
        row.addStretch(1)
        row.addWidget(self.sign_in)
        row.addWidget(check)
        layout.addLayout(row)
        outer.addWidget(card)

    def show_status(self, status: EnvironmentStatus) -> None:
        self.message.setText(status.message)
        self.sign_in.setVisible(status.problem in ("not_logged_in", "not_subscription"))
