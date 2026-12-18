import json
import shutil

import pytest

from drawcad.agent_tools.tools import ProjectTools, ToolFailure
from drawcad.core.project import Project
from drawcad.core.versions import list_versions, restore_version


@pytest.fixture
def project(tmp_path, bracket_dir):
    p = Project.create(tmp_path, "Test bracket", inputs=[], mode="drawing")
    return p


@pytest.fixture
def analysis(bracket_dir):
    return json.loads((bracket_dir / "analysis.json").read_text(encoding="utf-8"))


@pytest.fixture
def model_source(bracket_dir):
    return (bracket_dir / "model.py").read_text(encoding="utf-8")


def test_phase_limits_the_tools(project):
    assert "write_model" not in ProjectTools(project, "analysis").available()
    assert "write_analysis" not in ProjectTools(project, "model").available()
    assert "write_analysis" in ProjectTools(project, "edit").available()


def test_write_analysis_validates_and_versions(project, analysis):
    tools = ProjectTools(project, "analysis")
    broken = json.loads(json.dumps(analysis))
    broken["dimensions"][0]["kind"] = "bogus"
    with pytest.raises(ToolFailure) as err:
        tools.write_analysis(broken)
    message = str(err.value)
    # the first line already names the problem (the app log shows it), then all details
    first = message.splitlines()[0]
    assert first.startswith("analysis.json is not valid (1 problem): dimensions[D1].kind")
    assert "'bogus'" in message and "call write_analysis again" in message
    assert not project.analysis_file.exists()

    text = tools.write_analysis(analysis)
    assert "version 0001" in text and "7 dimensions" in text
    assert project.load_meta().current_version == 1


def test_write_analysis_accepts_harmless_variants(project, analysis):
    tools = ProjectTools(project, "analysis")
    loose = json.loads(json.dumps(analysis))
    loose["drawing"]["projection"] = "Third-Angle"
    loose["drawing"]["title_block"] = {"sheet": 1, "revision": None}
    loose["dimensions"][0]["kind"] = "length"
    loose["views"][0]["type"] = "Isometric"
    loose["views"][0]["region"] = [10.4, 20.6, 300.2, 400.0]
    text = tools.write_analysis(json.dumps(loose))  # also as a JSON string
    assert "Saved analysis.json" in text and "Adjusted spelling" in text
    saved = json.loads(project.analysis_file.read_text(encoding="utf-8"))
    assert saved["drawing"]["projection"] == "third_angle"
    assert saved["drawing"]["title_block"] == {"sheet": "1"}
    assert saved["dimensions"][0]["kind"] == "linear"
    assert saved["views"][0]["type"] == "iso"
    assert saved["views"][0]["region"] == [10, 21, 300, 400]


def test_write_analysis_rejects_extra_fields_with_reason(project, analysis):
    loose = json.loads(json.dumps(analysis))
    loose["dimensions"][1]["unit"] = "mm"
    with pytest.raises(ToolFailure, match=r"dimensions\[D2\]\.unit: Extra inputs"):
        ProjectTools(project, "analysis").write_analysis(loose)


def test_estimate_phase_may_only_add_estimates(project, analysis):
    ProjectTools(project, "analysis").write_analysis(analysis)
    tools = ProjectTools(project, "estimate")
    changed = json.loads(json.dumps(analysis))
    changed["dimensions"][0]["value"] = 121.0
    with pytest.raises(ToolFailure, match="only issues"):
        tools.write_analysis(changed)
    changed = json.loads(json.dumps(analysis))
    changed["issues"][0]["estimate"]["reasoning"] = "Matches the pocket on the other side."
    assert "Saved" in tools.write_analysis(changed)


def test_model_contract_is_enforced_on_write(project, analysis, model_source):
    ProjectTools(project, "analysis").write_analysis(analysis)
    tools = ProjectTools(project, "model")
    with pytest.raises(ToolFailure, match="parameter block not found"):
        tools.write_model("def build(): pass\nCHECKS = []\n", "bad")
    with pytest.raises(ToolFailure, match="unknown dimensions: D99"):
        tools.write_model(model_source.replace("[D6]", "[D99]"), "bad tag")
    assert not project.model_file.exists()


def test_write_build_verify_edit_cycle(project, analysis, model_source):
    ProjectTools(project, "analysis").write_analysis(analysis)
    tools = ProjectTools(project, "model")
    tools.write_model(model_source, "F1-F3")

    out = tools.build()
    assert out.startswith("BUILD OK") and "PASS: 7/7" in out
    assert (project.versions_dir / "0002" / "mesh.npz").exists()

    tools.edit_model("HOLE_D = 6.6", "HOLE_D = 6.8", "wider holes")
    out = tools.verify()
    assert "FAIL" in out and "D4 (mounting hole diameter)" in out

    with pytest.raises(ToolFailure, match="exactly once"):
        tools.edit_model("THICKNESS", "T", "ambiguous")

    events, _ = project.read_events()
    kinds = [e["type"] for e in events]
    assert kinds.count("build_finished") == 2 and kinds[-1] == "verified"
    assert events[-1]["ok"] is False


def test_build_reports_model_errors(project, analysis, model_source):
    ProjectTools(project, "analysis").write_analysis(analysis)
    tools = ProjectTools(project, "model")
    tools.write_model(model_source.replace("Hole(HOLE_D / 2)", "Hole(undefined_name)"), "typo")
    out = tools.build()
    assert out.startswith("BUILD FAILED") and "NameError" in out and "undefined_name" in out


def test_measure(project, analysis, model_source):
    ProjectTools(project, "analysis").write_analysis(analysis)
    tools = ProjectTools(project, "model")
    tools.write_model(model_source, "all")
    out = tools.measure(
        [
            {"kind": "diameter", "params": {"near": [105, 20, 5], "axis": "Z"}},
            {"kind": "thickness", "params": {"at": [60, 20, 9], "direction": "Z"}},
        ]
    )
    lines = out.splitlines()
    assert lines[0].endswith("-> 6.6000")
    assert "ERROR" in lines[1] and "not inside material" in lines[1]


def test_lookup_standard(project):
    tools = ProjectTools(project, "analysis")
    assert json.loads(tools.lookup_standard("clearance_hole", {"size": "M4"}))["diameter"] == 4.5
    with pytest.raises(ToolFailure):
        tools.lookup_standard("fit", {"fit": "Z9", "nominal": 10})


def test_restore_version_creates_a_new_version(project, analysis, model_source):
    ProjectTools(project, "analysis").write_analysis(analysis)
    tools = ProjectTools(project, "model")
    tools.write_model(model_source, "v2")
    tools.edit_model("HOLE_D = 6.6", "HOLE_D = 7.0", "v3")
    restored = restore_version(project, 2)
    assert restored.number == 4
    assert "HOLE_D = 6.6" in project.model_file.read_text(encoding="utf-8")
    assert [v.number for v in list_versions(project)] == [1, 2, 3, 4]


def test_project_create_copies_inputs(tmp_path, bracket_dir):
    p = Project.create(tmp_path, "Držiak motora", inputs=[bracket_dir / "model.py"])
    assert p.root.name.endswith("_drziak-motora")
    assert (p.input_original / "model.py").exists()
    again = Project.create(tmp_path, "Držiak motora", inputs=[])
    assert again.root.name.endswith("_drziak-motora-2")
    shutil.rmtree(again.root)


def test_write_model_cleans_chat_output_and_rejects_unsafe_code(project, analysis, model_source):
    ProjectTools(project, "analysis").write_analysis(analysis)
    tools = ProjectTools(project, "model")
    body = model_source.replace("from build123d import *\n", "").replace(
        "from drawcad_kit import check, feature\n", ""
    )
    chat = "Here is the model:\r\n```python\r\n" + body.replace("\n", "\r\n") + "```\r\n"
    text = tools.write_model(chat, "pasted")
    assert "fixed: removed the Markdown code fence" in text
    assert "fixed: added 'from build123d import *'" in text
    saved = project.model_file.read_text(encoding="utf-8")
    assert saved.startswith("from build123d import *") and "```" not in saved
    assert "PASS: 7/7" in tools.verify()

    with pytest.raises(ToolFailure, match="import of 'subprocess'"):
        tools.write_model("import subprocess\n" + model_source, "bad")
    with pytest.raises(ToolFailure, match="syntax error on line"):
        tools.write_model(model_source.replace("def build()", "def build("), "bad")
    assert project.model_file.read_text(encoding="utf-8") == saved  # nothing bad was saved


def test_build_reports_hints_for_known_errors(project, analysis, model_source):
    ProjectTools(project, "analysis").write_analysis(analysis)
    tools = ProjectTools(project, "model")
    broken = model_source.replace(
        "    return p.part", "    return p.part.fillet(50, p.part.edges())"
    )
    tools.write_model(broken, "fillet")
    text = tools.build()
    assert text.startswith("BUILD FAILED") and "Hint:" in text
