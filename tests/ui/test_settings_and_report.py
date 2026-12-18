"""Settings tabs, sign-in status, units, themes and the problem report."""

import json
import shutil
import zipfile
from pathlib import Path

import pytest

pytest.importorskip("PySide6")

from PySide6.QtWidgets import QApplication  # noqa: E402

from drawcad.agent_runner.base import AgentRunner, EnvironmentStatus  # noqa: E402
from drawcad.app.settings import AppSettings  # noqa: E402
from drawcad.core.analysis_schema import load_analysis  # noqa: E402
from drawcad.core.project import Project  # noqa: E402
from drawcad.core.versions import create_version  # noqa: E402

FIXTURES = Path(__file__).parents[1] / "fixtures" / "bracket"


class FakeRunner(AgentRunner):
    def check_environment(self):
        return EnvironmentStatus(True, "", "ok", "1.0", "subscription", "x")

    def start(self, job, on_event):
        raise NotImplementedError


@pytest.fixture(scope="module")
def app():
    return QApplication.instance() or QApplication([])


def _wait(app, condition, seconds=5.0):
    import time

    end = time.monotonic() + seconds
    while time.monotonic() < end:
        app.processEvents()
        if condition():
            return True
        time.sleep(0.01)
    return False


def test_settings_show_sign_in_status_per_ai(app):
    from drawcad.ui.widgets.settings_dialog import SettingsDialog

    asked = []

    def status(provider, draft):
        asked.append((provider, draft.chatgpt_model))
        if provider == "claude":
            return EnvironmentStatus(True, "", "ok", "2.1.0", "subscription", "claude")
        return EnvironmentStatus(
            False, "not_logged_in", "Not signed in to ChatGPT", None, None, "codex"
        )

    signed = []
    d = SettingsDialog(AppSettings(), status_check=status, sign_in=lambda p, s: signed.append(p))
    assert _wait(app, lambda: len(asked) == 2 and "Checking" not in d.chatgpt.status.text())
    assert _wait(app, lambda: "Checking" not in d.claude.status.text())
    assert "Signed in" in d.claude.status.text() and "2.1.0" in d.claude.status.text()
    assert "Not signed in" in d.chatgpt.status.text()
    assert not d.chatgpt.sign_in.isHidden()
    d.chatgpt.sign_in.click()
    assert signed == ["chatgpt"] and "Sign-in opened" in d.chatgpt.status.text()

    def broken(provider, draft):
        raise RuntimeError("boom")

    d2 = SettingsDialog(AppSettings(), status_check=broken)
    assert _wait(app, lambda: "boom" in d2.claude.status.text())


def test_model_lists_and_modelling_defaults(app):
    from drawcad.ui.widgets.settings_dialog import SettingsDialog, combo_model_id

    s = AppSettings()
    d = SettingsDialog(s)
    assert d.tabs.count() == 3
    assert d.chatgpt.model.count() >= 2 and combo_model_id(d.chatgpt.model) == "gpt-6.3-astra"
    assert combo_model_id(d.claude.model) == "opus"
    d.claude.model.setCurrentIndex(d.claude.model.findData("sonnet"))
    d.units.setCurrentIndex(d.units.findData("in"))
    d.decimals.setValue(2)
    d.tolerance.setCurrentIndex(d.tolerance.findData("ISO 2768-f"))
    d.export_format.setCurrentIndex(d.export_format.findData("3mf"))
    d.export_quality.setCurrentIndex(d.export_quality.findData("fine"))
    d.check_updates.setChecked(False)
    d.theme.setCurrentIndex(d.theme.findData("light"))
    d.font_scale.setCurrentIndex(d.font_scale.findData(1.15))
    assert d.apply()  # the Claude model changed
    assert (s.model, s.units, s.decimals, s.default_tolerance) == ("sonnet", "in", 2, "ISO 2768-f")
    assert (s.export_format, s.export_quality, s.check_updates) == ("3mf", "fine", False)
    assert (s.theme, s.font_scale) == ("light", 1.15)
    d = SettingsDialog(s)
    assert not d.apply()  # appearance alone does not restart the AI


def test_light_theme_and_bigger_text():
    from drawcad.ui import theme

    dark = theme.stylesheet("dark", 1.0)
    light = theme.stylesheet("light", 1.3)
    assert "ARROW_DOWN" not in dark and "arrow-down.svg" in dark
    assert "arrow-down-light.svg" in light
    assert theme.DARK["BG"] in dark and theme.DARK["BG"] not in light
    assert "font-size: 13.0pt" in light  # 10pt * 1.3
    theme.set_theme("light")
    try:
        assert theme.current == "light" and theme.LIGHT["BG"] == theme.BG
        assert theme.LOG_COLOURS["error"] == theme.LIGHT["DANGER"]
    finally:
        theme.set_theme("dark")


def test_dimension_table_in_inches(app):
    from drawcad.ui.widgets.dimension_table import VALUE_COLUMN, DimensionTable

    analysis = load_analysis(FIXTURES / "analysis.json")
    table = DimensionTable()
    table.set_units("in", 3)
    table.show_analysis(analysis)
    assert "(in)" in table.horizontalHeaderItem(VALUE_COLUMN).text()
    dims = {d.id: d for d in analysis.dimensions if d.value and d.kind != "angle"}
    dim = next(iter(dims.values()))
    table.set_editable({dim.id})
    row = next(r for r in range(table.rowCount()) if table._row_dim(r) == dim.id)
    shown = float(table.item(row, VALUE_COLUMN).text())
    assert shown == pytest.approx(dim.value / 25.4, rel=1e-3)
    assert table.pending_changes() == {}  # rounding alone is no change
    table.item(row, VALUE_COLUMN).setText("2")
    assert table.pending_changes() == {dim.id: pytest.approx(50.8)}


def test_problem_report_zip(tmp_path):
    from drawcad.core.diagnostics import build_report

    project = Project.create(tmp_path, "bracket", [])
    shutil.copy(FIXTURES / "analysis.json", project.analysis_file)
    shutil.copy(FIXTURES / "model.py", project.model_file)
    create_version(project, "model")
    project.logs_dir.mkdir(parents=True, exist_ok=True)
    (project.logs_dir / "steps.log").write_text("2026-12-18 [error] Build failed\n", "utf-8")
    settings = AppSettings(ai_provider="chatgpt")
    from dataclasses import asdict

    target = build_report(
        tmp_path / "out" / "report.zip",
        project=project,
        settings=asdict(settings),
        ai_status="ChatGPT: signed in",
        step_log=["Reading the drawing", "Build failed: boom"],
    )
    with zipfile.ZipFile(target) as z:
        names = set(z.namelist())
        report = z.read("report.txt").decode("utf-8")
        assert json.loads(z.read("settings.json"))["chatgpt_model"] == "gpt-6.3-astra"
    assert {"project/project.json", "project/model.py", "project/logs/steps.log"} <= names
    assert any(n.startswith("project/versions/") for n in names)
    assert "gpt-6.3-astra" in report and "Build failed: boom" in report
    assert "ChatGPT: signed in" in report
    assert not any(n.startswith("project/inputs") for n in names)


def test_main_window_export_log_and_appearance(app, tmp_path, monkeypatch):
    from PySide6.QtWidgets import QFileDialog, QMessageBox

    from drawcad.ui import theme
    from drawcad.ui.main_window import MainWindow

    settings = AppSettings(projects_dir=str(tmp_path / "projects"))
    settings.save = lambda path=None: None
    w = MainWindow(settings, FakeRunner(), check_on_start=False, check_updates=False)
    target = tmp_path / "r.zip"
    monkeypatch.setattr(QFileDialog, "getSaveFileName", lambda *a, **k: (str(target), ""))
    monkeypatch.setattr(QMessageBox, "information", lambda *a, **k: None)
    w.export_log()
    assert target.exists()
    with zipfile.ZipFile(target) as z:
        assert "report.txt" in z.namelist()
    settings.theme = "light"
    try:
        w.apply_appearance()
        assert theme.current == "light"
        assert theme.LIGHT["BG"] in app.styleSheet()
    finally:
        settings.theme = "dark"
        w.apply_appearance()
    w.close()


def test_chat_can_report_a_mistake_with_the_3d_view(app, tmp_path):
    from drawcad.core.workflow import Workflow
    from drawcad.ui.bridge import WorkflowBridge
    from drawcad.ui.screens.project import ProjectScreen

    project = Project.create(tmp_path, "bracket", [])
    shutil.copy(FIXTURES / "analysis.json", project.analysis_file)
    shutil.copy(FIXTURES / "model.py", project.model_file)
    create_version(project, "model")
    bridge = WorkflowBridge()
    wf = Workflow(project, FakeRunner(), bridge)
    sent = []
    wf.start_edit = lambda text, **kw: sent.append((text, kw))
    settings = AppSettings(projects_dir=str(tmp_path), units="in", export_format="3mf")
    settings.save = lambda path=None: None
    screen = ProjectScreen(project, wf, bridge, settings)
    assert screen.export_format.currentData() == "3mf"
    screen.mistake.setChecked(True)
    assert "wrong" in screen.chat_input.placeholderText()
    picture = tmp_path / "view.png"
    picture.write_bytes(b"\x89PNG fake")
    screen.attachments.add([picture])
    screen.chat_input.setPlainText("the left hole is too low")
    screen._send_chat()
    assert sent == [("the left hole is too low", {"attachments": [picture], "mistake": True})]
    assert not screen.mistake.isChecked() and not screen.attachments.files()
    screen.close()
