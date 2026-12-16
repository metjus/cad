"""Settings: which AI to use and, separately for each AI, which model and effort."""

from __future__ import annotations

from PySide6.QtCore import Qt
from PySide6.QtWidgets import (
    QButtonGroup,
    QComboBox,
    QDialog,
    QDoubleSpinBox,
    QFileDialog,
    QFormLayout,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QPushButton,
    QRadioButton,
    QSpinBox,
    QVBoxLayout,
    QWidget,
)

from drawcad.app.settings import AppSettings
from drawcad.ui import strings_en as S

CLAUDE_MODELS = ("opus", "sonnet", "haiku")
CLAUDE_EFFORTS = ("low", "medium", "high", "xhigh", "max")
CHATGPT_MODELS = ("gpt-6.3-astra", "gpt-6.2-sol", "gpt-5.3-codex")
CHATGPT_EFFORTS = ("low", "medium", "high", "xhigh")


def _combo(values: tuple[str, ...], current: str, editable: bool = True) -> QComboBox:
    combo = QComboBox()
    combo.setEditable(editable)
    combo.addItems(list(values))
    if current not in values:
        combo.addItem(current)
    combo.setCurrentText(current)
    return combo


class SettingsDialog(QDialog):
    def __init__(self, settings: AppSettings, parent=None):
        super().__init__(parent)
        self.settings = settings
        self.setWindowTitle(S.SETTINGS_TITLE)
        self.setMinimumWidth(720)
        col = QVBoxLayout(self)
        col.setContentsMargins(22, 20, 22, 18)
        col.setSpacing(12)

        head = QLabel(S.SETTINGS_AI)
        head.setObjectName("h2")
        col.addWidget(head)
        help_ = QLabel(S.SETTINGS_AI_HELP)
        help_.setObjectName("muted")
        help_.setWordWrap(True)
        col.addWidget(help_)

        cards = QGridLayout()
        cards.setHorizontalSpacing(14)
        self.group = QButtonGroup(self)

        self.claude_radio, claude_box = self._ai_card(S.SETTINGS_CLAUDE, S.SETTINGS_CLAUDE_SUB)
        self.claude_model = _combo(CLAUDE_MODELS, settings.model)
        self.claude_effort = _combo(CLAUDE_EFFORTS, settings.effort, editable=False)
        self.claude_path = QLineEdit(settings.claude_path or "")
        self.claude_path.setPlaceholderText(S.SETTINGS_PATH_HINT)
        self._fill(claude_box, self.claude_model, self.claude_effort, self.claude_path)

        self.chatgpt_radio, chatgpt_box = self._ai_card(S.SETTINGS_CHATGPT, S.SETTINGS_CHATGPT_SUB)
        self.chatgpt_model = _combo(CHATGPT_MODELS, settings.chatgpt_model)
        self.chatgpt_effort = _combo(CHATGPT_EFFORTS, settings.chatgpt_effort, editable=False)
        self.codex_path = QLineEdit(settings.codex_path or "")
        self.codex_path.setPlaceholderText(S.SETTINGS_PATH_HINT)
        self._fill(chatgpt_box, self.chatgpt_model, self.chatgpt_effort, self.codex_path)

        cards.addWidget(claude_box, 0, 0)
        cards.addWidget(chatgpt_box, 0, 1)
        col.addLayout(cards)
        (self.chatgpt_radio if settings.ai_provider == "chatgpt" else self.claude_radio).setChecked(
            True
        )

        general = QLabel(S.SETTINGS_GENERAL)
        general.setObjectName("h2")
        col.addWidget(general)
        form = QFormLayout()
        form.setLabelAlignment(Qt.AlignmentFlag.AlignLeft)
        folder_row = QHBoxLayout()
        self.projects_dir = QLineEdit(settings.projects_dir)
        browse = QPushButton(S.SETTINGS_BROWSE)
        browse.clicked.connect(self._browse_projects)
        folder_row.addWidget(self.projects_dir, 1)
        folder_row.addWidget(browse)
        form.addRow(S.SETTINGS_PROJECTS, folder_row)
        self.timeout = QSpinBox()
        self.timeout.setRange(20, 900)
        self.timeout.setValue(int(settings.build_timeout_s))
        form.addRow(S.SETTINGS_TIMEOUT, self.timeout)
        printer_row = QHBoxLayout()
        self.printer = []
        for value in (list(settings.printer_volume_mm) + [256.0] * 3)[:3]:
            spin = QDoubleSpinBox()
            spin.setRange(20, 2000)
            spin.setDecimals(0)
            spin.setValue(float(value))
            self.printer.append(spin)
            printer_row.addWidget(spin)
        form.addRow(S.SETTINGS_PRINTER, printer_row)
        col.addLayout(form)

        buttons = QHBoxLayout()
        buttons.addStretch(1)
        cancel = QPushButton(S.CANCEL)
        cancel.clicked.connect(self.reject)
        save = QPushButton(S.SETTINGS_SAVE)
        save.setObjectName("primary")
        save.clicked.connect(self.accept)
        buttons.addWidget(cancel)
        buttons.addWidget(save)
        col.addLayout(buttons)

    def _ai_card(self, title: str, sub: str) -> tuple[QRadioButton, QFrame]:
        box = QFrame()
        box.setObjectName("panel")
        lay = QVBoxLayout(box)
        lay.setContentsMargins(16, 14, 16, 14)
        radio = QRadioButton(title)
        radio.setStyleSheet("font-size: 12pt; font-weight: 700;")
        self.group.addButton(radio)
        lay.addWidget(radio)
        text = QLabel(sub)
        text.setObjectName("muted")
        text.setWordWrap(True)
        lay.addWidget(text)
        return radio, box

    @staticmethod
    def _fill(box: QFrame, model: QComboBox, effort: QComboBox, path: QLineEdit) -> None:
        form = QFormLayout()
        form.addRow(S.SETTINGS_MODEL, model)
        form.addRow(S.SETTINGS_EFFORT, effort)
        form.addRow(S.SETTINGS_PATH, path)
        holder = QWidget()
        holder.setLayout(form)
        box.layout().addWidget(holder)

    def _browse_projects(self) -> None:
        folder = QFileDialog.getExistingDirectory(
            self, S.SETTINGS_PROJECTS, self.projects_dir.text()
        )
        if folder:
            self.projects_dir.setText(folder)

    def apply(self) -> bool:
        """Write the dialog into the settings. True if the AI or its options changed."""
        s = self.settings
        before = (
            s.ai_provider,
            s.model,
            s.effort,
            s.claude_path,
            s.chatgpt_model,
            s.chatgpt_effort,
            s.codex_path,
            s.build_timeout_s,
        )
        s.ai_provider = "chatgpt" if self.chatgpt_radio.isChecked() else "claude"
        s.model = self.claude_model.currentText().strip() or "opus"
        s.effort = self.claude_effort.currentText()
        s.claude_path = self.claude_path.text().strip() or None
        s.chatgpt_model = self.chatgpt_model.currentText().strip() or "gpt-6.3-astra"
        s.chatgpt_effort = self.chatgpt_effort.currentText()
        s.codex_path = self.codex_path.text().strip() or None
        s.projects_dir = self.projects_dir.text().strip() or s.projects_dir
        s.build_timeout_s = float(self.timeout.value())
        s.printer_volume_mm = [spin.value() for spin in self.printer]
        after = (
            s.ai_provider,
            s.model,
            s.effort,
            s.claude_path,
            s.chatgpt_model,
            s.chatgpt_effort,
            s.codex_path,
            s.build_timeout_s,
        )
        return before != after
