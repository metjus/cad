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

from mcp.server.mcpserver import Image, MCPServer
from mcp.server.mcpserver.exceptions import ToolError
from pydantic import Field, WithJsonSchema

from drawcad.agent_tools.tools import (
    PHASES,
    ProjectTools,
    ToolFailure,
    ToolOutput,
    project_from_path,
)
from drawcad.cad.standards import TABLES
from drawcad.core.analysis_schema import inline_refs, tool_json_schema
from drawcad.core.transcription import TextItem

INSTRUCTIONS = (
    "Tools of the DrawCAD desktop app. All lengths are millimetres. Write analysis.json and "
    "model.py only through these tools; they validate every change and keep a version history."
)


ANALYSIS_SCHEMA = tool_json_schema()
TRANSCRIPTION_ITEM_SCHEMA = inline_refs(
    TextItem.model_json_schema(), drop=("confirmed_by_user", "unreadable")
)


def _guard(fn: Callable[..., Any]) -> Callable[..., Any]:
    @functools.wraps(fn)
    def wrapper(*args: Any, **kwargs: Any) -> Any:
        try:
            result = fn(*args, **kwargs)
        except ToolFailure as exc:
            raise ToolError(str(exc)) from exc
        if isinstance(result, ToolOutput):  # text plus images Claude sees directly
            return [result.text, *(Image(path=p) for p in result.images)]
        return result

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
        "a JSON object that follows the parameter schema exactly (field names, allowed values; "
        "no extra fields). On errors, fix them and call "
        "again. In the estimate phase only issues[].estimate may change.",
    )
    def write_analysis(
        analysis: Annotated[
            Any,
            WithJsonSchema({**ANALYSIS_SCHEMA, "description": "The full analysis.json"}),
        ],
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
        "check_printability",
        "Check the current model for FDM 3D printing: fits the printer, thinnest wall, "
        "overhangs, tiny holes. Advice only; use it when the user prints the part.",
    )
    def check_printability() -> str:
        return tools.check_printability()

    @register(
        "measure",
        'Measure the current model. Each spec is {"kind": ..., "params": '
        "...} with the same kinds as drawcad_kit.check: bbox {axis}, diameter/radius "
        "{near, axis?}, distance {a, b, axis?} with refs {kind: point|hole_axis|face, near} "
        "or {kind: plane, axis, offset}, thickness {at, direction}, depth {at, direction}.",
    )
    def measure(specs: Annotated[list[dict], Field(description="Measurement specs")]) -> str:
        return tools.measure(specs)

    @register(
        "draw_views",
        "2D line drawings of the current model with hidden lines, in the drawing's projection "
        "(front = seen from -Y with X right and Z up, top = from +Z, right = from +X). For each "
        "drawing view in analysis.json that has a region, the model is also drawn over the "
        "drawing itself (red visible, blue dashed hidden) and the proportions are compared. "
        "Use it after verify passes to catch features the CHECKS do not cover.",
    )
    def draw_views(
        views: Annotated[
            list[str] | None,
            Field(
                description="View ids from analysis.json (V1, V2) or names (front, top, "
                "right, left, rear, bottom, iso). Default: all drawing views."
            ),
        ] = None,
    ) -> Any:
        return tools.draw_views(views)

    @register(
        "zoom_drawing",
        "Show part of an input page at full resolution, enlarged up to 4x. Large pages are "
        "scaled down when you Read them, so small dimension text, tolerances, symbols and "
        "hidden lines can be unreadable: zoom into each view and into every unclear number "
        "before you rely on it.",
    )
    def zoom_drawing(
        image: Annotated[str, Field(description="Path of an input page (from get_context)")],
        region: Annotated[
            list[float], Field(description="[x0, y0, x1, y1] in pixels of that page")
        ],
    ) -> Any:
        return tools.zoom_drawing(image, region)

    @register(
        "render_views",
        "Shaded images of the current model (default iso, front, top, right) to look at the "
        "3D shape as a whole.",
    )
    def render_views(
        views: Annotated[
            list[str] | None,
            Field(description="front, top, right, left, rear, bottom, iso"),
        ] = None,
    ) -> Any:
        return tools.render_views(views)

    @register(
        "write_transcription",
        "Save every piece of text you read on the drawing with its place, and get back the "
        "clean pages drawn from it. Mark an item certain only if every character is beyond "
        "doubt; otherwise certain=false with the best reading, alternatives and a comment. "
        "Call again with the full list to correct it.",
    )
    def write_transcription(
        items: Annotated[
            Any,
            WithJsonSchema(
                {
                    "type": "array",
                    "description": "All text items",
                    "items": TRANSCRIPTION_ITEM_SCHEMA,
                }
            ),
        ],
    ) -> ToolOutput:
        return tools.write_transcription(items)

    @register(
        "report_review",
        "Save your independent review of the model against the drawing. Call exactly once at "
        "the end. Each finding: {severity: error|warning|note, view: 'V1' or null, "
        "description}. Use error only for a real difference in shape or size.",
    )
    def report_review(
        summary: Annotated[str, Field(description="One or two sentences: overall verdict")],
        findings: Annotated[list[dict], Field(description="Differences found, may be empty")],
    ) -> str:
        return tools.report_review(summary, findings)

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
