"""Create the agent runner for the AI the user chose in the settings."""

from __future__ import annotations

import sys

from drawcad.agent_runner.base import AgentRunner
from drawcad.app.settings import AppSettings

PROVIDERS = {"claude": "Claude (Claude Code)", "chatgpt": "ChatGPT (Codex CLI)"}


def make_runner(settings: AppSettings) -> AgentRunner:
    if settings.ai_provider == "chatgpt":
        from drawcad.agent_runner.codex_cli import CodexCliRunner, CodexSettings

        return CodexCliRunner(
            CodexSettings(
                executable=settings.codex_path,
                model=settings.chatgpt_model,
                effort=settings.chatgpt_effort,
                python=sys.executable,
                build_timeout_s=settings.build_timeout_s,
            )
        )
    from drawcad.agent_runner.claude_cli import ClaudeCliRunner, ClaudeSettings

    return ClaudeCliRunner(
        ClaudeSettings(
            executable=settings.claude_path,
            model=settings.model,
            effort=settings.effort,
            python=sys.executable,
            build_timeout_s=settings.build_timeout_s,
        )
    )
