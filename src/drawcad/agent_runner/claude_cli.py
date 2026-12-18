"""AgentRunner implementation that drives the local Claude Code CLI.

Command (docs/ARCHITECTURE.md, chapter 5.3), started in the project folder
with the prompt on stdin:

    claude -p --output-format stream-json --verbose
      --model opus --effort high
      --session-id <uuid> | --resume <uuid>
      --tools "Read,Skill" --allowedTools "Read,Skill,mcp__drawcad"
      --permission-mode dontAsk --permission-prompts none
      --mcp-config <project>/.drawcad/mcp.json --strict-mcp-config
      --setting-sources project
      --add-dir <app>/agent_knowledge
      --append-system-prompt-file <project>/.drawcad/system-<phase>.md
      --max-turns <n>

No --bare: bare mode does not use the subscription login.
"""

from __future__ import annotations

import contextlib
import json
import os
import signal
import subprocess
import sys
import threading
from collections.abc import Callable
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path

from drawcad.agent_runner.base import (
    AgentEvent,
    AgentJob,
    AgentResult,
    AgentRun,
    AgentRunner,
    EnvironmentStatus,
    Finished,
    SessionStarted,
)
from drawcad.agent_runner.environment import (
    check_environment,
    clean_environment,
    find_claude,
    open_login_console,
)
from drawcad.agent_runner.stream_parser import parse_line

PACKAGE_DIR = Path(__file__).resolve().parent
PROMPTS_DIR = PACKAGE_DIR / "prompts"
KNOWLEDGE_DIR = PACKAGE_DIR.parent / "agent_knowledge"

DEFAULT_MAX_TURNS = {
    "transcribe": 60,
    "analysis": 40,
    "estimate": 30,
    "model": 150,
    "repair": 80,
    "edit": 80,
    "review": 30,
}


@dataclass
class ClaudeSettings:
    executable: str | None = None  # None: find on PATH / default install location
    command: list[str] | None = None  # full launcher, overrides executable (tests)
    model: str = "opus"
    effort: str = "high"
    max_turns: dict[str, int] = field(default_factory=lambda: dict(DEFAULT_MAX_TURNS))
    python: str = sys.executable  # interpreter that runs the drawcad MCP server
    build_timeout_s: float = 60.0


def write_mcp_config(project_dir: Path, phase: str, settings: ClaudeSettings) -> Path:
    config = {
        "mcpServers": {
            "drawcad": {
                "type": "stdio",
                "command": settings.python,
                "args": [
                    "-I",
                    "-X",
                    "utf8",
                    "-m",
                    "drawcad.agent_tools",
                    "--project",
                    str(project_dir),
                    "--phase",
                    phase,
                    "--build-timeout",
                    str(settings.build_timeout_s),
                ],
            }
        }
    }
    path = project_dir / ".drawcad" / "mcp.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(config, indent=2), encoding="utf-8")
    return path


def write_system_prompt(project_dir: Path, phase: str) -> Path:
    """Common rules followed by the phase instructions, as one file."""
    text = (PROMPTS_DIR / "_common.md").read_text(encoding="utf-8")
    text += "\n\n" + (PROMPTS_DIR / f"{phase}.md").read_text(encoding="utf-8")
    path = project_dir / ".drawcad" / f"system-{phase}.md"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


def build_command(
    exe: str | list[str],
    job: AgentJob,
    settings: ClaudeSettings,
    mcp_config: Path,
    system_prompt: Path,
) -> list[str]:
    if not job.session_id:
        raise ValueError("a job needs a session id (new or to resume)")
    cmd = [
        *([exe] if isinstance(exe, str) else exe),
        "-p",
        "--output-format",
        "stream-json",
        "--verbose",
        "--model",
        settings.model,
        "--effort",
        settings.effort,
    ]
    cmd += ["--session-id", job.session_id] if job.new_session else ["--resume", job.session_id]
    cmd += [
        "--tools",
        "Read,Skill",
        "--allowedTools",
        "Read,Skill,mcp__drawcad",
        "--permission-mode",
        "dontAsk",
        "--permission-prompts",
        "none",
        "--mcp-config",
        str(mcp_config),
        "--strict-mcp-config",
        "--setting-sources",
        "project",
        "--add-dir",
        str(KNOWLEDGE_DIR),
        "--append-system-prompt-file",
        str(system_prompt),
        "--max-turns",
        str(settings.max_turns.get(job.phase, 80)),
    ]
    return cmd


def _kill_tree(proc: subprocess.Popen) -> None:
    if proc.poll() is not None:
        return
    if sys.platform == "win32":
        subprocess.run(
            ["taskkill", "/T", "/F", "/PID", str(proc.pid)],
            capture_output=True,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
    else:
        try:
            os.killpg(proc.pid, signal.SIGTERM)
        except ProcessLookupError:
            return
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)


def spawn(
    cmd: list[str], project_dir: Path, job: AgentJob, env: dict[str, str]
) -> tuple[subprocess.Popen, Path]:
    """Start an agent CLI in the project folder with the prompt on stdin."""
    logs = project_dir / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    log_file = logs / f"agent-{stamp}-{job.phase}.jsonl"

    kwargs: dict = {}
    if sys.platform == "win32":
        kwargs["creationflags"] = subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP
    else:
        kwargs["start_new_session"] = True
    proc = subprocess.Popen(
        cmd,
        cwd=project_dir,
        env=env,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
        **kwargs,
    )
    assert proc.stdin is not None
    proc.stdin.write(job.prompt)
    proc.stdin.close()
    return proc, log_file


class ClaudeRun(AgentRun):
    def __init__(
        self,
        proc: subprocess.Popen,
        job: AgentJob,
        log_file: Path,
        on_event: Callable[[AgentEvent], None],
        parser: Callable[[str], list[AgentEvent]] = parse_line,
        agent_name: str = "Claude Code",
    ):
        self._parse = parser
        self._agent_name = agent_name
        self._proc = proc
        self._job = job
        self._log_file = log_file
        self._on_event = on_event
        self._events: list[AgentEvent] = []
        self._cancelled = False
        self._abort_reason: str | None = None
        self._stderr = ""
        self._done = threading.Event()
        self._result: AgentResult | None = None
        threading.Thread(target=self._read_stderr, daemon=True).start()
        threading.Thread(target=self._read_stdout, daemon=True).start()

    def _read_stderr(self) -> None:
        assert self._proc.stderr is not None
        self._stderr = self._proc.stderr.read()

    def _emit(self, event: AgentEvent) -> None:
        self._events.append(event)
        # a failing UI callback must never stop reading the stream
        with contextlib.suppress(Exception):
            self._on_event(event)

    def _read_stdout(self) -> None:
        assert self._proc.stdout is not None
        with self._log_file.open("a", encoding="utf-8") as log:
            for line in self._proc.stdout:
                log.write(line)
                log.flush()
                for event in self._parse(line):
                    self._emit(event)
                    if isinstance(event, SessionStarted) and not event.tools_ok:
                        self._abort_reason = (
                            f"The DrawCAD tools did not start inside {self._agent_name} "
                            f"({event.detail}). See the log for details."
                        )
                        _kill_tree(self._proc)
        exit_code = self._proc.wait()
        self._result = self._make_result(exit_code)
        self._done.set()

    def _make_result(self, exit_code: int) -> AgentResult:
        finished = next((e for e in reversed(self._events) if isinstance(e, Finished)), None)
        session = self._job.session_id
        if self._cancelled:
            return AgentResult(
                False,
                session,
                "Cancelled.",
                cancelled=True,
                exit_code=exit_code,
                events=self._events,
            )
        if self._abort_reason:
            return AgentResult(
                False, session, self._abort_reason, exit_code=exit_code, events=self._events
            )
        if finished is None:
            tail = "\n".join(self._stderr.strip().splitlines()[-20:])
            last_error = getattr(self._parse, "last_error", None)
            if last_error:
                tail = f"{last_error}\n{tail}".strip()
            return AgentResult(
                False,
                session,
                f"{self._agent_name} stopped without a result (exit code {exit_code}).\n{tail}",
                exit_code=exit_code,
                events=self._events,
            )
        return AgentResult(
            finished.ok,
            finished.session_id or session,
            finished.text,
            exit_code=exit_code,
            events=self._events,
        )

    def cancel(self) -> None:
        self._cancelled = True
        _kill_tree(self._proc)

    def wait(self, timeout: float | None = None) -> AgentResult:
        if not self._done.wait(timeout):
            raise TimeoutError("the agent run is still going")
        assert self._result is not None
        return self._result

    def is_running(self) -> bool:
        return not self._done.is_set()


class ClaudeCliRunner(AgentRunner):
    def __init__(self, settings: ClaudeSettings | None = None):
        self.settings = settings or ClaudeSettings()

    def check_environment(self) -> EnvironmentStatus:
        return check_environment(self.settings.executable)

    def open_login(self, status: EnvironmentStatus) -> None:
        if status.executable:
            open_login_console(status.executable)

    def start(self, job: AgentJob, on_event: Callable[[AgentEvent], None]) -> AgentRun:
        exe: str | list[str] | None = self.settings.command or find_claude(self.settings.executable)
        if exe is None:
            raise FileNotFoundError("Claude Code (claude) was not found")
        project_dir = Path(job.project_dir).resolve()
        mcp_config = write_mcp_config(project_dir, job.phase, self.settings)
        system_prompt = write_system_prompt(project_dir, job.phase)
        cmd = build_command(exe, job, self.settings, mcp_config, system_prompt)

        proc, log_file = spawn(cmd, project_dir, job, clean_environment())
        return ClaudeRun(proc, job, log_file, on_event)
