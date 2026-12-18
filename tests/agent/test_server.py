"""The MCP server as Claude Code sees it: a stdio subprocess."""

import json
import sys

import anyio
import pytest
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

from drawcad.core.project import Project


async def _session_call(project_dir, phase, calls):
    params = StdioServerParameters(
        command=sys.executable,
        args=["-m", "drawcad.agent_tools", "--project", str(project_dir), "--phase", phase],
    )
    async with stdio_client(params) as (read, write), ClientSession(read, write) as session:
        await session.initialize()
        listed = (await session.list_tools()).tools
        names = sorted(t.name for t in listed)
        schemas = {t.name: t.input_schema for t in listed}
        results = [await session.call_tool(name, args) for name, args in calls]
        _session_call.schemas = schemas
        return names, results


def test_server_lists_phase_tools_and_reports_errors(tmp_path, bracket_dir):
    project = Project.create(tmp_path, "srv", inputs=[])
    analysis = json.loads((bracket_dir / "analysis.json").read_text(encoding="utf-8"))
    names, results = anyio.run(
        _session_call,
        project.root,
        "analysis",
        [
            ("write_analysis", {"analysis": {"mode": "drawing"}}),
            ("write_analysis", {"analysis": analysis}),
            ("get_context", {}),
        ],
    )
    assert names == ["get_context", "lookup_standard", "write_analysis", "zoom_drawing"]
    bad, good, ctx = results
    assert bad.is_error and "analysis.json is not valid" in bad.content[0].text
    assert not good.is_error and "Saved analysis.json" in good.content[0].text
    assert json.loads(ctx.content[0].text)["phase"] == "analysis"
    # Claude sees the full analysis format: fields, allowed values, no unresolved $ref
    param = _session_call.schemas["write_analysis"]["properties"]["analysis"]
    assert "$ref" not in json.dumps(param)
    dims = param["properties"]["dimensions"]["items"]
    assert "linear" in json.dumps(dims["properties"]["kind"])
    assert dims.get("additionalProperties") is False


@pytest.mark.parametrize("phase", ["model"])
def test_model_phase_tools(tmp_path, phase):
    project = Project.create(tmp_path, "srv", inputs=[])
    names, _ = anyio.run(_session_call, project.root, phase, [])
    assert names == sorted(
        [
            "build",
            "check_printability",
            "draw_views",
            "edit_model",
            "get_context",
            "lookup_standard",
            "measure",
            "render_views",
            "verify",
            "write_model",
            "zoom_drawing",
        ]
    )


def test_draw_views_returns_images(tmp_path, bracket_dir):
    from drawcad.agent_tools.tools import ProjectTools

    project = Project.create(tmp_path, "srv", inputs=[])
    analysis = json.loads((bracket_dir / "analysis.json").read_text(encoding="utf-8"))
    ProjectTools(project, "analysis").write_analysis(analysis)
    ProjectTools(project, "model").write_model(
        (bracket_dir / "model.py").read_text(encoding="utf-8"), "all"
    )
    names, (result,) = anyio.run(
        _session_call, project.root, "review", [("draw_views", {"views": ["top"]})]
    )
    assert names == [
        "draw_views",
        "get_context",
        "render_views",
        "report_review",
        "zoom_drawing",
    ]
    assert not result.is_error
    assert result.content[0].type == "text" and "120.000 x 40.000" in result.content[0].text
    assert result.content[1].type == "image" and result.content[1].mime_type == "image/png"


def test_transcribe_phase_tools(tmp_path):
    project = Project.create(tmp_path, "srv", inputs=[])
    names, _ = anyio.run(_session_call, project.root, "transcribe", [])
    assert names == ["get_context", "write_transcription", "zoom_drawing"]
    items = _session_call.schemas["write_transcription"]["properties"]["items"]
    assert "certain" in items["items"]["properties"]
    assert "confirmed_by_user" not in items["items"]["properties"]  # only the user sets it
