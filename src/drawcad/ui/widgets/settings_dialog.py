"""Settings: the AI (with sign-in status), units, export defaults, updates and appearance."""

from __future__ import annotations

import threading
from collections.abc import Callable
from dataclasses import replace

from PySide6.QtCore import QObject, Signal
from PySide6.QtWidgets import (
    QButtonGroup,
    QCheckBox,
    QComboBox,
    QDialog,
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
    QTabWidget,
    QVBoxLayout,
    QWidget,
)

from drawcad.app.settings import AppSettings
from drawcad.ui import strings_en as S
from drawcad.ui import theme

# (id, label shown in the list); the id is what the AI's command line tool expects
CLAUDE_MODELS = (
    ("opus", "Opus (most capable, recommended)"),
    ("sonnet", "Sonnet (faster, uses less of the limit)"),
    ("haiku", "Haiku (fastest, for simple parts)"),
)
CHATGPT_MODELS = (
    ("gpt-6.3-astra", "GPT-6.3 Astra (recommended)"),
    ("gpt-6.2-sol", "GPT-6.2 Sol"),
    ("gpt-5.3-codex", "GPT-5.3 Codex"),
)
CLAUDE_EFFORTS = ("low", "medium", "high", "xhigh", "max")
CHATGPT_EFFORTS = ("low", "medium", "high", "xhigh")
TOLERANCES = ("ISO 2768-f", "ISO 2768-m", "ISO 2768-c", "ISO 2768-v", "")
UNITS = (("mm", "Millimetres (mm)"), ("in", "Inches (in)"))
THEMES = (("dark", "Dark (blueprint)"), ("light", "Light"))

StatusCheck = Callable[[str, AppSettings], object]  # provider, settings -> EnvironmentStatus


def model_combo(models: tuple[tuple[str, str], ...], current: str) -> QComboBox:
    """A drop-down list of known models; another model id can still be typed in."""
    combo = QComboBox()
    combo.setEditable(True)
    combo.setInsertPolicy(QComboBox.InsertPolicy.NoInsert)
    for ident, label in models:
        combo.addItem(label, ident)
    index = combo.findData(current)
    if index >= 0:
        combo.setCurrentIndex(index)
    else:
        combo.setEditText(current)
    return combo


def combo_model_id(combo: QComboBox) -> str:
    """The model id of the choice, or the id the user typed."""
    text = combo.currentText().strip()
    index = combo.findText(text)
    if index >= 0 and combo.itemData(index):
        return str(combo.itemData(index))
    return text


def data_combo(items, current) -> QComboBox:
    combo = QComboBox()
    for ident, label in items:
        combo.addItem(label, ident)
    combo.setCurrentIndex(max(0, combo.findData(current)))
    return combo


def status_text(status) -> tuple[bool | None, str, bool]:
    """(ok, text, whether a Sign in button helps) for an EnvironmentStatus."""
    if status is None:
        return None, S.SETTINGS_STATUS_UNKNOWN, False
    if status.ok:
        text = S.SETTINGS_STATUS_OK.format(
            method=status.auth_method or "subscription", version=status.version or "?"
        )
        return True, text, False
    if status.problem == "not_installed":
        return False, S.SETTINGS_STATUS_MISSING, False
    return False, status.message, bool(status.executable)


class _StatusSignal(QObject):
    done = Signal(str, object)  # provider, EnvironmentStatus or Exception


class AiCard(QFrame):
    """One AI: choose it, its model and effort, and see whether it is signed in."""

    sign_in_requested = Signal(str)
    check_requested = Signal(str)

    def __init__(self, provider, title, sub, models, efforts, settings, group):
        super().__init__()
        self.provider = provider
        self.setObjectName("panel")
        lay = QVBoxLayout(self)
        lay.setContentsMargins(16, 14, 16, 14)
        self.radio = QRadioButton(title)
        self.radio.setStyleSheet("font-size: 12pt; font-weight: 700;")
        group.addButton(self.radio)
        lay.addWidget(self.radio)
        text = QLabel(sub)
        text.setObjectName("muted")
        text.setWordWrap(True)
        lay.addWidget(text)

        status_row = QHBoxLayout()
        self.status_dot = QLabel()
        self.status_dot.setFixedSize(10, 10)
        self.status = QLabel("")
        self.status.setWordWrap(True)
        status_row.addWidget(self.status_dot)
        status_row.addWidget(self.status, 1)
        lay.addLayout(status_row)
        buttons = QHBoxLayout()
        self.sign_in = QPushButton(S.ENV_SIGN_IN)
        self.sign_in.setToolTip(S.SETTINGS_SIGN_IN_TIP)
        self.sign_in.clicked.connect(lambda: self.sign_in_requested.emit(provider))
        self.test = QPushButton(S.SETTINGS_TEST)
        self.test.setToolTip(S.SETTINGS_TEST_TIP)
        self.test.clicked.connect(lambda: self.check_requested.emit(provider))
        buttons.addWidget(self.sign_in)
        buttons.addWidget(self.test)
        buttons.addStretch(1)
        lay.addLayout(buttons)

        chatgpt = provider == "chatgpt"
        self.model = model_combo(models, settings.chatgpt_model if chatgpt else settings.model)
        self.effort = QComboBox()
        self.effort.addItems(list(efforts))
        self.effort.setCurrentText(settings.chatgpt_effort if chatgpt else settings.effort)
        self.path = QLineEdit((settings.codex_path if chatgpt else settings.claude_path) or "")
        self.path.setPlaceholderText(S.SETTINGS_PATH_HINT)
        form = QFormLayout()
        form.addRow(S.SETTINGS_MODEL, self.model)
        form.addRow(S.SETTINGS_EFFORT, self.effort)
        form.addRow(S.SETTINGS_PATH, self.path)
        holder = QWidget()
        holder.setLayout(form)
        lay.addWidget(holder)
        self.set_status(None, S.SETTINGS_STATUS_UNKNOWN, True)

    def set_status(self, ok: bool | None, text: str, can_sign_in: bool = False) -> None:
        colour = {True: theme.OK, False: theme.DANGER, None: theme.MUTED}[ok]
        self.status_dot.setStyleSheet(f"background: {colour}; border-radius: 5px;")
        self.status.setText(text)
        self.sign_in.setVisible(can_sign_in)


class SettingsDialog(QDialog):
    AI_FIELDS = (
        "ai_provider",
        "model",
        "effort",
        "claude_path",
        "chatgpt_model",
        "chatgpt_effort",
        "codex_path",
        "build_timeout_s",
    )

    def __init__(
        self,
        settings: AppSettings,
        parent=None,
        status_check: StatusCheck | None = None,
        sign_in: Callable[[str, AppSettings], None] | None = None,
    ):
        super().__init__(parent)
        self.settings = settings
        self._status_check = status_check
        self._sign_in = sign_in
        self._signal = _StatusSignal()
        self._signal.done.connect(self._on_status)
        self.setWindowTitle(S.SETTINGS_TITLE)
        self.setMinimumWidth(800)
        col = QVBoxLayout(self)
        col.setContentsMargins(18, 16, 18, 16)
        col.setSpacing(12)
        self.tabs = QTabWidget()
        self.tabs.addTab(self._ai_tab(), S.SETTINGS_AI)
        self.tabs.addTab(self._model_tab(), S.SETTINGS_MODELLING)
        self.tabs.addTab(self._general_tab(), S.SETTINGS_GENERAL)
        col.addWidget(self.tabs, 1)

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
        if status_check is not None:
            for provider in ("claude", "chatgpt"):
                self.check(provider)

    # --- tabs ------------------------------------------------------------------

    def _ai_tab(self) -> QWidget:
        page = QWidget()
        col = QVBoxLayout(page)
        col.setContentsMargins(14, 14, 14, 14)
        help_ = QLabel(S.SETTINGS_AI_HELP)
        help_.setObjectName("muted")
        help_.setWordWrap(True)
        col.addWidget(help_)
        cards = QGridLayout()
        cards.setHorizontalSpacing(14)
        self.group = QButtonGroup(self)
        s = self.settings
        self.claude = AiCard(
            "claude",
            S.SETTINGS_CLAUDE,
            S.SETTINGS_CLAUDE_SUB,
            CLAUDE_MODELS,
            CLAUDE_EFFORTS,
            s,
            self.group,
        )
        self.chatgpt = AiCard(
            "chatgpt",
            S.SETTINGS_CHATGPT,
            S.SETTINGS_CHATGPT_SUB,
            CHATGPT_MODELS,
            CHATGPT_EFFORTS,
            s,
            self.group,
        )
        for card in (self.claude, self.chatgpt):
            card.sign_in_requested.connect(self._do_sign_in)
            card.check_requested.connect(self.check)
        cards.addWidget(self.claude, 0, 0)
        cards.addWidget(self.chatgpt, 0, 1)
        col.addLayout(cards)
        col.addStretch(1)
        (self.chatgpt if s.ai_provider == "chatgpt" else self.claude).radio.setChecked(True)
        # short names used by callers and tests
        self.claude_radio, self.chatgpt_radio = self.claude.radio, self.chatgpt.radio
        self.claude_model, self.chatgpt_model = self.claude.model, self.chatgpt.model
        return page

    def _model_tab(self) -> QWidget:
        page = QWidget()
        form = QFormLayout(page)
        form.setContentsMargins(18, 18, 18, 18)
        form.setVerticalSpacing(12)
        s = self.settings
        self.units = data_combo(UNITS, s.units)
        form.addRow(S.SETTINGS_UNITS, self.units)
        self.decimals = QSpinBox()
        self.decimals.setRange(0, 6)
        self.decimals.setValue(int(s.decimals))
        form.addRow(S.SETTINGS_DECIMALS, self.decimals)
        self.tolerance = QComboBox()
        for t in TOLERANCES:
            self.tolerance.addItem(t or S.SETTINGS_TOLERANCE_NONE, t)
        self.tolerance.setCurrentIndex(max(0, self.tolerance.findData(s.default_tolerance)))
        self.tolerance.setToolTip(S.SETTINGS_TOLERANCE_TIP)
        form.addRow(S.SETTINGS_TOLERANCE, self.tolerance)
        self.export_format = data_combo(tuple(S.EXPORT_FORMATS.items()), s.export_format)
        form.addRow(S.SETTINGS_EXPORT_FORMAT, self.export_format)
        self.export_quality = data_combo(tuple(S.EXPORT_QUALITIES.items()), s.export_quality)
        self.export_quality.setToolTip(S.SETTINGS_EXPORT_QUALITY_TIP)
        form.addRow(S.SETTINGS_EXPORT_QUALITY, self.export_quality)
        note = QLabel(S.SETTINGS_UNITS_NOTE)
        note.setObjectName("muted")
        note.setWordWrap(True)
        form.addRow(note)
        return page

    def _general_tab(self) -> QWidget:
        page = QWidget()
        form = QFormLayout(page)
        form.setContentsMargins(18, 18, 18, 18)
        form.setVerticalSpacing(12)
        s = self.settings
        folder_row = QHBoxLayout()
        self.projects_dir = QLineEdit(s.projects_dir)
        browse = QPushButton(S.SETTINGS_BROWSE)
        browse.clicked.connect(self._browse_projects)
        folder_row.addWidget(self.projects_dir, 1)
        folder_row.addWidget(browse)
        form.addRow(S.SETTINGS_PROJECTS, folder_row)
        self.timeout = QSpinBox()
        self.timeout.setRange(20, 900)
        self.timeout.setValue(int(s.build_timeout_s))
        form.addRow(S.SETTINGS_TIMEOUT, self.timeout)
        self.check_updates = QCheckBox(S.SETTINGS_UPDATES_LABEL)
        self.check_updates.setChecked(bool(s.check_updates))
        form.addRow(S.SETTINGS_UPDATES, self.check_updates)
        self.theme = data_combo(THEMES, s.theme)
        form.addRow(S.SETTINGS_THEME, self.theme)
        self.font_scale = QComboBox()
        for label, value in theme.FONT_SCALES.items():
            self.font_scale.addItem(label, value)
        best = min(theme.FONT_SCALES.values(), key=lambda v: abs(v - float(s.font_scale)))
        self.font_scale.setCurrentIndex(self.font_scale.findData(best))
        form.addRow(S.SETTINGS_FONT, self.font_scale)
        return page

    # --- sign-in status ---------------------------------------------------------

    def _card(self, provider: str) -> AiCard:
        return self.chatgpt if provider == "chatgpt" else self.claude

    def draft(self) -> AppSettings:
        """The settings as entered in the dialog, without changing the saved ones."""
        draft = replace(self.settings)
        self._write(draft)
        return draft

    def check(self, provider: str) -> None:
        if self._status_check is None:
            return
        self._card(provider).set_status(None, S.SETTINGS_STATUS_CHECKING)
        draft = self.draft()

        def work() -> None:
            try:
                status = self._status_check(provider, draft)
            except Exception as exc:  # a broken install must not crash the dialog
                status = exc
            self._signal.done.emit(provider, status)

        threading.Thread(target=work, daemon=True).start()

    def _on_status(self, provider: str, status) -> None:
        if isinstance(status, Exception):
            self._card(provider).set_status(False, str(status))
        else:
            self._card(provider).set_status(*status_text(status))

    def _do_sign_in(self, provider: str) -> None:
        if self._sign_in is None:
            return
        try:
            self._sign_in(provider, self.draft())
        except Exception as exc:
            self._card(provider).set_status(False, str(exc))
            return
        self._card(provider).set_status(None, S.SETTINGS_SIGN_IN_STARTED, True)

    def _browse_projects(self) -> None:
        folder = QFileDialog.getExistingDirectory(
            self, S.SETTINGS_PROJECTS, self.projects_dir.text()
        )
        if folder:
            self.projects_dir.setText(folder)

    # --- result -------------------------------------------------------------

    def _write(self, s: AppSettings) -> None:
        s.ai_provider = "chatgpt" if self.chatgpt.radio.isChecked() else "claude"
        s.model = combo_model_id(self.claude.model) or "opus"
        s.effort = self.claude.effort.currentText()
        s.claude_path = self.claude.path.text().strip() or None
        s.chatgpt_model = combo_model_id(self.chatgpt.model) or "gpt-6.3-astra"
        s.chatgpt_effort = self.chatgpt.effort.currentText()
        s.codex_path = self.chatgpt.path.text().strip() or None
        s.projects_dir = self.projects_dir.text().strip() or s.projects_dir
        s.build_timeout_s = float(self.timeout.value())
        s.units = self.units.currentData()
        s.decimals = int(self.decimals.value())
        s.default_tolerance = self.tolerance.currentData()
        s.export_format = self.export_format.currentData()
        s.export_quality = self.export_quality.currentData()
        s.check_updates = self.check_updates.isChecked()
        s.theme = self.theme.currentData()
        s.font_scale = float(self.font_scale.currentData())

    def apply(self) -> bool:
        """Write the dialog into the settings. True if the AI or its options changed."""
        before = tuple(getattr(self.settings, f) for f in self.AI_FIELDS)
        self._write(self.settings)
        return before != tuple(getattr(self.settings, f) for f in self.AI_FIELDS)
