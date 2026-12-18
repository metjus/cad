"""Deliver workflow callbacks (background thread) to the UI thread as Qt signals."""

from __future__ import annotations

from PySide6.QtCore import QObject, Signal

from drawcad.agent_runner.base import (
    AgentEvent,
    AssistantText,
    PermissionDenied,
    Retry,
    SessionStarted,
    ToolCall,
    ToolResult,
)
from drawcad.ui import strings_en as S


class WorkflowBridge(QObject):
    state_changed = Signal(str, str)
    log = Signal(str, str)  # text, kind: app | claude | tool | error | verify
    version_built = Signal(int, bool)
    result = Signal(object)  # BuildResult

    # --- WorkflowListener ------------------------------------------------

    def on_state(self, state, message):
        self.state_changed.emit(state, message)

    def on_log(self, text, kind):
        self.log.emit(text, kind)

    def on_version_built(self, version, ok):
        self.version_built.emit(version, ok)

    def on_result(self, build):
        self.result.emit(build)

    def on_agent_event(self, event: AgentEvent):
        text, kind = describe_event(event)
        if text:
            self.log.emit(text, kind)


def describe_event(event: AgentEvent) -> tuple[str, str]:
    """Plain-language log line for an agent event."""
    if isinstance(event, AssistantText):
        return event.text, "claude"
    if isinstance(event, ToolCall):
        template = S.TOOL_TEXT.get(event.name)
        if template is None:
            return "", ""
        args = event.arguments
        values = {
            "step": args.get("step", ""),
            "table": args.get("table", ""),
            "file": str(args.get("file_path", "")).replace("\\", "/").rsplit("/", 1)[-1],
            "skill": args.get("skill") or args.get("command") or args.get("name", ""),
        }
        return template.format(**values), "tool"
    if isinstance(event, ToolResult):
        if event.is_error:
            return _error_text(event.text), "error"
        first = event.text.strip().splitlines()[0] if event.text.strip() else ""
        if first.startswith(("BUILD", "PASS", "FAIL", "Saved")):
            return first, "result"
        return "", ""
    if isinstance(event, Retry) and not event.max_retries:
        return S.RETRY_SIMPLE.format(error=event.error), "error"
    if isinstance(event, Retry):
        return (
            S.RETRY_TEXT.format(
                error=event.error,
                seconds=event.delay_ms / 1000,
                attempt=event.attempt,
                max=event.max_retries,
            ),
            "error",
        )
    if isinstance(event, PermissionDenied):
        return f"Blocked tool call: {event.tool}", "error"
    if isinstance(event, SessionStarted) and not event.tools_ok:
        return S.TOOLS_FAILED, "error"
    return "", ""


ERROR_LINES = 8


def _error_text(text: str) -> str:
    """A tool error with its reasons (the first line alone often ends in a colon)."""
    lines = [line for line in text.strip().splitlines() if line.strip()]
    if not lines:
        return "error"
    shown = lines[:ERROR_LINES]
    if len(lines) > ERROR_LINES:
        shown.append(f"... ({len(lines) - ERROR_LINES} more lines)")
    shown.append(S.TOOL_ERROR_RETRY)
    return "\n".join(shown)
