import pytest

pytest.importorskip("PySide6")

from drawcad.agent_runner.base import AssistantText, Retry, SessionStarted, ToolCall, ToolResult  # noqa: E402
from drawcad.ui.bridge import describe_event  # noqa: E402


def test_tool_calls_are_described_in_plain_language():
    assert describe_event(ToolCall("1", "write_model", {"step": "F2 holes"})) == (
        "Writing the model: F2 holes",
        "tool",
    )
    assert (
        describe_event(ToolCall("2", "Read", {"file_path": "C:\\p\\input\\pages\\page-01.png"}))[0]
        == "Reading page-01.png"
    )
    assert describe_event(ToolCall("3", "unknown_tool", {})) == ("", "")


def test_results_retries_and_failures():
    assert describe_event(ToolResult("1", "PASS: 7/7 dimensions\nmore", False)) == (
        "PASS: 7/7 dimensions",
        "result",
    )
    assert describe_event(ToolResult("1", "model.py breaks the contract", True))[1] == "error"
    text, kind = describe_event(
        ToolResult("1", "analysis.json is not valid:\n- views.0.type: bad\n- D2: oops", True)
    )
    assert kind == "error" and "views.0.type: bad" in text and "D2: oops" in text
    text, kind = describe_event(Retry(2, 10, "rate_limit", 4000))
    assert "rate_limit" in text and "4 s" in text and kind == "error"
    assert describe_event(SessionStarted("s", "m", False))[1] == "error"
    assert describe_event(AssistantText("Reading the drawing.")) == (
        "Reading the drawing.",
        "claude",
    )
