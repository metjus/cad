import pytest

pytest.importorskip("PySide6")
pymupdf = pytest.importorskip("pymupdf")

from PySide6.QtCore import QMimeData, QUrl  # noqa: E402
from PySide6.QtWidgets import QApplication, QCheckBox  # noqa: E402

from drawcad.core.project import Project  # noqa: E402
from drawcad.core.transcription import Transcription  # noqa: E402
from drawcad.ui.widgets.drop import (  # noqa: E402
    DRAWING_SUFFIXES,
    IMAGE_SUFFIXES,
    AttachmentStrip,
    dropped_files,
)


@pytest.fixture(scope="module")
def app():
    return QApplication.instance() or QApplication([])


def _png(path):
    doc = pymupdf.open()
    page = doc.new_page(width=300, height=200)
    page.insert_text((50, 100), "42.0", fontsize=20)
    page.get_pixmap(dpi=100).save(str(path))
    return path


def test_dropped_files_are_filtered(app, tmp_path):
    pdf, png, txt = tmp_path / "a.PDF", _png(tmp_path / "b.png"), tmp_path / "c.txt"
    pdf.write_bytes(b"%PDF")
    txt.write_text("x")
    mime = QMimeData()
    mime.setUrls([QUrl.fromLocalFile(str(p)) for p in (pdf, png, txt)])
    assert dropped_files(mime, DRAWING_SUFFIXES) == [pdf, png]
    assert dropped_files(mime, IMAGE_SUFFIXES) == [png]


def test_start_screen_accepts_dropped_drawings(app, tmp_path):
    from drawcad.ui.screens.start import StartScreen

    screen = StartScreen()
    assert screen.acceptDrops()
    screen.add_files([_png(tmp_path / "flange_drawing.png")])
    assert screen.file_list.count() == 1 and screen.name.text() == "flange drawing"


def test_attachment_strip(app, tmp_path):
    strip = AttachmentStrip(lambda: tmp_path / "pasted")
    a, b = _png(tmp_path / "a.png"), _png(tmp_path / "b.png")
    strip.add([a, b, a])
    assert strip.files() == [a, b]
    strip._remove(a)
    assert strip.files() == [b]
    strip.clear()
    assert strip.files() == []


def test_redraw_dialog_requires_a_decision_for_unclear_items(app, tmp_path):
    from drawcad.ui.widgets.redraw_dialog import COL_OK, COL_TEXT, RedrawDialog, save_pages

    src = _png(tmp_path / "d.png")
    project = Project.create(tmp_path, "r", inputs=[src])
    from drawcad.core.inputs import prepare_inputs

    (page,) = prepare_inputs(project)
    t = Transcription.model_validate(
        {
            "items": [
                {"id": "T1", "page": page.name, "region": [60, 110, 130, 140],
                 "kind": "dimension", "text": "42.0", "certain": False,
                 "alternatives": ["42.8"], "comment": "0 or 8"},
            ]
        }
    )  # fmt: skip
    dialog = RedrawDialog(project, t)
    assert dialog.table.rowCount() == 1
    assert "1 item(s)" in dialog.status.text()
    dialog.table.cellWidget(0, COL_TEXT).setCurrentText("42.8")
    dialog.table.cellWidget(0, COL_OK).findChild(QCheckBox).setChecked(True)
    dialog._update_preview()
    assert dialog.status.text() == "All items are checked"
    dialog._accept()
    item = dialog.transcription.items[0]
    assert item.text == "42.8" and item.confirmed_by_user
    out = save_pages([dialog._render(page)], tmp_path / "out.pdf")
    assert pymupdf.open(str(out)).page_count == 1
