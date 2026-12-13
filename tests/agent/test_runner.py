import json
import subprocess
import sys
import time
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
from drawcad.agent_runner.claude_cli import ClaudeCliRunner, ClaudeSettings, build_command
from drawcad.agent_runner.environment import check_environment, clean_environment, parse_version
from drawcad.agent_runner.stream_parser import parse_line
from drawcad.core.project import Project

CLAUDE_FIXTURES = Path(__file__).parents[1] / "fixtures" / "claude"
FAKE = CLAUDE_FIXTURES / "fake_claude.py"


# --- stream parser ---------------------------------------------------------


def test_parser_maps_a_model_run():
    events = []
    for line in (CLAUDE_FIXTURES / "model_run.jsonl").read_text(encoding="utf-8").splitlines():
        events += parse_line(line)
    kinds = [type(e).__name__ for e in events]
    assert kinds == [
        "SessionStarted",
        "AssistantText",
        "ToolCall",
        "ToolResult",
        "Retry",
        "ToolCall",
        "ToolResult",
        "Finished",
    ]
    assert events[0].tools_ok and events[0].session_id.startswith("1111")
    assert events[2] == ToolCall("toolu_1", "write_model", {"source": "...", "step": "F1 base"})
    assert events[3] == ToolResult("toolu_1", "Saved model.py as version 0002 (F1 base).", False)
    assert events[4] == Retry(1, 10, "rate_limit", 2000)
    assert events[6].text.startswith("PASS")
    assert events[-1].ok and events[-1].turns == 6


def test_parser_ignores_garbage():
    assert parse_line("not json") == []
    assert parse_line("") == []
    assert parse_line('{"type":"user","message":{"content":"plain"}}') == []


def test_parser_error_result():
    line = (CLAUDE_FIXTURES / "max_turns.jsonl").read_text(encoding="utf-8").splitlines()[1]
    (event,) = parse_line(line)
    assert isinstance(event, Finished)
    assert not event.ok and event.subtype == "error_max_turns"
    assert event.text == "error_max_turns" and event.permission_denials == 1


# --- environment -----------------------------------------------------------


def _runner(version_out="2.1.340 (Claude Code)", auth=None, auth_code=0):
    def run(cmd):
        if cmd[1] == "--version":
            return subprocess.CompletedProcess(cmd, 0, version_out, "")
        return subprocess.CompletedProcess(cmd, auth_code, json.dumps(auth or {}), "")

    return run


@pytest.fixture
def exe(tmp_path):
    f = tmp_path / "claude.exe"
    f.write_text("", encoding="utf-8")
    return str(f)


def test_environment_ready(exe):
    status = check_environment(
        exe, _runner(auth={"authMethod": "claude.ai", "loginExpiresAt": None})
    )
    assert status.ok and status.version == "2.1.340" and status.auth_method == "claude.ai"


def test_environment_problems(exe):
    assert check_environment(exe, _runner("2.1.100 (Claude Code)")).problem == "too_old"
    assert check_environment(exe, _runner(auth={"authMethod": "none"}, auth_code=1)).problem == (
        "not_logged_in"
    )
    status = check_environment(exe, _runner(auth={"authMethod": "api_key"}))
    assert status.problem == "not_subscription" and "api_key" in status.message


def test_environment_not_installed(monkeypatch, tmp_path):
    monkeypatch.setattr("drawcad.agent_runner.environment.find_claude", lambda c=None: None)
    assert check_environment(None).problem == "not_installed"


def test_parse_version_and_clean_environment():
    assert parse_version("2.1.318 (Claude Code)") == (2, 1, 318)
    env = clean_environment({"ANTHROPIC_API_KEY": "x", "PATH": "p", "CLAUDE_CODE_USE_BEDROCK": "1"})
    assert env == {"PATH": "p"}


# --- command and process ---------------------------------------------------


def test_command_uses_subscription_safe_flags(tmp_path):
    job = AgentJob("model", tmp_path, "task", session_id="abc", new_session=False)
    cmd = build_command("claude", job, ClaudeSettings(), tmp_path / "mcp.json", tmp_path / "s.md")
    assert "--bare" not in cmd
    assert cmd[cmd.index("--resume") + 1] == "abc" and "--session-id" not in cmd
    assert cmd[cmd.index("--tools") + 1] == "Read,Skill"
    assert cmd[cmd.index("--permission-mode") + 1] == "dontAsk"
    assert cmd[cmd.index("--max-turns") + 1] == "150"
    assert "--strict-mcp-config" in cmd and "--verbose" in cmd


def _run(tmp_path, monkeypatch, stream, phase="model", **env):
    project = Project.create(tmp_path, "run", inputs=[])
    record = tmp_path / "record.json"
    monkeypatch.setenv("FAKE_CLAUDE_STREAM", str(CLAUDE_FIXTURES / stream))
    monkeypatch.setenv("FAKE_CLAUDE_RECORD", str(record))
    monkeypatch.setenv("ANTHROPIC_API_KEY", "must-not-leak")
    for k, v in env.items():
        monkeypatch.setenv(k, v)
    runner = ClaudeCliRunner(ClaudeSettings(command=[sys.executable, str(FAKE)]))
    events = []
    job = AgentJob(phase, project.root, "Model the part.", session_id="sess-1")
    run = runner.start(job, events.append)
    return project, run, events, record


def test_run_streams_events_and_returns_result(tmp_path, monkeypatch):
    project, run, events, record = _run(tmp_path, monkeypatch, "model_run.jsonl")
    result = run.wait(timeout=30)
    assert result.ok and "7 dimensions verified" in result.message
    assert any(isinstance(e, AssistantText) for e in events)
    seen = json.loads(record.read_text(encoding="utf-8"))
    assert seen["stdin"] == "Model the part."
    assert not seen["has_api_key"]
    assert seen["argv"][seen["argv"].index("--session-id") + 1] == "sess-1"
    mcp = json.loads((project.root / ".drawcad" / "mcp.json").read_text(encoding="utf-8"))
    assert mcp["mcpServers"]["drawcad"]["args"][-3] == "model"
    system = (project.root / ".drawcad" / "system-model.md").read_text(encoding="utf-8")
    assert system.startswith("# DrawCAD") and "# Phase: model" in system
    logs = list((project.root / "logs").glob("agent-*-model.jsonl"))
    assert len(logs) == 1 and len(logs[0].read_text(encoding="utf-8").splitlines()) == 9


def test_run_aborts_when_tools_are_missing(tmp_path, monkeypatch):
    _, run, events, _ = _run(tmp_path, monkeypatch, "tools_missing.jsonl", FAKE_CLAUDE_SLEEP="30")
    result = run.wait(timeout=20)
    assert not result.ok and "DrawCAD tools did not start" in result.message
    assert isinstance(events[0], SessionStarted) and not events[0].tools_ok


def test_run_reports_error_result(tmp_path, monkeypatch):
    _, run, _, _ = _run(tmp_path, monkeypatch, "max_turns.jsonl", FAKE_CLAUDE_EXIT="1")
    result = run.wait(timeout=20)
    assert not result.ok and result.message == "error_max_turns"


def test_cancel_stops_the_process(tmp_path, monkeypatch):
    _, run, _, _ = _run(tmp_path, monkeypatch, "max_turns.jsonl", FAKE_CLAUDE_SLEEP="30")
    time.sleep(0.5)
    started = time.monotonic()
    run.cancel()
    result = run.wait(timeout=20)
    assert result.cancelled and time.monotonic() - started < 15


def test_every_phase_has_a_prompt_and_skills_have_frontmatter():
    from drawcad.agent_runner.claude_cli import KNOWLEDGE_DIR, PROMPTS_DIR
    from drawcad.agent_tools.tools import PHASES

    for phase in PHASES:
        assert (PROMPTS_DIR / f"{phase}.md").read_text(encoding="utf-8").startswith("# Phase:")
    skills = sorted(
        p.parent.name for p in (KNOWLEDGE_DIR / ".claude" / "skills").glob("*/SKILL.md")
    )
    assert skills == [
        "build123d-modeling",
        "drawcad-contract",
        "estimating-missing",
        "reading-drawings",
    ]
    for name in skills:
        text = (KNOWLEDGE_DIR / ".claude" / "skills" / name / "SKILL.md").read_text(
            encoding="utf-8"
        )
        assert text.startswith(f"---\nname: {name}\ndescription: ")


def test_tasks(tmp_path):
    from drawcad.agent_runner import tasks

    project = Project.create(tmp_path, "Bracket", inputs=[], note="machining, AlMgSi1")
    text = tasks.analysis_task(project)
    assert "technical drawing" in text and "AlMgSi1" in text
    assert "I1, I3" in tasks.estimate_task(["I1", "I3"])
    assert "attempt 2 of 3" in tasks.repair_task("FAIL: 6/7", 2, 3)
    assert "restored version 0004" in tasks.edit_task("wall 3 mm", restored_from="0004")
