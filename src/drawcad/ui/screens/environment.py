"""Shown when the chosen AI (Claude Code or Codex for ChatGPT) is missing or not signed in."""

from __future__ import annotations

from PySide6.QtCore import Qt, Signal
from PySide6.QtWidgets import QFrame, QHBoxLayout, QLabel, QPushButton, QVBoxLayout

from drawcad.agent_runner.base import EnvironmentStatus
from drawcad.ui import strings_en as S
from drawcad.ui.widgets.brand import BlueprintBackground, LogoMark


class EnvironmentScreen(BlueprintBackground):
    check_requested = Signal()
    sign_in_requested = Signal()
    switch_requested = Signal()  # use the other AI
    settings_requested = Signal()

    def __init__(self, parent=None):
        super().__init__(parent)
        self.ai_name = "Claude"
        outer = QVBoxLayout(self)
        outer.setAlignment(Qt.AlignmentFlag.AlignCenter)
        card = QFrame()
        card.setObjectName("card")
        card.setMaximumWidth(660)
        layout = QVBoxLayout(card)
        layout.setContentsMargins(32, 28, 32, 26)
        layout.setSpacing(12)
        top = QHBoxLayout()
        top.addWidget(LogoMark(44))
        titles = QVBoxLayout()
        title = QLabel(S.ENV_TITLE)
        title.setObjectName("h1")
        titles.addWidget(title)
        sub = QLabel(S.ENV_SUBTITLE)
        sub.setObjectName("muted")
        sub.setWordWrap(True)
        titles.addWidget(sub)
        top.addLayout(titles, 1)
        layout.addLayout(top)
        self.message = QLabel(S.ENV_CHECKING.format(ai=self.ai_name))
        self.message.setWordWrap(True)
        self.message.setTextInteractionFlags(Qt.TextInteractionFlag.TextSelectableByMouse)
        self.message.setObjectName("envMessage")
        layout.addWidget(self.message)
        row = QHBoxLayout()
        self.switch = QPushButton("")
        self.switch.setObjectName("ghost")
        self.switch.clicked.connect(self.switch_requested)
        settings = QPushButton(S.ENV_SETTINGS)
        settings.setObjectName("ghost")
        settings.clicked.connect(self.settings_requested)
        self.sign_in = QPushButton(S.ENV_SIGN_IN)
        self.sign_in.clicked.connect(self.sign_in_requested)
        check = QPushButton(S.ENV_CHECK)
        check.setObjectName("primary")
        check.clicked.connect(self.check_requested)
        row.addWidget(self.switch)
        row.addWidget(settings)
        row.addStretch(1)
        row.addWidget(self.sign_in)
        row.addWidget(check)
        layout.addLayout(row)
        outer.addWidget(card)

    def set_ai(self, name: str, other: str) -> None:
        self.ai_name = name
        self.switch.setText(S.ENV_USE_OTHER.format(ai=other))

    def show_checking(self) -> None:
        self.message.setText(S.ENV_CHECKING.format(ai=self.ai_name))

    def show_status(self, status: EnvironmentStatus) -> None:
        self.message.setText(status.message)
        self.sign_in.setVisible(
            status.problem in ("not_logged_in", "not_subscription") and bool(status.executable)
        )
