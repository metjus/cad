"""Turn Claude Code `--output-format stream-json` lines into AgentEvents.

Unknown message types and fields are ignored, so newer Claude Code versions
that add messages keep working. Messages of subagents (parent_tool_use_id set)
are ignored; DrawCAD runs do not use subagents.
"""

from __future__ import annotations

import json

from drawcad.agent_runner.base import (
    AgentEvent,
    AssistantText,
    Finished,
    PermissionDenied,
    Retry,
    SessionStarted,
    ToolCall,
    ToolResult,
)

OWN_TOOL_PREFIX = "mcp__drawcad__"
MCP_SERVER_NAME = "drawcad"


def short_tool_name(name: str) -> str:
    return name.removeprefix(OWN_TOOL_PREFIX)


def _result_text(content) -> str:
    if isinstance(content, str):
        return content
    if isinstance(content, list):
        parts = []
        for block in content:
            if isinstance(block, dict) and block.get("type") == "text":
                parts.append(block.get("text", ""))
            elif isinstance(block, dict) and block.get("type") == "image":
                parts.append("[image]")
        return "\n".join(parts)
    return ""


def parse_line(line: str) -> list[AgentEvent]:
    line = line.strip()
    if not line:
        return []
    try:
        msg = json.loads(line)
    except json.JSONDecodeError:
        return []
    if not isinstance(msg, dict) or msg.get("parent_tool_use_id"):
        return []

    kind, subtype = msg.get("type"), msg.get("subtype")

    if kind == "system" and subtype == "init":
        servers = msg.get("mcp_servers") or []
        ours = next((s for s in servers if s.get("name") == MCP_SERVER_NAME), None)
        status = ours.get("status") if ours else "missing"
        return [
            SessionStarted(
                session_id=msg.get("session_id", ""),
                model=msg.get("model", ""),
                tools_ok=status == "connected",
                detail=f"drawcad tools: {status}",
            )
        ]

    if kind == "system" and subtype == "api_retry":
        return [
            Retry(
                attempt=int(msg.get("attempt") or 0),
                max_retries=int(msg.get("max_retries") or 0),
                error=str(msg.get("error") or "unknown"),
                delay_ms=int(msg.get("retry_delay_ms") or 0),
            )
        ]

    if kind == "system" and subtype == "permission_denied":
        tool = msg.get("tool_name") or msg.get("tool") or "?"
        return [PermissionDenied(tool=short_tool_name(str(tool)), detail=json.dumps(msg)[:500])]

    if kind == "assistant":
        events: list[AgentEvent] = []
        for block in (msg.get("message") or {}).get("content") or []:
            if block.get("type") == "text" and block.get("text", "").strip():
                events.append(AssistantText(block["text"].strip()))
            elif block.get("type") == "tool_use":
                events.append(
                    ToolCall(
                        tool_use_id=block.get("id", ""),
                        name=short_tool_name(block.get("name", "")),
                        arguments=block.get("input") or {},
                    )
                )
        return events

    if kind == "user":
        content = (msg.get("message") or {}).get("content")
        if not isinstance(content, list):
            return []
        return [
            ToolResult(
                tool_use_id=block.get("tool_use_id", ""),
                text=_result_text(block.get("content")),
                is_error=bool(block.get("is_error")),
            )
            for block in content
            if isinstance(block, dict) and block.get("type") == "tool_result"
        ]

    if kind == "result":
        is_error = bool(msg.get("is_error")) or msg.get("subtype") != "success"
        text = msg.get("result") or ""
        if is_error and not text:
            errors = msg.get("errors") or []
            text = "; ".join(str(e) for e in errors) or str(msg.get("subtype"))
        return [
            Finished(
                ok=not is_error,
                subtype=str(msg.get("subtype") or ""),
                session_id=msg.get("session_id"),
                turns=msg.get("num_turns"),
                text=text,
                permission_denials=len(msg.get("permission_denials") or []),
            )
        ]

    return []
