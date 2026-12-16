"""Check a redrawn (transcribed) drawing next to the enhanced original.

Every uncertain reading must be confirmed, corrected or marked unreadable by the user
before the analysis may use the transcription. Nothing is filled in automatically.
"""

from __future__ import annotations

import shutil
import tempfile
from pathlib import Path

from PySide6.QtCore import QRectF, Qt
from PySide6.QtGui import QBrush, QColor, QPainter, QPen, QPixmap
from PySide6.QtWidgets import (
    QAbstractItemView,
    QCheckBox,
    QComboBox,
    QDialog,
    QFileDialog,
    QGraphicsScene,
    QGraphicsView,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QMessageBox,
    QPushButton,
    QSplitter,
    QTableWidget,
    QTableWidgetItem,
    QVBoxLayout,
    QWidget,
)

from drawcad.core.project import Project
from drawcad.core.transcription import Transcription, render_redrawn
from drawcad.ui import strings_en as S

COL_ID, COL_KIND, COL_TEXT, COL_OK, COL_UNREADABLE, COL_NOTE = range(6)


class _ImageView(QGraphicsView):
    """Image with wheel zoom; a partner view follows its zoom and scrolling."""

    def __init__(self, parent=None):
        super().__init__(parent)
        self.setScene(QGraphicsScene(self))
        self.setRenderHint(QPainter.RenderHint.SmoothPixmapTransform)
        self.setDragMode(QGraphicsView.DragMode.ScrollHandDrag)
        self.setTransformationAnchor(QGraphicsView.ViewportAnchor.AnchorUnderMouse)
        self._pixmap_item = None
        self._marker = None
        self.partner: _ImageView | None = None
        self._syncing = False
        self.horizontalScrollBar().valueChanged.connect(self._sync)
        self.verticalScrollBar().valueChanged.connect(self._sync)

    def set_image(self, path: Path, keep_view: bool = False) -> None:
        pix = QPixmap(str(path))
        transform, h, v = self.transform(), self.horizontalScrollBar().value(), None
        v = self.verticalScrollBar().value()
        self.scene().clear()
        self._marker = None
        self._pixmap_item = self.scene().addPixmap(pix)
        self.scene().setSceneRect(QRectF(pix.rect()))
        if keep_view:
            self.setTransform(transform)
            self.horizontalScrollBar().setValue(h)
            self.verticalScrollBar().setValue(v)
        else:
            self.fitInView(self.scene().sceneRect(), Qt.AspectRatioMode.KeepAspectRatio)

    def show_region(self, region: tuple[int, int, int, int]) -> None:
        x0, y0, x1, y1 = region
        rect = QRectF(x0, y0, x1 - x0, y1 - y0)
        if self._marker is not None:
            self.scene().removeItem(self._marker)
        pen = QPen(QColor("#e8a317"))
        pen.setWidthF(max(2.0, rect.height() / 10))
        self._marker = self.scene().addRect(
            rect.adjusted(-6, -6, 6, 6), pen, QBrush(Qt.BrushStyle.NoBrush)
        )
        view = rect.adjusted(
            -rect.width() * 3, -rect.height() * 6, rect.width() * 3, rect.height() * 6
        )
        self.fitInView(view, Qt.AspectRatioMode.KeepAspectRatio)
        if self.partner is not None:
            self.partner.setTransform(self.transform())
            self.partner.centerOn(rect.center())

    def wheelEvent(self, event):  # noqa: N802 - Qt API
        factor = 1.25 if event.angleDelta().y() > 0 else 0.8
        self.scale(factor, factor)
        if self.partner is not None:
            self.partner.setTransform(self.transform())
        self._sync()

    def _sync(self) -> None:
        if self.partner is None or self._syncing:
            return
        self.partner._syncing = True
        self.partner.horizontalScrollBar().setValue(self.horizontalScrollBar().value())
        self.partner.verticalScrollBar().setValue(self.verticalScrollBar().value())
        self.partner._syncing = False


class RedrawDialog(QDialog):
    """Result: accepted with `transcription` set, or rejected."""

    def __init__(self, project: Project, transcription: Transcription, parent=None):
        super().__init__(parent)
        self.setWindowTitle(S.REDRAW_TITLE)
        self.resize(1400, 900)
        self.project = project
        self.transcription = transcription.model_copy(deep=True)
        self._pages = project.input_images()
        self._tmp = Path(tempfile.mkdtemp(prefix="drawcad-redraw-"))

        col = QVBoxLayout(self)
        intro = QLabel(S.REDRAW_INTRO)
        intro.setWordWrap(True)
        col.addWidget(intro)

        top = QHBoxLayout()
        top.addWidget(QLabel(S.REDRAW_PAGE))
        self.page_box = QComboBox()
        self.page_box.addItems([p.name for p in self._pages])
        self.page_box.currentIndexChanged.connect(lambda _: self._show_page())
        top.addWidget(self.page_box)
        top.addStretch(1)
        self.status = QLabel("")
        top.addWidget(self.status)
        col.addLayout(top)

        split = QSplitter(Qt.Orientation.Vertical)
        images = QSplitter(Qt.Orientation.Horizontal)
        self.original = _ImageView()
        self.redrawn = _ImageView()
        self.original.partner = self.redrawn
        self.redrawn.partner = self.original
        for title, view in ((S.REDRAW_ORIGINAL, self.original), (S.REDRAW_CLEAN, self.redrawn)):
            box = QWidget()
            b = QVBoxLayout(box)
            b.setContentsMargins(0, 0, 0, 0)
            b.addWidget(QLabel(title))
            b.addWidget(view, 1)
            images.addWidget(box)
        images.setSizes([700, 700])
        split.addWidget(images)

        self.table = QTableWidget(0, 6)
        self.table.setHorizontalHeaderLabels(S.REDRAW_COLUMNS)
        self.table.setSelectionBehavior(QAbstractItemView.SelectionBehavior.SelectRows)
        self.table.verticalHeader().setVisible(False)
        header = self.table.horizontalHeader()
        header.setSectionResizeMode(COL_NOTE, QHeaderView.ResizeMode.Stretch)
        header.setSectionResizeMode(COL_TEXT, QHeaderView.ResizeMode.Interactive)
        self.table.setColumnWidth(COL_TEXT, 220)
        self.table.currentCellChanged.connect(lambda row, *_: self._focus_row(row))
        split.addWidget(self.table)
        split.setSizes([600, 260])
        col.addWidget(split, 1)

        buttons = QHBoxLayout()
        self.only_open = QCheckBox(S.REDRAW_ONLY_OPEN)
        self.only_open.setChecked(True)
        self.only_open.toggled.connect(lambda _: self._fill_table())
        buttons.addWidget(self.only_open)
        buttons.addStretch(1)
        update = QPushButton(S.REDRAW_UPDATE)
        update.clicked.connect(self._update_preview)
        save = QPushButton(S.REDRAW_SAVE)
        save.clicked.connect(self._save_as)
        cancel = QPushButton(S.CANCEL)
        cancel.clicked.connect(self.reject)
        self.accept_button = QPushButton(S.REDRAW_CONTINUE)
        self.accept_button.setObjectName("primary")
        self.accept_button.clicked.connect(self._accept)
        for b in (update, save, cancel, self.accept_button):
            buttons.addWidget(b)
        col.addLayout(buttons)

        self._rows: list[str] = []
        self._fill_table()
        self._show_page()

    # --- table -----------------------------------------------------------

    def _item(self, item_id: str):
        return next(i for i in self.transcription.items if i.id == item_id)

    def _fill_table(self) -> None:
        self._read_table()
        items = self.transcription.items
        if self.only_open.isChecked():
            items = [i for i in items if not i.certain]
        items = sorted(items, key=lambda i: (i.certain, int(i.id[1:])))
        self.table.blockSignals(True)
        self.table.setRowCount(len(items))
        self._rows = [i.id for i in items]
        for row, item in enumerate(items):
            self.table.setItem(row, COL_ID, _ro(item.id))
            self.table.setItem(row, COL_KIND, _ro(item.kind.replace("_", " ")))
            combo = QComboBox()
            combo.setEditable(True)
            combo.addItems([item.text, *[a for a in item.alternatives if a != item.text]])
            combo.setCurrentText(item.text)
            self.table.setCellWidget(row, COL_TEXT, combo)
            ok = QCheckBox()
            ok.setChecked(item.certain or item.confirmed_by_user)
            ok.setEnabled(not item.certain)
            ok.setToolTip(S.REDRAW_OK_TIP)
            self.table.setCellWidget(row, COL_OK, _centered(ok))
            bad = QCheckBox()
            bad.setChecked(item.unreadable)
            bad.setToolTip(S.REDRAW_UNREADABLE_TIP)
            self.table.setCellWidget(row, COL_UNREADABLE, _centered(bad))
            note = item.comment or (S.REDRAW_CERTAIN if item.certain else "")
            self.table.setItem(row, COL_NOTE, _ro(note))
            if not item.certain:
                for c in (COL_ID, COL_KIND, COL_NOTE):
                    self.table.item(row, c).setForeground(QColor("#f87171"))
        self.table.blockSignals(False)
        self._update_status()

    def _read_table(self) -> None:
        """Copy the user's choices from the table into the transcription."""
        for row, item_id in enumerate(getattr(self, "_rows", [])):
            item = self._item(item_id)
            combo = self.table.cellWidget(row, COL_TEXT)
            ok = self.table.cellWidget(row, COL_OK).findChild(QCheckBox)
            bad = self.table.cellWidget(row, COL_UNREADABLE).findChild(QCheckBox)
            text = combo.currentText().strip()
            if text and text != item.text:
                item.text = text
                if item.certain:  # the user corrected a reading Claude was sure of
                    item.certain = False
                    item.comment = item.comment or "corrected by the user"
                    item.confirmed_by_user = True
            if not item.certain:
                item.confirmed_by_user = ok.isChecked() and not bad.isChecked()
            item.unreadable = bad.isChecked()

    def _update_status(self) -> None:
        open_items = self.transcription.open_items()
        if open_items:
            self.status.setText(S.REDRAW_OPEN.format(n=len(open_items)))
        else:
            self.status.setText(S.REDRAW_ALL_DONE)

    def _focus_row(self, row: int) -> None:
        if 0 <= row < len(self._rows):
            item = self._item(self._rows[row])
            if self.page_box.currentText() != item.page:
                self.page_box.setCurrentText(item.page)
            self.original.show_region(item.region)

    # --- pages -----------------------------------------------------------

    def _current_page(self) -> Path | None:
        i = self.page_box.currentIndex()
        return self._pages[i] if 0 <= i < len(self._pages) else None

    def _render(self, page: Path) -> Path:
        return render_redrawn(
            page, self.transcription.for_page(page.name), self._tmp / f"{page.stem}.png"
        )

    def _show_page(self, keep_view: bool = False) -> None:
        page = self._current_page()
        if page is None:
            return
        self.original.set_image(page, keep_view)
        self.redrawn.set_image(self._render(page), keep_view)

    def _update_preview(self) -> None:
        self._read_table()
        self._update_status()
        self._show_page(keep_view=True)

    # --- results -----------------------------------------------------------

    def _save_as(self) -> None:
        self._read_table()
        default = str(self.project.root / f"{self.project.root.name}-redrawn.pdf")
        name, _ = QFileDialog.getSaveFileName(self, S.REDRAW_SAVE, default, S.REDRAW_SAVE_FILTER)
        if not name:
            return
        rendered = [self._render(p) for p in self._pages]
        save_pages(rendered, Path(name))
        QMessageBox.information(self, S.APP_NAME, S.REDRAW_SAVED.format(path=name))

    def _accept(self) -> None:
        self._read_table()
        open_items = self.transcription.open_items()
        if open_items:
            self._update_status()
            QMessageBox.warning(
                self,
                S.APP_NAME,
                S.REDRAW_NOT_DONE.format(ids=", ".join(i.id for i in open_items)),
            )
            return
        self.accept()

    def done(self, result: int) -> None:
        shutil.rmtree(self._tmp, ignore_errors=True)
        super().done(result)


def save_pages(pages: list[Path], target: Path) -> Path:
    """PNG for one page (or the first page when PNG is chosen), PDF with every page."""
    import pymupdf

    target.parent.mkdir(parents=True, exist_ok=True)
    if target.suffix.lower() == ".png":
        shutil.copy2(pages[0], target)
        return target
    doc = pymupdf.open()
    for p in pages:
        pix = pymupdf.Pixmap(str(p))
        page = doc.new_page(width=pix.width * 72 / 300, height=pix.height * 72 / 300)
        page.insert_image(page.rect, filename=str(p))
    doc.save(str(target.with_suffix(".pdf")))
    doc.close()
    return target.with_suffix(".pdf")


def _ro(text: str) -> QTableWidgetItem:
    item = QTableWidgetItem(text)
    item.setFlags(item.flags() & ~Qt.ItemFlag.ItemIsEditable)
    return item


def _centered(widget: QWidget) -> QWidget:
    host = QWidget()
    lay = QHBoxLayout(host)
    lay.setContentsMargins(0, 0, 0, 0)
    lay.setAlignment(Qt.AlignmentFlag.AlignCenter)
    lay.addWidget(widget)
    return host
