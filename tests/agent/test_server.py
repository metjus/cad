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
        names = sorted(t.name for t in (await session.list_tools()).tools)
        results = [await session.call_tool(name, args) for name, args in calls]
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
    assert names == ["get_context", "lookup_standard", "write_analysis"]
    bad, good, ctx = results
    assert bad.is_error and "analysis.json is not valid" in bad.content[0].text
    assert not good.is_error and "Saved analysis.json" in good.content[0].text
    assert json.loads(ctx.content[0].text)["phase"] == "analysis"


@pytest.mark.parametrize("phase", ["model"])
def test_model_phase_tools(tmp_path, phase):
    project = Project.create(tmp_path, "srv", inputs=[])
    names, _ = anyio.run(_session_call, project.root, phase, [])
    assert names == sorted(
        [
            "build",
            "draw_views",
            "edit_model",
            "get_context",
            "lookup_standard",
            "measure",
            "render_views",
            "verify",
            "write_model",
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
    assert names == ["draw_views", "get_context", "render_views", "report_review"]
    assert not result.is_error
    assert result.content[0].type == "text" and "120.000 x 40.000" in result.content[0].text
    assert result.content[1].type == "image" and result.content[1].mime_type == "image/png"
