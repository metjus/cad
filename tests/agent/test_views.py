"""draw_views, render_views and report_review (the tools of phase 2)."""

import json

import pytest

from drawcad.agent_tools.tools import ProjectTools, ToolFailure, ToolOutput
from drawcad.core.project import Project

pymupdf = pytest.importorskip("pymupdf")

SCALE = 5.0  # px per mm in the synthetic drawing
ORIGIN = (100, 100)


def _top_view_drawing(path):
    """A minimal drawing of the bracket's top view: outline, two holes, pocket."""
    doc = pymupdf.open()
    page = doc.new_page(width=900, height=500)
    page.draw_rect(page.rect, color=None, fill=(1, 1, 1))

    def pt(x, y):  # model mm (top view: X right, Y up) -> page px
        return pymupdf.Point(ORIGIN[0] + x * SCALE, ORIGIN[1] + (40 - y) * SCALE)

    page.draw_rect(pymupdf.Rect(pt(0, 40), pt(120, 0)), color=(0, 0, 0), width=1.5)
    page.draw_rect(pymupdf.Rect(pt(45, 30), pt(75, 10)), color=(0, 0, 0), width=1.5)
    for x in (15, 105):
        page.draw_circle(pt(x, 20), 3.3 * SCALE, color=(0, 0, 0), width=1.5)
    page.insert_text((150, 400), "120", fontsize=14)  # a dimension text outside the region
    page.get_pixmap(alpha=False).save(str(path))
    doc.close()


@pytest.fixture
def built(tmp_path, bracket_dir):
    project = Project.create(tmp_path, "views", inputs=[])
    page = project.input_pages / "page-01.png"
    page.parent.mkdir(parents=True, exist_ok=True)
    _top_view_drawing(page)
    analysis = json.loads((bracket_dir / "analysis.json").read_text(encoding="utf-8"))
    # a loose region, as Claude often marks it: dimensions and text included
    region = [
        ORIGIN[0] - 60,
        ORIGIN[1] - 45,
        ORIGIN[0] + 120 * SCALE + 70,
        ORIGIN[1] + 40 * SCALE + 110,
    ]
    analysis["views"].append(
        {"id": "V2", "source": "input/pages/page-01.png", "type": "top", "region": region}
    )
    ProjectTools(project, "analysis").write_analysis(analysis)
    tools = ProjectTools(project, "model")
    tools.write_model((bracket_dir / "model.py").read_text(encoding="utf-8"), "all")
    return project, tools, analysis


def test_draw_views_overlays_the_drawing(built):
    project, tools, _ = built
    out = tools.draw_views(["V2", "front"])
    assert isinstance(out, ToolOutput) and len(out.images) == 2
    assert all(p.exists() and p.stat().st_size > 1000 for p in out.images)
    assert "V2 (top): model outline 120.000 x 40.000 mm" in out.text
    import re

    scale = float(re.search(r"aligned on the drawing at ([\d.]+) mm/px", out.text)[1])
    assert scale == pytest.approx(1 / SCALE, rel=0.01) and "WARNING" not in out.text
    assert out.images[0].name == "V2-overlay.png"
    assert "front: model outline 120.000 x 10.000 mm" in out.text


def test_draw_views_warns_when_the_model_differs(built, bracket_dir):
    project, tools, _ = built
    source = (bracket_dir / "model.py").read_text(encoding="utf-8")
    tools.write_model(source.replace("Box(30, 20,", "Box(50, 34,"), "bigger pocket")
    out = tools.draw_views(["V2"])
    assert "WARNING: large parts of the model do not match" in out.text


def test_alignment_finds_scale_and_position(tmp_path):
    from drawcad.cad.align import fit_view, load_ink

    page = tmp_path / "d.png"
    _top_view_drawing(page)
    outline = [[(0, 0), (120, 0), (120, 40), (0, 40), (0, 0)]]
    fit = fit_view(outline, (0, 0, 120, 40), load_ink(page), (40, 40, 800, 420))
    assert fit.k == pytest.approx(SCALE, rel=0.01)
    assert fit.ox == pytest.approx(ORIGIN[0], abs=1.5)
    assert fit.oy == pytest.approx(ORIGIN[1], abs=1.5)
    assert fit.coverage > 0.95


def test_draw_views_rejects_unknown_views(built):
    _, tools, _ = built
    with pytest.raises(ToolFailure, match="unknown view 'side'"):
        tools.draw_views(["side"])


def test_render_views_and_review(built):
    project, tools, _ = built
    try:
        out = tools.render_views(["iso"])
    except ToolFailure as exc:  # no OpenGL on this machine
        pytest.skip(str(exc))
    assert out.images[0].exists()

    review = ProjectTools(project, "review")
    assert "model_file" not in json.loads(review.get_context())
    with pytest.raises(ToolFailure, match="severity"):
        review.report_review("bad", [{"severity": "fatal", "description": "x"}])
    text = review.report_review(
        "Pocket is 2 mm too far left.",
        [{"severity": "error", "view": "V2", "description": "pocket shifted"}],
    )
    assert "1 errors" in text
    saved = json.loads((project.versions_dir / "0002" / "review.json").read_text("utf-8"))
    assert saved["ok"] is False and saved["findings"][0]["view"] == "V2"


def test_zoom_drawing(built):
    project, tools, _ = built
    out = tools.zoom_drawing("input/pages/page-01.png", [100, 100, 300, 200])
    assert "shown at 4.00x" in out.text and out.images[0].exists()
    import pymupdf

    pix = pymupdf.Pixmap(str(out.images[0]))
    assert (pix.width, pix.height) == (800, 400)
    with pytest.raises(ToolFailure, match="input pages"):
        tools.zoom_drawing(str(project.root / "project.json"), [0, 0, 10, 10])
    with pytest.raises(ToolFailure, match="outside the image"):
        tools.zoom_drawing("page-01.png", [5000, 5000, 6000, 6000])
