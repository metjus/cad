"""Bar at the top of the main window that offers and performs an update."""

from __future__ import annotations

import tempfile
import threading
from pathlib import Path

from PySide6.QtCore import QObject, Qt, QUrl, Signal
from PySide6.QtGui import QDesktopServices
from PySide6.QtWidgets import QFrame, QHBoxLayout, QLabel, QProgressBar, QPushButton

from drawcad.app import updater
from drawcad.ui import strings_en as S


class _Signals(QObject):
    progress = Signal(int, int)
    downloaded = Signal(object)
    patched = Signal()
    failed = Signal(str)


class UpdateBar(QFrame):
    """Hidden until offer() is called.

    install_requested(path) is emitted after a verified download; the main
    window starts the installer and quits.
    """

    later = Signal()
    skipped = Signal(str)
    install_requested = Signal(object)  # path of the full installer
    restart_requested = Signal()  # quick update applied: start the new code

    def __init__(self, current: str, parent=None):
        super().__init__(parent)
        self.setObjectName("updateBar")
        self.current = current
        self.info: updater.UpdateInfo | None = None
        self.can_start = lambda: True  # set by the main window: False while Claude works

        row = QHBoxLayout(self)
        row.setContentsMargins(16, 8, 16, 8)
        self.message = QLabel()
        self.progress = QProgressBar()
        self.progress.setMaximumWidth(220)
        self.progress.setTextVisible(False)
        self.progress.hide()
        self.notes = QPushButton(S.UPDATE_NOTES)
        self.notes.setFlat(True)
        self.update_now = QPushButton(S.UPDATE_NOW)
        self.update_now.setObjectName("primary")
        self.later_button = QPushButton(S.UPDATE_LATER)
        self.skip = QPushButton(S.UPDATE_SKIP)
        self.skip.setFlat(True)
        row.addWidget(self.message, 1)
        row.addWidget(self.progress)
        for b in (self.notes, self.skip, self.later_button, self.update_now):
            row.addWidget(b, 0, Qt.AlignmentFlag.AlignRight)

        self._signals = _Signals()
        self._signals.progress.connect(self._on_progress)
        self._signals.downloaded.connect(self._on_downloaded)
        self._signals.patched.connect(self._on_patched)
        self._signals.failed.connect(self._on_failed)
        self.notes.clicked.connect(self._open_notes)
        self.update_now.clicked.connect(self.start_update)
        self.later_button.clicked.connect(self._later)
        self.skip.clicked.connect(self._skip)
        self.hide()

    def offer(self, info: updater.UpdateInfo) -> None:
        self.info = info
        self.message.setText(S.UPDATE_AVAILABLE.format(version=info.version, current=self.current))
        self.notes.setVisible(bool(info.page_url))
        self._set_buttons(True)
        self.progress.hide()
        self.show()

    def _set_buttons(self, enabled: bool) -> None:
        for b in (self.update_now, self.later_button, self.skip):
            b.setEnabled(enabled)

    def _open_notes(self) -> None:
        if self.info and self.info.page_url:
            QDesktopServices.openUrl(QUrl(self.info.page_url))

    def _later(self) -> None:
        self.hide()
        self.later.emit()

    def _skip(self) -> None:
        if self.info:
            self.skipped.emit(self.info.version)
        self.hide()

    def start_update(self) -> None:
        if self.info is None:
            return
        if not self.can_start():
            self.message.setText(S.UPDATE_BUSY)
            return
        info = self.info
        self._set_buttons(False)
        self.progress.setRange(0, 0)
        self.progress.show()
        self.message.setText(S.UPDATE_DOWNLOADING.format(version=info.version, percent=0))
        dest = Path(tempfile.gettempdir()) / "DrawCAD-update"

        quick = self.quick_possible(info)

        def work() -> None:
            def progress(d: int, t: int) -> None:
                self._signals.progress.emit(d, t)

            try:
                if quick:  # only DrawCAD's code changed: ~1 MB, no installer
                    wheel = updater.download_patch(info, dest, progress=progress)
                    updater.apply_patch(wheel)
                    self._signals.patched.emit()
                else:
                    self._signals.downloaded.emit(updater.download(info, dest, progress=progress))
            except updater.UpdateError as exc:
                self._signals.failed.emit(str(exc))

        threading.Thread(target=work, daemon=True).start()

    def _on_progress(self, done: int, total: int) -> None:
        if total > 0 and self.info:
            self.progress.setRange(0, 1000)
            self.progress.setValue(int(1000 * min(done, total) / total))
            self.message.setText(
                S.UPDATE_DOWNLOADING.format(
                    version=self.info.version, percent=int(100 * min(done, total) / total)
                )
            )

    def _on_downloaded(self, path: Path) -> None:
        assert self.info is not None
        self.message.setText(S.UPDATE_INSTALLING.format(version=self.info.version))
        self.install_requested.emit(path)

    @staticmethod
    def quick_possible(info: updater.UpdateInfo) -> bool:
        return updater.is_installed_build() and info.quick()

    def _on_patched(self) -> None:
        assert self.info is not None
        self.message.setText(S.UPDATE_RESTARTING.format(version=self.info.version))
        self.restart_requested.emit()

    def _on_failed(self, error: str) -> None:
        self.progress.hide()
        self.message.setText(S.UPDATE_FAILED.format(error=error))
        self._set_buttons(True)
