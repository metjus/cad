"""MCP server `drawcad`, started by Claude Code as its stdio subprocess.

    python -I -m drawcad.agent_tools --project <dir> --phase model

Only the tools of the given phase are registered, so Claude never sees a tool
it may not use. Every tool works inside the one project folder.
"""

from __future__ import annotations

import argparse
import functools
from collections.abc import Callable
from typing import Annotated, Any

from mcp.server.mcpserver import MCPServer
from mcp.server.mcpserver.exceptions import ToolError
from pydantic import Field

from drawcad.agent_tools.tools import PHASES, ProjectTools, ToolFailure, project_from_path
from drawcad.cad.standards import TABLES

INSTRUCTIONS = (
    "Tools of the DrawCAD desktop app. All lengths are millimetres. Write analysis.json and "
    "model.py only through these tools; they validate every change and keep a version history."
)


def _guard(fn: Callable[..., str]) -> Callable[..., str]:
    @functools.wraps(fn)
    def wrapper(*args: Any, **kwargs: Any) -> str:
        try:
            return fn(*args, **kwargs)
        except ToolFailure as exc:
            raise ToolError(str(exc)) from exc

    return wrapper


def create_server(tools: ProjectTools) -> MCPServer:
    server = MCPServer(name="drawcad", instructions=INSTRUCTIONS)
    allowed = set(tools.available())

    def register(name: str, description: str):
        def decorator(fn: Callable[..., str]) -> Callable[..., str]:
            if name in allowed:
                server.add_tool(_guard(fn), name=name, description=description)
            return fn

        return decorator

    @register(
        "get_context",
        "Project facts: phase, mode, user note, input images, file paths, "
        "resolved issues and the current version. Call this first.",
    )
    def get_context() -> str:
        return tools.get_context()

    @register(
        "write_analysis",
        "Validate and save analysis.json. Pass the whole document as "
        "a JSON object following the DrawCAD analysis schema. On errors, fix them and call "
        "again. In the estimate phase only issues[].estimate may change.",
    )
    def write_analysis(
        analysis: Annotated[dict, Field(description="The full analysis.json")],
    ) -> str:
        return tools.write_analysis(analysis)

    @register(
        "write_model",
        "Replace model.py completely. Use for the first version or a "
        "rewrite; for small changes prefer edit_model. Creates a new version.",
    )
    def write_model(
        source: Annotated[str, Field(description="Full Python source of model.py")],
        step: Annotated[str, Field(description="Short label of this step, e.g. 'F2 holes'")],
    ) -> str:
        return tools.write_model(source, step)

    @register(
        "edit_model",
        "Replace one exact occurrence of old_text in model.py with "
        "new_text. Creates a new version.",
    )
    def edit_model(
        old_text: Annotated[str, Field(description="Text that occurs exactly once")],
        new_text: str,
        step: Annotated[str, Field(description="Short label of this step")],
    ) -> str:
        return tools.edit_model(old_text, new_text, step)

    @register(
        "build",
        "Run model.py in the CAD worker. Returns errors with a traceback, or the "
        "bounding box, volume, solid validity and, if analysis.json is complete, the "
        "dimension verification. Call after every feature.",
    )
    def build() -> str:
        return tools.build()

    @register(
        "verify",
        "Build and verify every dimension of analysis.json against the solid "
        "(max. deviation 0.01 mm) and check the solid is one valid closed body. Must "
        "report PASS before you finish.",
    )
    def verify() -> str:
        return tools.verify()

    @register(
        "measure",
        'Measure the current model. Each spec is {"kind": ..., "params": '
        "...} with the same kinds as drawcad_kit.check: bbox {axis}, diameter/radius "
        "{near, axis?}, distance {a, b, axis?} with refs {kind: point|hole_axis|face, near} "
        "or {kind: plane, axis, offset}, thickness {at, direction}, depth {at, direction}.",
    )
    def measure(specs: Annotated[list[dict], Field(description="Measurement specs")]) -> str:
        return tools.measure(specs)

    tables = "; ".join(f"{k}: {v}" for k, v in TABLES.items())

    @register(
        "lookup_standard",
        "Exact values from engineering standards. Use instead of "
        f"recalling values. Tables: {tables}.",
    )
    def lookup_standard(
        table: Annotated[str, Field(description="Table name")],
        args: Annotated[dict, Field(description="Arguments of the table")],
    ) -> str:
        return tools.lookup_standard(table, args)

    return server


def main(argv: list[str] | None = None) -> None:
    parser = argparse.ArgumentParser(prog="drawcad.agent_tools")
    parser.add_argument("--project", required=True)
    parser.add_argument("--phase", required=True, choices=PHASES)
    parser.add_argument("--build-timeout", type=float, default=60.0)
    args = parser.parse_args(argv)

    tools = ProjectTools(
        project_from_path(args.project), args.phase, build_timeout_s=args.build_timeout
    )
    create_server(tools).run("stdio")
