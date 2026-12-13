"""Start screen: new project from a drawing, and recent projects."""

from __future__ import annotations

from pathlib import Path

from PySide6.QtCore import Signal
from PySide6.QtWidgets import (
    QFileDialog,
    QFrame,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QListWidget,
    QListWidgetItem,
    QPlainTextEdit,
    QPushButton,
    QRadioButton,
    QVBoxLayout,
    QWidget,
)

from drawcad.core.project import Project
from drawcad.ui import strings_en as S
from drawcad.ui.widgets.drop import DRAWING_SUFFIXES, dropped_files


class StartScreen(QWidget):
    create_requested = Signal(str, list, str)  # name, files, note
    open_requested = Signal(Path)

    def __init__(self, parent=None):
        super().__init__(parent)
        self._files: list[Path] = []
        outer = QHBoxLayout(self)
        outer.setContentsMargins(40, 32, 40, 32)
        outer.setSpacing(32)

        form = QFrame()
        form.setObjectName("card")
        f = QVBoxLayout(form)
        f.setContentsMargins(24, 20, 24, 24)
        title = QLabel(S.START_TITLE)
        title.setObjectName("h1")
        f.addWidget(title)
        sub = QLabel(S.START_SUBTITLE)
        sub.setObjectName("muted")
        f.addWidget(sub)
        f.addSpacing(12)

        self.mode_drawing = QRadioButton(S.START_MODE_DRAWING)
        self.mode_drawing.setChecked(True)
        self.mode_photo = QRadioButton(S.START_MODE_PHOTO)
        self.mode_photo.setEnabled(False)
        f.addWidget(self.mode_drawing)
        f.addWidget(self.mode_photo)
        f.addSpacing(8)

        f.addWidget(QLabel(S.START_FILES))
        self.file_list = QListWidget()
        self.file_list.setMaximumHeight(110)
        f.addWidget(self.file_list)
        hint = QLabel(S.START_DROP_HINT)
        hint.setObjectName("muted")
        f.addWidget(hint)
        row = QHBoxLayout()
        add = QPushButton(S.START_ADD_FILES)
        add.clicked.connect(self._add_files)
        clear = QPushButton(S.START_CLEAR_FILES)
        clear.clicked.connect(self._clear_files)
        row.addWidget(add)
        row.addWidget(clear)
        row.addStretch(1)
        f.addLayout(row)

        f.addWidget(QLabel(S.START_NAME))
        self.name = QLineEdit()
        f.addWidget(self.name)
        f.addWidget(QLabel(S.START_NOTE))
        self.note = QPlainTextEdit()
        self.note.setPlaceholderText(S.START_NOTE_HINT)
        self.note.setMaximumHeight(70)
        f.addWidget(self.note)

        self.error = QLabel("")
        self.error.setObjectName("error")
        f.addWidget(self.error)
        self.begin = QPushButton(S.START_BEGIN)
        self.begin.setObjectName("primary")
        self.begin.clicked.connect(self._submit)
        f.addWidget(self.begin)
        f.addStretch(1)
        outer.addWidget(form, 3)

        recent = QFrame()
        recent.setObjectName("card")
        r = QVBoxLayout(recent)
        r.setContentsMargins(24, 20, 24, 24)
        h = QLabel(S.START_RECENT)
        h.setObjectName("h2")
        r.addWidget(h)
        self.recent = QListWidget()
        self.recent.itemDoubleClicked.connect(self._open_item)
        r.addWidget(self.recent, 1)
        row = QHBoxLayout()
        open_btn = QPushButton(S.START_OPEN)
        open_btn.clicked.connect(lambda: self._open_item(self.recent.currentItem()))
        browse = QPushButton(S.START_OPEN_FOLDER)
        browse.clicked.connect(self._browse_project)
        row.addWidget(open_btn)
        row.addWidget(browse)
        row.addStretch(1)
        r.addLayout(row)
        outer.addWidget(recent, 2)

        self.setAcceptDrops(True)

    # --- drag and drop ---------------------------------------------------

    def dragEnterEvent(self, event):  # noqa: N802 - Qt API
        if dropped_files(event.mimeData(), DRAWING_SUFFIXES):
            event.acceptProposedAction()
        else:
            event.ignore()

    def dragMoveEvent(self, event):  # noqa: N802 - Qt API
        self.dragEnterEvent(event)

    def dropEvent(self, event):  # noqa: N802 - Qt API
        files = dropped_files(event.mimeData(), DRAWING_SUFFIXES)
        if files:
            event.acceptProposedAction()
            self.add_files(files)
            self.error.setText("")

    # --- files -----------------------------------------------------------

    def add_files(self, paths: list[Path]) -> None:
        for p in paths:
            if p not in self._files:
                self._files.append(p)
                self.file_list.addItem(p.name)
        if not self.name.text() and self._files:
            self.name.setText(self._files[0].stem.replace("_", " "))

    def _add_files(self) -> None:
        names, _ = QFileDialog.getOpenFileNames(self, S.START_ADD_FILES, "", S.FILE_FILTER)
        self.add_files([Path(n) for n in names])

    def _clear_files(self) -> None:
        self._files.clear()
        self.file_list.clear()

    def _submit(self) -> None:
        if not self._files:
            self.error.setText(S.START_NO_FILES)
            return
        if not self.name.text().strip():
            self.error.setText(S.START_NO_NAME)
            return
        self.error.setText("")
        self.create_requested.emit(
            self.name.text().strip(), list(self._files), self.note.toPlainText().strip()
        )

    # --- recent ----------------------------------------------------------

    def set_recent(self, paths: list[str]) -> None:
        self.recent.clear()
        for p in paths:
            project = Project(Path(p))
            if not project.exists():
                continue
            meta = project.load_meta()
            item = QListWidgetItem(f"{meta.name}    ({S.STATE_TEXT.get(meta.state, meta.state)})")
            item.setToolTip(p)
            item.setData(256, p)
            self.recent.addItem(item)

    def _open_item(self, item: QListWidgetItem | None) -> None:
        if item is not None:
            self.open_requested.emit(Path(item.data(256)))

    def _browse_project(self) -> None:
        folder = QFileDialog.getExistingDirectory(self, S.START_OPEN_FOLDER)
        if folder and Project(Path(folder)).exists():
            self.open_requested.emit(Path(folder))
