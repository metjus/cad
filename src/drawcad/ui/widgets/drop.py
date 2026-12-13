"""Drag and drop and clipboard helpers for image and drawing files."""

from __future__ import annotations

import time
from pathlib import Path

from PySide6.QtCore import QMimeData, Qt, Signal
from PySide6.QtGui import QGuiApplication, QImage, QKeySequence, QPixmap, QShortcut
from PySide6.QtWidgets import (
    QFileDialog,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QToolButton,
    QWidget,
)

from drawcad.ui import strings_en as S

DRAWING_SUFFIXES = (".pdf", ".png", ".jpg", ".jpeg", ".webp")
IMAGE_SUFFIXES = (".png", ".jpg", ".jpeg", ".webp")


def dropped_files(mime: QMimeData, suffixes: tuple[str, ...]) -> list[Path]:
    """Local files in a drag whose suffix is one of `suffixes`."""
    if not mime.hasUrls():
        return []
    paths = []
    for url in mime.urls():
        if url.isLocalFile():
            p = Path(url.toLocalFile())
            if p.is_file() and p.suffix.lower() in suffixes:
                paths.append(p)
    return paths


class AttachmentStrip(QWidget):
    """Pictures attached to a chat request: add button, paste, drop, small previews."""

    changed = Signal()
    MAX_FILES = 6

    def __init__(self, scratch_dir_fn, parent=None):
        super().__init__(parent)
        self._scratch_dir_fn = scratch_dir_fn  # where pasted images are saved
        self._files: list[Path] = []
        self._row = QHBoxLayout(self)
        self._row.setContentsMargins(0, 0, 0, 0)
        self.add_button = QPushButton(S.CHAT_ATTACH)
        self.add_button.setToolTip(S.CHAT_ATTACH_TIP)
        self.add_button.clicked.connect(self._browse)
        self._row.addWidget(self.add_button)
        self._previews = QHBoxLayout()
        self._row.addLayout(self._previews)
        self._row.addStretch(1)

    def files(self) -> list[Path]:
        return list(self._files)

    def add(self, paths: list[Path]) -> None:
        for p in paths:
            if p not in self._files and len(self._files) < self.MAX_FILES:
                self._files.append(p)
        self._refresh()

    def clear(self) -> None:
        self._files.clear()
        self._refresh()

    def paste_from_clipboard(self) -> bool:
        """Attach an image from the clipboard (a screenshot or copied files)."""
        mime = QGuiApplication.clipboard().mimeData()
        files = dropped_files(mime, IMAGE_SUFFIXES)
        if files:
            self.add(files)
            return True
        if mime.hasImage():
            image = QImage(mime.imageData())
            if not image.isNull():
                folder = Path(self._scratch_dir_fn())
                folder.mkdir(parents=True, exist_ok=True)
                path = folder / f"pasted-{time.strftime('%Y%m%d-%H%M%S')}.png"
                image.save(str(path), "PNG")
                self.add([path])
                return True
        return False

    def _browse(self) -> None:
        names, _ = QFileDialog.getOpenFileNames(self, S.CHAT_ATTACH, "", S.IMAGE_FILTER)
        self.add([Path(n) for n in names])

    def _remove(self, path: Path) -> None:
        self._files = [p for p in self._files if p != path]
        self._refresh()

    def _refresh(self) -> None:
        while self._previews.count():
            item = self._previews.takeAt(0)
            if item.widget():
                item.widget().deleteLater()
        for p in self._files:
            box = QWidget()
            lay = QHBoxLayout(box)
            lay.setContentsMargins(0, 0, 0, 0)
            lay.setSpacing(2)
            thumb = QLabel()
            pix = QPixmap(str(p))
            if not pix.isNull():
                thumb.setPixmap(pix.scaled(40, 40, Qt.KeepAspectRatio, Qt.SmoothTransformation))
            else:
                thumb.setText(p.name)
            thumb.setToolTip(str(p))
            remove = QToolButton()
            remove.setText("x")
            remove.setToolTip(S.CHAT_ATTACH_REMOVE)
            remove.clicked.connect(lambda _=False, path=p: self._remove(path))
            lay.addWidget(thumb)
            lay.addWidget(remove)
            self._previews.addWidget(box)
        self.changed.emit()


def install_paste_shortcut(widget: QWidget, strip: AttachmentStrip) -> None:
    """Ctrl+V in `widget` attaches a clipboard image; plain text pastes as usual."""

    def paste():
        if not strip.paste_from_clipboard() and hasattr(widget, "paste"):
            widget.paste()

    shortcut = QShortcut(QKeySequence.Paste, widget)
    shortcut.setContext(Qt.WidgetShortcut)
    shortcut.activated.connect(paste)


class DropGroupBox(QGroupBox):
    """A group box that accepts dropped files with the given suffixes."""

    files_dropped = Signal(list)

    def __init__(self, title: str, suffixes: tuple[str, ...], parent=None):
        super().__init__(title, parent)
        self._suffixes = suffixes
        self.setAcceptDrops(True)

    def dragEnterEvent(self, event):  # noqa: N802 - Qt API
        if dropped_files(event.mimeData(), self._suffixes):
            event.acceptProposedAction()
        else:
            event.ignore()

    def dragMoveEvent(self, event):  # noqa: N802 - Qt API
        self.dragEnterEvent(event)

    def dropEvent(self, event):  # noqa: N802 - Qt API
        files = dropped_files(event.mimeData(), self._suffixes)
        if files:
            event.acceptProposedAction()
            self.files_dropped.emit(files)
