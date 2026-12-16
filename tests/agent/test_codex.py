"""ChatGPT through the Codex CLI: parser, command, environment check, a fake run."""

import json
import sys
from pathlib import Path

import pytest

from drawcad.agent_runner.base import (
    AgentJob,
    AssistantText,
    Finished,
    Retry,
    SessionStarted,
    ToolCall,
    ToolResult,
)
from drawcad.agent_runner.codex_cli import (
    CodexCliRunner,
    CodexParser,
    CodexSettings,
    build_codex_command,
    check_codex_environment,
    clean_codex_environment,
    find_codex,
    prompt_for_codex,
)
from drawcad.app.runners import make_runner
from drawcad.app.settings import AppSettings
from drawcad.core.project import Project

FIXTURES = Path(__file__).parents[1] / "fixtures" / "codex"
FAKE = FIXTURES / "fake_codex.py"


def _parse(name: str):
    parser = CodexParser()
    events = []
    for line in (FIXTURES / name).read_text(encoding="utf-8").splitlines():
        events += parser(line)
    return parser, events


def test_parser_maps_a_model_run():
    parser, events = _parse("model_run.jsonl")
    kinds = [type(e).__name__ for e in events]
    assert kinds == [
        "SessionStarted",
        "AssistantText",
        "ToolCall",
        "ToolResult",
        "Retry",
        "ToolCall",
        "ToolCall",
        "ToolResult",
        "AssistantText",
        "Finished",
    ]
    assert events[0] == SessionStarted("0199a213-81c0-7800-8aa1-bbab2a035a53", "", True, "codex")
    assert events[2] == ToolCall("item_2", "write_model", {"source": "...", "step": "F1 base"})
    assert events[3] == ToolResult("item_2", "Saved model.py as version 0002 (F1 base).", False)
    assert events[4] == Retry(1, 5, "Reconnecting... 1/5", 0)
    assert events[5] == ToolCall("item_3", "shell", {"command": "cat analysis.json"})
    assert events[7].is_error and "no analysis.json" in events[7].text
    assert isinstance(events[8], AssistantText)
    final = events[-1]
    assert isinstance(final, Finished) and final.ok
    assert final.session_id == parser.thread_id and final.text.startswith("PASS")


def test_parser_turn_failed_and_garbage():
    parser, events = _parse("turn_failed.jsonl")
    assert isinstance(events[1], Retry) and "usage limit" in events[1].error
    assert isinstance(events[-1], Finished) and not events[-1].ok
    assert "usage limit" in events[-1].text
    assert parser("not json") == [] and parser("") == [] and parser("[1]") == []


def test_prompt_contains_rules_adapter_and_skills():
    text = prompt_for_codex("model", "Model the part 'x'.")
    assert "# Phase: model" in text
    assert "## Working in Codex" in text
    assert "## Skill: build123d-modeling" in text and "## Skill: drawcad-contract" in text
    assert "---\nname:" not in text  # front matter of the skills removed
    assert text.rstrip().endswith("Model the part 'x'.")
    analysis = prompt_for_codex("analysis", "Analyse.")
    assert "## Skill: reading-drawings" in analysis
    assert "build123d-modeling" not in analysis.split("# Task")[0].split("## Working")[1]


def test_command_new_and_resumed(tmp_path):
    settings = CodexSettings(model="gpt-6.3-astra", effort="xhigh", python="/py/python")
    job = AgentJob("analysis", tmp_path, "x", session_id="ignored", new_session=True)
    img = tmp_path / "page-01.png"
    cmd = build_codex_command("codex", job, settings, [img])
    assert cmd[:3] == ["codex", "exec", "--json"]
    assert cmd[cmd.index("--sandbox") + 1] == "read-only"
    assert cmd[cmd.index("--model") + 1] == "gpt-6.3-astra"
    assert 'model_reasoning_effort="xhigh"' in cmd
    assert 'approval_policy="never"' in cmd
    assert 'mcp_servers.drawcad.command="/py/python"' in cmd
    args = next(c for c in cmd if c.startswith("mcp_servers.drawcad.args="))
    parsed = json.loads(args.split("=", 1)[1])
    assert parsed[parsed.index("--phase") + 1] == "analysis"
    assert parsed[parsed.index("--project") + 1] == str(tmp_path.resolve())
    assert f"--image={img}" in cmd
    assert cmd[-1] == "-" and "resume" not in cmd

    resumed = AgentJob("repair", tmp_path, "x", session_id="thread-1", new_session=False)
    cmd = build_codex_command("codex", resumed, settings, [img])
    assert cmd[-3:] == ["resume", "thread-1", "-"]
    assert not any(c.startswith("--image") for c in cmd)


@pytest.fixture
def fake_exe(tmp_path):
    if sys.platform == "win32":
        exe = tmp_path / "codex.bat"
        exe.write_text(f'@"{sys.executable}" "{FAKE}" %*\n', encoding="utf-8")
    else:
        exe = tmp_path / "codex"
        exe.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{FAKE}" "$@"\n', encoding="utf-8")
        exe.chmod(0o755)
    return str(exe)


@pytest.mark.parametrize(
    ("login", "ok", "problem"),
    [
        ("chatgpt", True, ""),
        ("apikey", False, "not_subscription"),
        ("none", False, "not_logged_in"),
    ],
)
def test_environment(fake_exe, monkeypatch, login, ok, problem):
    monkeypatch.setenv("FAKE_CODEX_LOGIN", login)
    status = check_codex_environment(fake_exe)
    assert status.ok is ok and status.problem == problem
    assert status.version == "0.140.0"


def test_environment_not_installed(monkeypatch, tmp_path):
    monkeypatch.setenv("PATH", str(tmp_path))
    monkeypatch.setattr(Path, "home", lambda: tmp_path)
    assert find_codex(None) is None
    status = check_codex_environment(None)
    assert status.problem == "not_installed" and "npm install -g @openai/codex" in status.message


def test_npm_shim_resolves_to_native_exe(tmp_path):
    shim = tmp_path / "codex.cmd"
    shim.write_text("@echo off\n", encoding="utf-8")
    native = tmp_path / "node_modules/@openai/codex/vendor/x86_64-pc-windows-msvc/codex/codex.exe"
    native.parent.mkdir(parents=True)
    native.write_bytes(b"")
    assert find_codex(str(shim)) == str(native)


def test_api_key_is_removed_from_environment():
    env = clean_codex_environment({"OPENAI_API_KEY": "sk", "PATH": "/bin"})
    assert env == {"PATH": "/bin"}


def test_run_with_fake_codex(tmp_path, monkeypatch):
    project = Project.create(tmp_path, "part", [])
    record = tmp_path / "record.json"
    monkeypatch.setenv("FAKE_CODEX_STREAM", str(FIXTURES / "model_run.jsonl"))
    monkeypatch.setenv("FAKE_CODEX_RECORD", str(record))
    monkeypatch.setenv("OPENAI_API_KEY", "sk-should-not-be-used")
    runner = CodexCliRunner(CodexSettings(command=[sys.executable, str(FAKE)]))
    events = []
    run = runner.start(AgentJob("model", project.root, "Model it.", "u", True), events.append)
    result = run.wait(60)
    assert result.ok and result.session_id == "0199a213-81c0-7800-8aa1-bbab2a035a53"
    assert result.message.startswith("PASS")
    seen = json.loads(record.read_text(encoding="utf-8"))
    assert not seen["has_api_key"]
    assert "## Working in Codex" in seen["stdin"] and seen["stdin"].rstrip().endswith("Model it.")
    assert any(isinstance(e, ToolCall) and e.name == "write_model" for e in events)
    assert list((project.root / "logs").glob("agent-*-model.jsonl"))


def test_failed_turn_is_a_failed_result(tmp_path, monkeypatch):
    project = Project.create(tmp_path, "part", [])
    monkeypatch.setenv("FAKE_CODEX_STREAM", str(FIXTURES / "turn_failed.jsonl"))
    runner = CodexCliRunner(CodexSettings(command=[sys.executable, str(FAKE)]))
    result = runner.start(AgentJob("model", project.root, "x", "u", True), lambda e: None).wait(60)
    assert not result.ok and "usage limit" in result.message


def test_factory_picks_the_ai_and_its_model():
    claude = make_runner(AppSettings(ai_provider="claude", model="sonnet", effort="max"))
    assert claude.provider == "claude" and claude.settings.model == "sonnet"
    assert claude.settings.effort == "max"
    gpt = make_runner(AppSettings(ai_provider="chatgpt"))
    assert gpt.provider == "chatgpt" and gpt.display_name == "ChatGPT"
    assert gpt.settings.model == "gpt-6.3-astra" and gpt.settings.effort == "high"
    custom = make_runner(AppSettings(ai_provider="chatgpt", chatgpt_model="gpt-6.2-sol"))
    assert custom.settings.model == "gpt-6.2-sol"
