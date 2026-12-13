"""One missing or unclear item with the user's three choices."""

from __future__ import annotations

from PySide6.QtWidgets import (
    QButtonGroup,
    QDoubleSpinBox,
    QFrame,
    QHBoxLayout,
    QLabel,
    QRadioButton,
    QVBoxLayout,
)

from drawcad.core.analysis_schema import Dimension, Issue
from drawcad.core.workflow import UserResolution
from drawcad.ui import strings_en as S


class IssueCard(QFrame):
    def __init__(self, issue: Issue, dimension: Dimension | None, parent=None):
        super().__init__(parent)
        self.issue = issue
        self.setObjectName("issueCard")
        layout = QVBoxLayout(self)
        layout.setContentsMargins(12, 10, 12, 10)

        title = QLabel(issue.message)
        title.setWordWrap(True)
        title.setObjectName("issueMessage")
        layout.addWidget(title)
        if dimension is not None:
            sub = QLabel(f"{dimension.id}: {dimension.name}")
            sub.setObjectName("issueSub")
            layout.addWidget(sub)

        self.group = QButtonGroup(self)
        self.enter = QRadioButton(S.MISSING_ENTER)
        self.value = QDoubleSpinBox()
        self.value.setDecimals(3)
        self.value.setRange(-100000, 100000)
        self.value.setSuffix(" mm")
        self.value.setEnabled(False)
        row = QHBoxLayout()
        row.addWidget(self.enter)
        row.addWidget(self.value)
        row.addStretch(1)
        layout.addLayout(row)

        self.estimate = QRadioButton(S.MISSING_ACCEPT if issue.estimate else S.MISSING_ESTIMATE)
        layout.addWidget(self.estimate)
        if issue.estimate:
            est = QLabel(
                S.MISSING_ESTIMATE_TEXT.format(
                    value=issue.estimate.value,
                    confidence=issue.estimate.confidence,
                    reasoning=issue.estimate.reasoning,
                )
            )
            est.setWordWrap(True)
            est.setObjectName("issueEstimate")
            layout.addWidget(est)
            self.value.setValue(issue.estimate.value)

        self.stop = QRadioButton(S.MISSING_STOP)
        layout.addWidget(self.stop)
        for b in (self.enter, self.estimate, self.stop):
            self.group.addButton(b)
        self.enter.toggled.connect(self.value.setEnabled)
        if issue.estimate:
            self.estimate.setChecked(True)

    def wants_estimate(self) -> bool:
        return self.estimate.isChecked() and self.issue.estimate is None

    def resolution(self) -> UserResolution | None:
        if self.enter.isChecked():
            return UserResolution("user", self.value.value())
        if self.stop.isChecked():
            return UserResolution("stopped")
        if self.estimate.isChecked() and self.issue.estimate is not None:
            return UserResolution("estimated")
        return None
