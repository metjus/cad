"""Every export is read back and checked; healing; 3D print check; geometry warnings."""

import shutil

import numpy as np
import pytest
from build123d import Align, Box, BuildPart, Cylinder, Hole, Locations, Mode

from drawcad.cad.printability import check_printability, describe
from drawcad.cad.runner import BuildRequest, run_build
from drawcad.cad.validity import check_validity, heal
from drawcad.export import mesh as meshes
from drawcad.export.exporters import FORMATS, ExportError, export_checked


def _bracket():
    with BuildPart() as p:
        Box(120, 40, 10, align=(Align.MIN, Align.MIN, Align.MIN))
        with Locations((15, 20, 10), (105, 20, 10)):
            Hole(3.3)
        with Locations((60, 20, 10)):
            Box(30, 20, 4, align=(Align.CENTER, Align.CENTER, Align.MAX), mode=Mode.SUBTRACT)
    return p.part


@pytest.mark.parametrize("fmt", FORMATS)
def test_every_format_passes_its_round_trip(tmp_path, fmt):
    part = _bracket()
    path, report = export_checked(part, fmt, tmp_path / f"part.{fmt}", "standard")
    assert path.exists() and report["ok"], report
    assert not list(tmp_path.glob("*.partial*"))
    if fmt == "step":
        assert report["solids"] == 1
    else:
        assert report["watertight"] and report["oriented"]
        assert report["volume_deviation_pct"] < 1.0
        v, t = meshes.READERS[fmt](path)
        bbox = v.max(axis=0) - v.min(axis=0)
        assert bbox == pytest.approx([120, 40, 10], abs=0.01)  # millimetres, Z up


def test_broken_mesh_is_detected():
    v, t = meshes.solid_mesh(_bracket(), 0.02, 0.2)
    good = meshes.check_mesh(v, t, float(_bracket().volume))
    assert good.ok
    holed = meshes.check_mesh(v, t[1:], float(_bracket().volume))
    assert not holed.ok and not holed.watertight
    flipped = t.copy()
    flipped[0] = flipped[0][::-1]
    bad = meshes.check_mesh(v, flipped)
    assert not bad.oriented
    inside_out = meshes.check_mesh(v, t[:, ::-1])
    assert any("not positive" in p for p in inside_out.problems)


def test_export_rejects_unknown_format(tmp_path):
    with pytest.raises(ExportError, match="unsupported"):
        export_checked(_bracket(), "dxf", tmp_path / "x.dxf")


def test_touching_solids_are_fused_by_healing():
    from build123d import Compound, Pos

    a = Box(10, 10, 10, align=(Align.MIN, Align.MIN, Align.MIN))
    b = Pos(10, 0, 0) * Box(10, 10, 10, align=(Align.MIN, Align.MIN, Align.MIN))
    both = Compound([a, b])
    assert not check_validity(both).ok
    healed, how = heal(both)
    assert healed is not None and "fused" in how
    report = check_validity(healed)
    assert report.ok and report.volume == pytest.approx(2000)


def test_separate_solids_are_not_healed():
    from build123d import Compound, Pos

    a = Box(10, 10, 10)
    b = Pos(50, 0, 0) * Box(10, 10, 10)
    healed, _ = heal(Compound([a, b]))
    assert healed is None


def test_sliver_warning():
    with BuildPart() as p:
        Box(20, 20, 10, align=(Align.MIN, Align.MIN, Align.MIN))
        with Locations((0, 0, 10)):  # a cut that misses the top face by 0.005 mm
            Box(10, 20, 9.995, align=(Align.MIN, Align.MIN, Align.MAX), mode=Mode.SUBTRACT)
    report = check_validity(p.part)
    assert report.ok
    assert any("edge(s) shorter" in w or "smaller than" in w for w in report.warnings)
    assert check_validity(_bracket()).warnings == []


def test_printability():
    report = check_printability(_bracket(), (256, 256, 256)).to_dict()
    assert report["ok"] and report["fits"]
    assert report["min_wall_mm"] == pytest.approx(6.0, abs=0.01)  # under the pocket
    small = check_printability(_bracket(), (100, 100, 100)).to_dict()
    assert not small["fits"] and "does not fit" in describe(small)
    with BuildPart() as thin:
        Box(30, 30, 0.5)
        Cylinder(0.3, 5)
    rep = check_printability(thin.part).to_dict()
    assert not rep["ok"] and rep["min_wall_mm"] < 0.8 and rep["small_holes"]


def test_worker_exports_and_checks(tmp_path, bracket_dir):
    for name in ("model.py", "analysis.json"):
        shutil.copy(bracket_dir / name, tmp_path / name)
    exports = [(fmt, "standard", tmp_path / "exp" / f"part.{fmt}") for fmt in FORMATS]
    result = run_build(
        BuildRequest(
            model=tmp_path / "model.py",
            out_dir=tmp_path / "out",
            analysis=tmp_path / "analysis.json",
            mesh=False,
            exports=exports,
            printability={"printer": [200, 200, 200]},
            timeout_s=180,
        )
    )
    assert result.ok, result.error
    assert set(result.data["export_checks"]) == set(FORMATS)
    assert all(c["ok"] for c in result.data["export_checks"].values())
    assert result.data["printability"]["fits"]
    assert np.isfinite(result.data["printability"]["min_wall_mm"])
