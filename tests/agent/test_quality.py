import pytest

from drawcad.agent_tools.tools import ProjectTools, ToolFailure
from drawcad.core.project import Project
from drawcad.core.quality import assess_inputs, enhance_image

pymupdf = pytest.importorskip("pymupdf")


def _page():
    doc = pymupdf.open()
    page = doc.new_page(width=842, height=595)
    page.draw_rect(pymupdf.Rect(100, 100, 400, 300), width=1)
    page.insert_text((450, 120), "R2.5  42.0", fontsize=8)
    return doc, page


def test_low_resolution_and_blur_are_detected(tmp_path):
    doc, page = _page()
    good, small = tmp_path / "good.png", tmp_path / "small.png"
    page.get_pixmap(dpi=300).save(str(good))
    page.get_pixmap(dpi=100).save(str(small))
    assert assess_inputs([good]) == []
    problems = [str(p) for p in assess_inputs([small])]
    assert problems == ["small.png: low resolution (1170 x 827 px)"]


def test_scanned_pdf_is_checked_by_effective_dpi(tmp_path):
    doc, page = _page()
    vector = tmp_path / "vector.pdf"
    doc.save(str(vector))
    assert assess_inputs([vector]) == []  # vector drawing: sharp at any zoom

    scan_png = tmp_path / "scan.png"
    page.get_pixmap(dpi=90).save(str(scan_png))
    scan = pymupdf.open()
    p = scan.new_page(width=842, height=595)
    p.insert_image(p.rect, filename=str(scan_png))
    scan_pdf = tmp_path / "scan.pdf"
    scan.save(str(scan_pdf))
    (problem,) = assess_inputs([scan_pdf])
    assert problem.file == "scan.pdf page 1" and "90 dpi" in problem.detail


def test_enhance_only_enlarges_and_sharpens(tmp_path):
    doc, page = _page()
    small = tmp_path / "small.png"
    page.get_pixmap(dpi=100).save(str(small))
    w, h = enhance_image(small, tmp_path / "big.png")
    assert (w, h) == (3200, round(827 * 3200 / 1170))
    assert assess_inputs([tmp_path / "big.png"]) == []


def test_write_transcription_validates_and_draws_pages(tmp_path):
    doc, page = _page()
    src = tmp_path / "d.png"
    page.get_pixmap(dpi=150).save(str(src))
    project = Project.create(tmp_path, "t", inputs=[src])
    from drawcad.core.inputs import prepare_inputs

    (img,) = prepare_inputs(project)
    tools = ProjectTools(project, "transcribe")
    assert set(tools.available()) == {"get_context", "zoom_drawing", "write_transcription"}
    item = {
        "id": "T1",
        "page": img.name,
        "region": [930, 225, 1000, 255],
        "kind": "dimension",
        "text": "R2.5",
        "certain": False,
    }
    with pytest.raises(ToolFailure, match=r"items\[T1\].*needs a comment"):
        tools.write_transcription([item])
    with pytest.raises(ToolFailure, match="page must be one of"):
        tools.write_transcription([{**item, "page": "other.png", "comment": "faint"}])
    out = tools.write_transcription([{**item, "comment": "the 5 is faint"}])
    assert "1 uncertain (T1)" in out.text
    assert out.images == [project.redrawn_dir / f"{img.stem}.png"]
    assert out.images[0].exists()
