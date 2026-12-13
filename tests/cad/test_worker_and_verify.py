import json
import shutil

import pytest
from build123d import Align, Box, BuildPart, Hole, Locations

from drawcad.cad import measure
from drawcad.cad.runner import BuildRequest, run_build
from drawcad.cad.validity import check_validity
from drawcad_kit import check


@pytest.fixture
def project(tmp_path, bracket_dir):
    for name in ("model.py", "analysis.json"):
        shutil.copy(bracket_dir / name, tmp_path / name)
    return tmp_path


def _build(project, **kwargs):
    req = BuildRequest(
        model=project / "model.py",
        out_dir=project / "out",
        analysis=project / "analysis.json",
        **kwargs,
    )
    return run_build(req)


def test_bracket_builds_verifies_and_exports(project):
    step, stl = project / "exp" / "part.step", project / "exp" / "part.stl"
    result = _build(project, exports=[("step", "standard", step), ("stl", "fine", stl)])
    assert result.ok, result.data.get("verify_summary") or result.error
    assert result.data["verify_summary"].startswith("PASS: 7/7")
    assert step.stat().st_size > 0 and stl.stat().st_size > 0
    faces = json.loads((project / "out" / "faces.json").read_text(encoding="utf-8"))
    cylinders = [f for f in faces if f["type"] == "cylinder"]
    assert len(cylinders) == 2 and all(f["feature"] == "F2" for f in cylinders)
    assert all(f["radius"] == pytest.approx(3.3) for f in cylinders)


def test_parameter_override_is_caught_by_verification(project):
    result = _build(project, params={"D4": 7.0})
    assert not result.ok
    rows = {r["dim"]: r for r in result.data["verify"]["rows"]}
    assert rows["D4"]["status"] == "fail"
    assert rows["D4"]["deviation"] == pytest.approx(0.4)
    assert "D4" in result.data["verify_summary"]


def test_missing_check_fails_verification(project):
    src = (project / "model.py").read_text(encoding="utf-8")
    src = src.replace('    check.bbox("D2", axis="Y"),\n', "")
    (project / "model.py").write_text(src, encoding="utf-8")
    result = _build(project)
    assert not result.ok
    assert "D2 (width): no_check" in result.data["verify_summary"]


def test_error_in_model_is_reported_with_model_traceback(project):
    src = (
        (project / "model.py")
        .read_text(encoding="utf-8")
        .replace("Hole(HOLE_D / 2)", "Hole(HOLE_D / 0)")
    )
    (project / "model.py").write_text(src, encoding="utf-8")
    result = _build(project)
    assert not result.ok and not result.timed_out
    assert result.data["stage"] == "build"
    assert "ZeroDivisionError" in result.error
    assert "model.py" in result.data["traceback"]
    assert "worker.py" not in result.data["traceback"]


def test_time_limit_kills_the_worker(project):
    src = (
        (project / "model.py")
        .read_text(encoding="utf-8")
        .replace("def build() -> Part:\n", "def build() -> Part:\n    while True:\n        pass\n")
    )
    (project / "model.py").write_text(src, encoding="utf-8")
    result = _build(project, timeout_s=5)
    assert result.timed_out and not result.ok


def _plate_with_two_parts():
    with BuildPart() as p:
        Box(10, 10, 10, align=(Align.MIN, Align.MIN, Align.MIN))
        with Locations((30, 0, 0)):
            Box(10, 10, 10, align=(Align.MIN, Align.MIN, Align.MIN))
    return p.part


def test_two_separate_solids_are_invalid():
    report = check_validity(_plate_with_two_parts())
    assert not report.ok
    assert "2 separate solids" in report.errors[0]


def test_thickness_requires_a_point_in_material():
    with BuildPart() as p:
        Box(20, 20, 5, align=(Align.MIN, Align.MIN, Align.MIN))
        with Locations((10, 10, 5)):
            Hole(2, depth=3)
    part = p.part
    assert measure.thickness(part, (2, 2, 1), "Z") == pytest.approx(5)
    assert measure.depth(part, (10, 10, 5), "-Z") == pytest.approx(3)
    with pytest.raises(measure.MeasureError, match="not inside material"):
        measure.thickness(part, (10, 10, 4), "Z")


def test_check_declarations_validate_arguments():
    with pytest.raises(ValueError, match="axis"):
        check.bbox("D1", axis="W")
    with pytest.raises(ValueError, match="three numbers"):
        check.diameter("D1", near=(1, 2))
    with pytest.raises(ValueError, match="reason"):
        check.unverifiable("D1", reason=" ")
