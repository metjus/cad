"""The agent interface the rest of the app depends on.

Only this module is imported outside agent_runner. Replacing Claude Code with
another agent means writing another AgentRunner; nothing else changes.
"""

from __future__ import annotations

from abc import ABC, abstractmethod
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path
from typing import Literal

Phase = Literal["transcribe", "analysis", "estimate", "model", "repair", "edit", "review"]


@dataclass(frozen=True)
class AgentJob:
    phase: Phase
    project_dir: Path
    prompt: str
    session_id: str | None = None  # None starts a new session
    new_session: bool = True  # False resumes session_id


# --- events -----------------------------------------------------------------


@dataclass(frozen=True)
class SessionStarted:
    session_id: str
    model: str
    tools_ok: bool  # the drawcad MCP server is connected
    detail: str = ""


@dataclass(frozen=True)
class AssistantText:
    text: str


@dataclass(frozen=True)
class ToolCall:
    tool_use_id: str
    name: str  # without the mcp__drawcad__ prefix for our own tools
    arguments: dict


@dataclass(frozen=True)
class ToolResult:
    tool_use_id: str
    text: str
    is_error: bool


@dataclass(frozen=True)
class Retry:
    attempt: int
    max_retries: int
    error: str  # e.g. rate_limit, overloaded
    delay_ms: int


@dataclass(frozen=True)
class PermissionDenied:
    tool: str
    detail: str


@dataclass(frozen=True)
class Finished:
    ok: bool
    subtype: str  # "success" or an error subtype
    session_id: str | None
    turns: int | None
    text: str  # final text of the run, or the error
    permission_denials: int = 0


AgentEvent = (
    SessionStarted | AssistantText | ToolCall | ToolResult | Retry | PermissionDenied | Finished
)


@dataclass
class AgentResult:
    ok: bool
    session_id: str | None
    message: str
    cancelled: bool = False
    exit_code: int | None = None
    events: list[AgentEvent] = field(default_factory=list)


class AgentRun(ABC):
    @abstractmethod
    def cancel(self) -> None: ...

    @abstractmethod
    def wait(self, timeout: float | None = None) -> AgentResult: ...

    @abstractmethod
    def is_running(self) -> bool: ...


@dataclass(frozen=True)
class EnvironmentStatus:
    ok: bool
    problem: Literal["", "not_installed", "too_old", "not_logged_in", "not_subscription", "error"]
    message: str
    version: str | None = None
    auth_method: str | None = None
    executable: str | None = None
    login_expires_at: str | None = None


class AgentRunner(ABC):
    provider: str = "claude"  # "claude" | "chatgpt"; sessions of one provider can't be resumed
    display_name: str = "Claude"  # shown in the UI, e.g. "Claude is reading the drawing"

    def open_login(self, status: EnvironmentStatus) -> None:  # noqa: B027 - optional hook
        """Open the sign-in of the agent CLI (a console window)."""

    @abstractmethod
    def check_environment(self) -> EnvironmentStatus: ...

    @abstractmethod
    def start(self, job: AgentJob, on_event: Callable[[AgentEvent], None]) -> AgentRun:
        """Start the job without blocking; on_event is called from a worker thread."""
