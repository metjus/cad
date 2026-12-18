"""Start screen: a new project from a drawing or a photo, and the recent projects."""

from __future__ import annotations

from pathlib import Path

from PySide6.QtCore import Qt, Signal
from PySide6.QtWidgets import (
    QButtonGroup,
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
from drawcad.ui.widgets.brand import BlueprintBackground
from drawcad.ui.widgets.drop import DRAWING_SUFFIXES, IMAGE_SUFFIXES, dropped_files


class DropZone(QFrame):
    """The big dashed area: click to choose files, or drop them."""

    clicked = Signal()

    def __init__(self, parent=None):
        super().__init__(parent)
        self.setObjectName("dropZone")
        self.setCursor(Qt.CursorShape.PointingHandCursor)
        self.setMinimumHeight(150)
        col = QVBoxLayout(self)
        col.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.title = QLabel(S.START_DROP_TITLE)
        self.title.setObjectName("h2")
        self.title.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.sub = QLabel(S.START_DROP_SUB)
        self.sub.setObjectName("muted")
        self.sub.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.files = QLabel("")
        self.files.setObjectName("ok")
        self.files.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.files.setWordWrap(True)
        col.addWidget(self.title)
        col.addWidget(self.sub)
        col.addWidget(self.files)

    def set_active(self, on: bool) -> None:
        self.setProperty("active", "true" if on else "false")
        self.style().unpolish(self)
        self.style().polish(self)

    def mousePressEvent(self, event):  # noqa: N802 - Qt API
        self.clicked.emit()
        super().mousePressEvent(event)


class StartScreen(BlueprintBackground):
    create_requested = Signal(str, list, str)  # name, files, note
    open_requested = Signal(Path)

    def __init__(self, parent=None):
        super().__init__(parent)
        self._files: list[Path] = []
        outer = QHBoxLayout(self)
        outer.setContentsMargins(56, 40, 56, 40)
        outer.setSpacing(40)

        # --- left: the pitch and the new project -----------------------------
        left = QVBoxLayout()
        left.setSpacing(10)
        eyebrow = QLabel("DRAWING  →  PARAMETRIC 3D  →  VERIFIED")
        eyebrow.setObjectName("eyebrow")
        left.addWidget(eyebrow)
        hero1 = QLabel(S.START_HERO_1)
        hero1.setObjectName("hero")
        hero2 = QLabel(S.START_HERO_2)
        hero2.setObjectName("heroAccent")
        left.addWidget(hero1)
        left.addWidget(hero2)
        sub = QLabel(S.START_HERO_SUB)
        sub.setObjectName("muted")
        sub.setWordWrap(True)
        sub.setMaximumWidth(620)
        left.addWidget(sub)
        left.addSpacing(14)

        form = QFrame()
        form.setObjectName("card")
        f = QVBoxLayout(form)
        f.setContentsMargins(22, 18, 22, 20)
        f.setSpacing(10)

        mode_row = QHBoxLayout()
        title = QLabel(S.START_TITLE)
        title.setObjectName("h2")
        mode_row.addWidget(title)
        mode_row.addStretch(1)
        self.mode_drawing = QRadioButton(S.START_MODE_DRAWING_SHORT)
        self.mode_drawing.setToolTip(S.START_MODE_DRAWING)
        self.mode_drawing.setChecked(True)
        self.mode_photo = QRadioButton(S.START_MODE_PHOTO_SHORT)
        self.mode_photo.setToolTip(S.START_MODE_PHOTO)
        group = QButtonGroup(self)
        group.addButton(self.mode_drawing)
        group.addButton(self.mode_photo)
        self.mode_photo.toggled.connect(self._on_mode)
        mode_row.addWidget(self.mode_drawing)
        mode_row.addWidget(self.mode_photo)
        f.addLayout(mode_row)

        self.drop = DropZone()
        self.drop.clicked.connect(self._add_files)
        f.addWidget(self.drop)
        self.file_list = QListWidget()  # kept for tests and keyboard users; hidden
        self.file_list.hide()
        clear_row = QHBoxLayout()
        clear_row.addStretch(1)
        self.clear_button = QPushButton(S.START_CLEAR_FILES)
        self.clear_button.setObjectName("ghost")
        self.clear_button.clicked.connect(self._clear_files)
        self.clear_button.hide()
        clear_row.addWidget(self.clear_button)
        f.addLayout(clear_row)

        grid = QHBoxLayout()
        name_col = QVBoxLayout()
        name_col.addWidget(QLabel(S.START_NAME))
        self.name = QLineEdit()
        name_col.addWidget(self.name)
        grid.addLayout(name_col, 1)
        self.known_col = QWidget()
        kc = QVBoxLayout(self.known_col)
        kc.setContentsMargins(0, 0, 0, 0)
        kc.addWidget(QLabel(S.START_KNOWN))
        self.known = QLineEdit()
        self.known.setPlaceholderText(S.START_KNOWN_HINT)
        kc.addWidget(self.known)
        self.known_col.hide()
        grid.addWidget(self.known_col, 1)
        f.addLayout(grid)

        f.addWidget(QLabel(S.START_NOTE))
        self.note = QPlainTextEdit()
        self.note.setPlaceholderText(S.START_NOTE_HINT)
        self.note.setMaximumHeight(64)
        f.addWidget(self.note)

        bottom = QHBoxLayout()
        self.error = QLabel("")
        self.error.setObjectName("error")
        bottom.addWidget(self.error, 1)
        self.begin = QPushButton(S.START_BEGIN)
        self.begin.setObjectName("primary")
        self.begin.setProperty("class", "big")
        self.begin.setMinimumHeight(40)
        self.begin.clicked.connect(self._submit)
        bottom.addWidget(self.begin)
        f.addLayout(bottom)
        left.addWidget(form)

        steps = QHBoxLayout()
        steps.setSpacing(6)
        for i, label in enumerate(S.START_STEPS):
            if i:
                arrow = QLabel("›")
                arrow.setObjectName("chipArrow")
                steps.addWidget(arrow)
            chip = QLabel(f"{i + 1}  {label}")
            chip.setObjectName("chip")
            steps.addWidget(chip)
        steps.addStretch(1)
        left.addSpacing(6)
        left.addLayout(steps)
        left.addStretch(1)
        outer.addLayout(left, 3)

        # --- right: recent projects --------------------------------------------
        recent = QFrame()
        recent.setObjectName("card")
        r = QVBoxLayout(recent)
        r.setContentsMargins(20, 18, 20, 20)
        h = QLabel(S.START_RECENT)
        h.setObjectName("h2")
        r.addWidget(h)
        self.recent = QListWidget()
        self.recent.itemDoubleClicked.connect(self._open_item)
        r.addWidget(self.recent, 1)
        self.no_recent = QLabel(S.START_NO_RECENT)
        self.no_recent.setObjectName("muted")
        self.no_recent.setAlignment(Qt.AlignmentFlag.AlignCenter)
        r.addWidget(self.no_recent)
        row = QHBoxLayout()
        open_btn = QPushButton(S.START_OPEN)
        open_btn.clicked.connect(lambda: self._open_item(self.recent.currentItem()))
        browse = QPushButton(S.START_OPEN_FOLDER)
        browse.setObjectName("ghost")
        browse.clicked.connect(self._browse_project)
        row.addWidget(open_btn)
        row.addWidget(browse)
        row.addStretch(1)
        r.addLayout(row)
        outer.addWidget(recent, 2)

        self.setAcceptDrops(True)

    # --- mode --------------------------------------------------------------

    def mode(self) -> str:
        return "photo" if self.mode_photo.isChecked() else "drawing"

    def known_dimension(self) -> str:
        return self.known.text().strip() if self.mode() == "photo" else ""

    def _suffixes(self) -> tuple[str, ...]:
        return IMAGE_SUFFIXES if self.mode() == "photo" else DRAWING_SUFFIXES

    def _on_mode(self, photo: bool) -> None:
        self.known_col.setVisible(photo)
        self.drop.title.setText(S.START_PHOTO_DROP_TITLE if photo else S.START_DROP_TITLE)
        self.drop.sub.setText(S.START_PHOTO_DROP_SUB if photo else S.START_DROP_SUB)
        if photo:  # a PDF is no photo
            keep = [p for p in self._files if p.suffix.lower() in IMAGE_SUFFIXES]
            if len(keep) != len(self._files):
                self._clear_files()
                self.add_files(keep)

    # --- drag and drop ---------------------------------------------------

    def dragEnterEvent(self, event):  # noqa: N802 - Qt API
        if dropped_files(event.mimeData(), self._suffixes()):
            event.acceptProposedAction()
            self.drop.set_active(True)
        else:
            event.ignore()

    def dragMoveEvent(self, event):  # noqa: N802 - Qt API
        if dropped_files(event.mimeData(), self._suffixes()):
            event.acceptProposedAction()
        else:
            event.ignore()

    def dragLeaveEvent(self, event):  # noqa: N802 - Qt API
        self.drop.set_active(False)

    def dropEvent(self, event):  # noqa: N802 - Qt API
        self.drop.set_active(False)
        files = dropped_files(event.mimeData(), self._suffixes())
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
        self._show_files()

    def _show_files(self) -> None:
        names = [p.name for p in self._files]
        text = ", ".join(names[:4]) + (f" and {len(names) - 4} more" if len(names) > 4 else "")
        self.drop.files.setText(text)
        self.clear_button.setVisible(bool(names))

    def _add_files(self) -> None:
        filt = S.START_PHOTO_FILTER if self.mode() == "photo" else S.FILE_FILTER
        names, _ = QFileDialog.getOpenFileNames(self, S.START_ADD_FILES, "", filt)
        self.add_files([Path(n) for n in names])

    def _clear_files(self) -> None:
        self._files.clear()
        self.file_list.clear()
        self._show_files()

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
            state = S.STATE_TEXT.get(meta.state, meta.state)
            item = QListWidgetItem(f"{meta.name}\n{state}   ·   {meta.created[:10]}")
            item.setToolTip(p)
            item.setData(256, p)
            self.recent.addItem(item)
        self.no_recent.setVisible(self.recent.count() == 0)

    def _open_item(self, item: QListWidgetItem | None) -> None:
        if item is not None:
            self.open_requested.emit(Path(item.data(256)))

    def _browse_project(self) -> None:
        folder = QFileDialog.getExistingDirectory(self, S.START_OPEN_FOLDER)
        if folder and Project(Path(folder)).exists():
            self.open_requested.emit(Path(folder))
