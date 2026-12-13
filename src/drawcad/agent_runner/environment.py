"""Check that Claude Code is installed, recent enough and signed in."""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
from collections.abc import Callable
from pathlib import Path

from drawcad.agent_runner.base import EnvironmentStatus

# --permission-prompts needs 2.1.259, loginExpiresAt in `auth status` needs 2.1.318
MIN_VERSION = (2, 1, 318)
SUBSCRIPTION_METHODS = {"claude.ai", "oauth_token"}

INSTALL_HELP = (
    "Claude Code is not installed. Open PowerShell and run:\n"
    "    irm https://claude.ai/install.ps1 | iex\n"
    "or install it with:\n"
    "    winget install Anthropic.ClaudeCode\n"
    "Then press Check again."
)
LOGIN_HELP = (
    "Claude Code is installed but not signed in. Press Sign in, finish the sign-in in the "
    "browser with your Claude subscription (Pro, Max, Team or Enterprise), then press Check "
    "again."
)
NOT_SUBSCRIPTION_HELP = (
    "Claude Code is signed in with {method}. DrawCAD is meant to use your Claude "
    "subscription and never an API key. Run `claude auth logout`, then sign in again with "
    "your Claude account."
)
TOO_OLD_HELP = (
    "Claude Code {found} is too old; DrawCAD needs {needed} or later. Run `claude update`."
)

Runner = Callable[[list[str]], subprocess.CompletedProcess]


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
        env=clean_environment(),
    )


# variables that would make Claude Code use an API key or another provider
BLOCKED_ENV = (
    "ANTHROPIC_API_KEY",
    "ANTHROPIC_AUTH_TOKEN",
    "ANTHROPIC_BASE_URL",
    "CLAUDE_CODE_USE_BEDROCK",
    "CLAUDE_CODE_USE_VERTEX",
    "CLAUDE_CODE_USE_FOUNDRY",
)


def clean_environment(base: dict[str, str] | None = None) -> dict[str, str]:
    env = dict(os.environ if base is None else base)
    for key in BLOCKED_ENV:
        env.pop(key, None)
    return env


def find_claude(configured: str | None = None) -> str | None:
    candidates = []
    if configured:
        candidates.append(configured)
    found = shutil.which("claude")
    if found:
        candidates.append(found)
    home = Path.home()
    candidates += [
        str(home / ".local" / "bin" / "claude.exe"),
        str(home / ".local" / "bin" / "claude"),
    ]
    for c in candidates:
        if c and Path(c).is_file():
            return c
    return None


def parse_version(text: str) -> tuple[int, int, int] | None:
    match = re.search(r"(\d+)\.(\d+)\.(\d+)", text)
    return tuple(int(g) for g in match.groups()) if match else None  # type: ignore[return-value]


def _fmt(v: tuple[int, int, int]) -> str:
    return ".".join(str(x) for x in v)


def check_environment(
    configured_path: str | None = None, runner: Runner = _default_runner
) -> EnvironmentStatus:
    exe = find_claude(configured_path)
    if exe is None:
        return EnvironmentStatus(False, "not_installed", INSTALL_HELP)

    try:
        proc = runner([exe, "--version"])
    except (OSError, subprocess.SubprocessError) as exc:
        return EnvironmentStatus(
            False, "error", f"Claude Code could not be started: {exc}", executable=exe
        )
    version = parse_version(proc.stdout)
    if proc.returncode != 0 or version is None:
        return EnvironmentStatus(
            False, "error", f"`claude --version` failed: {proc.stderr.strip()}", executable=exe
        )
    if version < MIN_VERSION:
        return EnvironmentStatus(
            False,
            "too_old",
            TOO_OLD_HELP.format(found=_fmt(version), needed=_fmt(MIN_VERSION)),
            version=_fmt(version),
            executable=exe,
        )

    try:
        proc = runner([exe, "auth", "status"])
    except (OSError, subprocess.SubprocessError) as exc:
        return EnvironmentStatus(
            False,
            "error",
            f"`claude auth status` failed: {exc}",
            version=_fmt(version),
            executable=exe,
        )
    try:
        status = json.loads(proc.stdout or "{}")
    except json.JSONDecodeError:
        status = {}
    method = status.get("authMethod")
    common = {
        "version": _fmt(version),
        "executable": exe,
        "auth_method": method,
        "login_expires_at": status.get("loginExpiresAt"),
    }

    if proc.returncode != 0 or method in (None, "none"):
        return EnvironmentStatus(False, "not_logged_in", LOGIN_HELP, **common)
    if method not in SUBSCRIPTION_METHODS:
        return EnvironmentStatus(
            False, "not_subscription", NOT_SUBSCRIPTION_HELP.format(method=method), **common
        )
    return EnvironmentStatus(True, "", "Claude Code is ready.", **common)


def open_login_console(exe: str) -> None:
    """Open a console window running `claude auth login` (Windows)."""
    if sys.platform == "win32":
        subprocess.Popen(
            [exe, "auth", "login"],
            creationflags=subprocess.CREATE_NEW_CONSOLE,
            env=clean_environment(),
        )
    else:
        subprocess.Popen([exe, "auth", "login"], env=clean_environment())
