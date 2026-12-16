"""AgentRunner implementation that drives the OpenAI Codex CLI, signed in with ChatGPT.

This is how DrawCAD works with a ChatGPT subscription (Plus, Pro, Business, ...)
without the OpenAI API: the Codex CLI uses the user's ChatGPT login, exactly like
`claude -p` uses the Claude subscription. Command, started in the project folder
with the prompt on stdin ("-"):

    codex exec --json --skip-git-repo-check --sandbox read-only -C <project>
      --model gpt-6.3-astra -c model_reasoning_effort="high" -c approval_policy="never"
      -c mcp_servers.drawcad.command="<python>" -c mcp_servers.drawcad.args=[...]
      [--image=<page.png> ...]              (new session only)
      [resume <thread id>] -

Codex has no system prompt file and no skills folder, so the phase rules and the
skills the phase needs are put in front of the task text (prompt_for_codex).
The sandbox is read-only: Codex may look at files, but every change goes through
the drawcad MCP tools, which validate it and keep the version history.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

from drawcad.agent_runner.base import (
    AgentEvent,
    AgentJob,
    AgentRun,
    AgentRunner,
    AssistantText,
    EnvironmentStatus,
    Finished,
    Retry,
    SessionStarted,
    ToolCall,
    ToolResult,
)
from drawcad.agent_runner.claude_cli import KNOWLEDGE_DIR, PROMPTS_DIR, ClaudeRun, spawn

DEFAULT_CHATGPT_MODEL = "gpt-6.3-astra"
CHATGPT_MODELS = ("gpt-6.3-astra", "gpt-6.2-sol", "gpt-5.3-codex")
CODEX_EFFORTS = ("low", "medium", "high", "xhigh")

# skills each phase needs (Claude loads them itself with the Skill tool)
PHASE_SKILLS = {
    "transcribe": ("reading-drawings",),
    "analysis": ("reading-drawings",),
    "estimate": ("reading-drawings", "estimating-missing"),
    "model": ("build123d-modeling", "drawcad-contract"),
    "repair": ("build123d-modeling", "drawcad-contract"),
    "edit": ("build123d-modeling", "drawcad-contract"),
    "review": ("reading-drawings",),
}
IMAGE_PHASES = ("transcribe", "analysis", "estimate", "review")

# variables that would make Codex use an API key instead of the ChatGPT login
BLOCKED_ENV = ("OPENAI_API_KEY", "CODEX_API_KEY", "OPENAI_BASE_URL", "OPENAI_ORG_ID")
# forwarded to the drawcad MCP server (Codex starts MCP servers with a small environment)
FORWARD_ENV = ("SYSTEMROOT", "WINDIR", "TEMP", "TMP", "USERPROFILE", "APPDATA", "LOCALAPPDATA")

CODEX_ADAPTER = """\
## Working in Codex

You run in the Codex CLI. The rules above were written for Claude Code; read them like this:

- The tools named `mcp__drawcad__<name>` are the tools of the MCP server `drawcad`; call
  `<name>` on that server.
- "Read a file" means: look at it. For images (drawing pages, pictures) use your image viewer
  (`view_image`) or `zoom_drawing`; for text files you may print them with a read-only command.
- "Load the skill X" means: follow the section "Skill: X" below; it is already here.
- The sandbox is read-only. Never try to write files or run Python yourself: every change to
  analysis.json or model.py goes through `write_analysis`, `write_model` or `edit_model`, and
  every build, check and measurement through the drawcad tools.
- Nobody can answer questions during the run. Keep going until the task is finished.
"""

INSTALL_HELP = (
    "ChatGPT is used through the Codex CLI, signed in with your ChatGPT account (Plus, Pro, "
    "Business, Edu or Enterprise). No API key is needed. Install it once:\n"
    "    npm install -g @openai/codex\n"
    "or download Codex from https://developers.openai.com/codex.\n"
    "Then press Sign in, and Check again."
)
LOGIN_HELP = (
    "Codex is installed but not signed in. Press Sign in and choose 'Sign in with ChatGPT' in "
    "the browser, then press Check again."
)
NOT_SUBSCRIPTION_HELP = (
    "Codex is signed in with an API key. DrawCAD uses your ChatGPT subscription and never an "
    "API key: run `codex logout`, then sign in again with 'Sign in with ChatGPT'."
)

Runner = Callable[[list[str]], subprocess.CompletedProcess]


@dataclass
class CodexSettings:
    executable: str | None = None
    command: list[str] | None = None  # full launcher, overrides executable (tests)
    model: str = DEFAULT_CHATGPT_MODEL
    effort: str = "high"
    python: str = sys.executable
    build_timeout_s: float = 60.0


# --- environment --------------------------------------------------------------


def clean_codex_environment(base: dict[str, str] | None = None) -> dict[str, str]:
    env = dict(os.environ if base is None else base)
    for key in BLOCKED_ENV:
        env.pop(key, None)
    return env


def _native_from_npm_shim(shim: Path) -> str | None:
    """npm installs codex.cmd; the real codex.exe sits in the package's vendor folder.

    Starting the .exe directly avoids cmd.exe re-quoting the JSON arguments.
    """
    package = shim.parent / "node_modules" / "@openai" / "codex"
    for exe in sorted(package.glob("vendor/*/codex/codex.exe")) + sorted(
        package.glob("vendor/*/codex/codex")
    ):
        if exe.is_file():
            return str(exe)
    return None


def find_codex(configured: str | None = None) -> str | None:
    candidates: list[str] = []
    if configured:
        candidates.append(configured)
    for name in ("codex.exe", "codex"):
        found = shutil.which(name)
        if found:
            candidates.append(found)
    home = Path.home()
    candidates += [
        str(home / ".local" / "bin" / "codex.exe"),
        str(home / ".local" / "bin" / "codex"),
        str(home / "AppData" / "Roaming" / "npm" / "codex.cmd"),
    ]
    for c in candidates:
        path = Path(c)
        if not path.is_file():
            continue
        if path.suffix.lower() in (".cmd", ".ps1", ".bat"):
            return _native_from_npm_shim(path) or c
        return c
    return None


def _default_runner(cmd: list[str]) -> subprocess.CompletedProcess:
    flags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    return subprocess.run(
        cmd,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
        creationflags=flags,
        env=clean_codex_environment(),
    )


def check_codex_environment(
    configured_path: str | None = None, runner: Runner = _default_runner
) -> EnvironmentStatus:
    exe = find_codex(configured_path)
    if exe is None:
        return EnvironmentStatus(False, "not_installed", INSTALL_HELP)
    try:
        proc = runner([exe, "--version"])
    except (OSError, subprocess.SubprocessError) as exc:
        return EnvironmentStatus(
            False, "error", f"Codex could not be started: {exc}", executable=exe
        )
    match = re.search(r"(\d+\.\d+\.\d+)", proc.stdout or "")
    if proc.returncode != 0 or not match:
        return EnvironmentStatus(
            False,
            "error",
            f"`codex --version` failed: {(proc.stderr or '').strip()}",
            executable=exe,
        )
    version = match.group(1)
    try:
        proc = runner([exe, "login", "status"])
    except (OSError, subprocess.SubprocessError) as exc:
        return EnvironmentStatus(
            False, "error", f"`codex login status` failed: {exc}", version=version, executable=exe
        )
    text = f"{proc.stdout or ''}\n{proc.stderr or ''}".lower()
    common = {"version": version, "executable": exe}
    if "chatgpt" in text and proc.returncode == 0:
        return EnvironmentStatus(
            True, "", "Codex is ready.", auth_method="ChatGPT account", **common
        )
    if "api key" in text and proc.returncode == 0:
        return EnvironmentStatus(
            False, "not_subscription", NOT_SUBSCRIPTION_HELP, auth_method="API key", **common
        )
    return EnvironmentStatus(False, "not_logged_in", LOGIN_HELP, **common)


def open_codex_login(exe: str) -> None:
    """Open a console window running `codex login` (sign in with ChatGPT in the browser)."""
    env = clean_codex_environment()
    if sys.platform == "win32":
        subprocess.Popen([exe, "login"], creationflags=subprocess.CREATE_NEW_CONSOLE, env=env)
    else:
        subprocess.Popen([exe, "login"], env=env)


# --- prompt and command -----------------------------------------------------


def _skill_text(name: str) -> str:
    path = KNOWLEDGE_DIR / ".claude" / "skills" / name / "SKILL.md"
    text = path.read_text(encoding="utf-8")
    if text.startswith("---"):  # drop the YAML front matter
        end = text.find("\n---", 3)
        if end != -1:
            text = text[end + 4 :]
    return f"## Skill: {name}\n\n{text.strip()}\n"


def prompt_for_codex(phase: str, task: str) -> str:
    """Phase rules, the Codex adapter and the phase's skills, then the task."""
    parts = [
        (PROMPTS_DIR / "_common.md").read_text(encoding="utf-8").strip(),
        (PROMPTS_DIR / f"{phase}.md").read_text(encoding="utf-8").strip(),
        CODEX_ADAPTER,
        *(_skill_text(s) for s in PHASE_SKILLS.get(phase, ())),
        "# Task\n\n" + task.strip(),
    ]
    return "\n\n".join(parts) + "\n"


def _toml(value) -> str:
    """A TOML value for `-c key=value` (JSON strings and arrays are valid TOML)."""
    if isinstance(value, dict):
        return "{" + ", ".join(f"{k} = {_toml(v)}" for k, v in value.items()) + "}"
    return json.dumps(value, ensure_ascii=False)


def mcp_overrides(project_dir: Path, phase: str, settings: CodexSettings) -> list[str]:
    args = [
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
    ]
    env = {k: os.environ[k] for k in FORWARD_ENV if os.environ.get(k)}
    pairs = [
        ("mcp_servers.drawcad.command", settings.python),
        ("mcp_servers.drawcad.args", args),
        ("mcp_servers.drawcad.startup_timeout_sec", 60),
        # a build with views or the export round trip can take minutes on a big part
        ("mcp_servers.drawcad.tool_timeout_sec", max(300, int(settings.build_timeout_s * 5))),
    ]
    if env:
        pairs.append(("mcp_servers.drawcad.env", env))
    out: list[str] = []
    for key, value in pairs:
        out += ["-c", f"{key}={_toml(value)}"]
    return out


def build_codex_command(
    exe: str | list[str], job: AgentJob, settings: CodexSettings, images: list[Path]
) -> list[str]:
    project_dir = Path(job.project_dir).resolve()
    cmd = [
        *([exe] if isinstance(exe, str) else exe),
        "exec",
        "--json",
        "--skip-git-repo-check",
        "--sandbox",
        "read-only",
        "-C",
        str(project_dir),
        "--model",
        settings.model,
        "-c",
        f"model_reasoning_effort={_toml(settings.effort)}",
        "-c",
        'approval_policy="never"',
        *mcp_overrides(project_dir, job.phase, settings),
    ]
    resume = not job.new_session and job.session_id
    if not resume:
        cmd += [f"--image={p}" for p in images]
    if resume:
        cmd += ["resume", str(job.session_id)]
    cmd.append("-")  # the prompt comes on stdin
    return cmd


# --- output parser ----------------------------------------------------------


def _content_text(result) -> str:
    if not isinstance(result, dict):
        return "" if result is None else str(result)
    parts = []
    for block in result.get("content") or []:
        if isinstance(block, dict) and block.get("type") == "text":
            parts.append(str(block.get("text", "")))
        elif isinstance(block, dict) and block.get("type") == "image":
            parts.append("[image]")
    return "\n".join(parts)


class CodexParser:
    """Turns `codex exec --json` lines into AgentEvents. Unknown lines are ignored."""

    def __init__(self) -> None:
        self.thread_id: str | None = None
        self.last_message = ""
        self.last_error: str | None = None
        self._started_calls: set[str] = set()

    def __call__(self, line: str) -> list[AgentEvent]:
        line = line.strip()
        if not line:
            return []
        try:
            msg = json.loads(line)
        except json.JSONDecodeError:
            return []
        if not isinstance(msg, dict):
            return []
        kind = msg.get("type")
        if kind == "thread.started":
            self.thread_id = str(msg.get("thread_id") or "")
            return [SessionStarted(self.thread_id, msg.get("model", ""), True, "codex")]
        if kind in ("item.started", "item.updated", "item.completed"):
            return self._item(kind, msg.get("item") or {})
        if kind == "turn.completed":
            return [Finished(True, "success", self.thread_id, None, self.last_message)]
        if kind == "turn.failed":
            error = (msg.get("error") or {}).get("message") or "the turn failed"
            self.last_error = str(error)
            return [Finished(False, "error", self.thread_id, None, str(error))]
        if kind == "error":
            text = str(msg.get("message") or "error")
            match = re.search(r"reconnecting\D*(\d+)\s*/\s*(\d+)", text, re.IGNORECASE)
            if match:
                return [Retry(int(match.group(1)), int(match.group(2)), text, 0)]
            if "limit" in text.lower():
                return [Retry(0, 0, "rate_limit: " + text, 0)]
            self.last_error = text
            return []
        return []

    def _item(self, kind: str, item: dict) -> list[AgentEvent]:
        itype = item.get("type") or item.get("item_type")
        item_id = str(item.get("id") or "")
        if itype == "agent_message" and kind == "item.completed":
            text = str(item.get("text") or "").strip()
            if text:
                self.last_message = text
                return [AssistantText(text)]
            return []
        if itype == "mcp_tool_call":
            events: list[AgentEvent] = []
            name = str(item.get("tool") or "?")
            if item.get("server") not in (None, "drawcad"):
                name = f"{item.get('server')}.{name}"
            if item_id not in self._started_calls:
                self._started_calls.add(item_id)
                args = item.get("arguments")
                if isinstance(args, str):
                    try:
                        args = json.loads(args)
                    except json.JSONDecodeError:
                        args = {"raw": args}
                events.append(ToolCall(item_id, name, args if isinstance(args, dict) else {}))
            if kind == "item.completed":
                error = item.get("error")
                if error:
                    text = str(error.get("message") if isinstance(error, dict) else error)
                    events.append(ToolResult(item_id, text, True))
                else:
                    result = item.get("result")
                    is_error = bool(isinstance(result, dict) and result.get("is_error"))
                    is_error = is_error or item.get("status") == "failed"
                    events.append(ToolResult(item_id, _content_text(result), is_error))
            return events
        if itype == "command_execution" and kind == "item.completed":
            return [ToolCall(item_id, "shell", {"command": str(item.get("command") or "")})]
        if itype == "error" and kind == "item.completed":
            self.last_error = str(item.get("message") or "")
        return []


# --- runner -----------------------------------------------------------------


class CodexCliRunner(AgentRunner):
    provider = "chatgpt"
    display_name = "ChatGPT"

    def __init__(self, settings: CodexSettings | None = None):
        self.settings = settings or CodexSettings()

    def check_environment(self) -> EnvironmentStatus:
        return check_codex_environment(self.settings.executable)

    def open_login(self, status: EnvironmentStatus) -> None:
        if status.executable:
            open_codex_login(status.executable)

    def start(self, job: AgentJob, on_event: Callable[[AgentEvent], None]) -> AgentRun:
        exe: str | list[str] | None = self.settings.command or find_codex(self.settings.executable)
        if exe is None:
            raise FileNotFoundError("Codex (codex) was not found")
        project_dir = Path(job.project_dir).resolve()
        images: list[Path] = []
        if job.phase in IMAGE_PHASES:
            from drawcad.core.project import Project

            images = Project(project_dir).input_images()[:8]
        cmd = build_codex_command(exe, job, self.settings, images)
        codex_job = AgentJob(
            job.phase,
            project_dir,
            prompt_for_codex(job.phase, job.prompt),
            session_id=job.session_id,
            new_session=job.new_session,
        )
        (project_dir / ".drawcad").mkdir(parents=True, exist_ok=True)
        (project_dir / ".drawcad" / f"prompt-codex-{job.phase}.md").write_text(
            codex_job.prompt, encoding="utf-8"
        )
        proc, log_file = spawn(cmd, project_dir, codex_job, clean_codex_environment())
        return ClaudeRun(proc, codex_job, log_file, on_event, CodexParser(), "Codex")
