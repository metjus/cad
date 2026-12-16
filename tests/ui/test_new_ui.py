"""The new look: pipeline, start screen modes, settings, history, AI switch."""

import shutil
from pathlib import Path

import pytest

pytest.importorskip("PySide6")

from PySide6.QtWidgets import QApplication  # noqa: E402

from drawcad.agent_runner.base import AgentRunner, EnvironmentStatus  # noqa: E402
from drawcad.app.settings import AppSettings  # noqa: E402
from drawcad.core.project import Project  # noqa: E402
from drawcad.core.versions import create_version  # noqa: E402

FIXTURES = Path(__file__).parents[1] / "fixtures" / "bracket"


@pytest.fixture(scope="module")
def app():
    return QApplication.instance() or QApplication([])


class FakeRunner(AgentRunner):
    def __init__(self, provider="claude", ok=True):
        self.provider = provider
        self.display_name = "ChatGPT" if provider == "chatgpt" else "Claude"
        self.ok = ok

    def check_environment(self):
        return EnvironmentStatus(self.ok, "" if self.ok else "not_installed", "msg", "1.0", "x")

    def start(self, job, on_event):
        raise NotImplementedError


def test_logo_and_icon(app):
    from drawcad.ui.widgets.brand import app_icon, logo_pixmap

    pm = logo_pixmap(64)
    assert not pm.isNull() and pm.width() == 64
    assert not app_icon().isNull()


def test_pipeline_follows_the_state(app):
    from drawcad.ui.widgets.brand import StepPipeline

    p = StepPipeline()
    p.set_state("analyzing")
    assert p.states() == ["current", "", "", "", ""]
    p.set_state("modeling")
    assert p.states() == ["done", "done", "current", "", ""]
    p.set_state("failed")  # stays on the step where it failed
    assert p.states() == ["done", "done", "failed", "", ""]
    p.set_state("done")
    assert p.states() == ["done"] * 5


def test_start_screen_photo_mode(app, tmp_path):
    from drawcad.ui.screens.start import StartScreen

    screen = StartScreen()
    pdf, png = tmp_path / "a.pdf", tmp_path / "b.png"
    pdf.write_bytes(b"%PDF")
    png.write_bytes(b"\x89PNG")
    screen.add_files([pdf, png])
    assert screen.mode() == "drawing" and screen.known_dimension() == ""
    screen.mode_photo.setChecked(True)
    assert screen.mode() == "photo"
    assert screen._files == [png]  # a PDF is no photo
    screen.known.setText("height 85 mm")
    assert screen.known_dimension() == "height 85 mm"
    assert "b.png" in screen.drop.files.text()


def test_settings_dialog_keeps_models_per_ai(app):
    from drawcad.ui.widgets.settings_dialog import SettingsDialog

    s = AppSettings()
    assert s.ai_provider == "claude" and s.chatgpt_model == "gpt-6.3-astra"
    d = SettingsDialog(s)
    assert d.claude_radio.isChecked()
    d.chatgpt_radio.setChecked(True)
    d.chatgpt_model.setCurrentText("gpt-6.2-sol")
    d.claude_model.setCurrentText("sonnet")
    assert d.apply()
    assert s.ai_provider == "chatgpt" and s.chatgpt_model == "gpt-6.2-sol" and s.model == "sonnet"
    assert not SettingsDialog(s).apply()  # nothing changed


def test_settings_round_trip(tmp_path):
    s = AppSettings(ai_provider="chatgpt", chatgpt_effort="xhigh")
    s.save(tmp_path / "settings.json")
    loaded = AppSettings.load(tmp_path / "settings.json")
    assert loaded.ai_provider == "chatgpt" and loaded.chatgpt_effort == "xhigh"


def test_history_dialog_lists_and_restores(app, tmp_path):
    from drawcad.ui.widgets.history_dialog import HistoryDialog

    project = Project.create(tmp_path, "p", [])
    shutil.copy(FIXTURES / "model.py", project.model_file)
    create_version(project, "first")
    create_version(project, "second", author="user")
    d = HistoryDialog(project)
    assert d.table.rowCount() == 2
    assert d.table.item(0, 1).text() == "second" and "(current)" in d.table.item(0, 0).text()
    d.table.selectRow(0)
    assert not d.restore.isEnabled()  # already current
    asked = []
    d.restore_requested.connect(asked.append)
    d.table.selectRow(1)
    d._restore()
    assert asked == [1]


def test_main_window_switches_the_ai(app, tmp_path):
    from drawcad.ui.main_window import MainWindow

    settings = AppSettings(projects_dir=str(tmp_path))
    made = []

    def factory(s):
        made.append(s.ai_provider)
        return FakeRunner(s.ai_provider)

    settings.save = lambda path=None: None  # keep the user's real settings untouched
    w = MainWindow(
        settings, FakeRunner(), check_on_start=False, check_updates=False, runner_factory=factory
    )
    assert "Claude" in w.ai_badge.text.text() and "opus" in w.ai_badge.text.text()
    w._switch_ai()
    assert made == ["chatgpt"] and w.runner.provider == "chatgpt"
    assert "ChatGPT" in w.ai_badge.text.text() and "gpt-6.3-astra" in w.ai_badge.text.text()
    assert "Claude" in w.env_screen.switch.text()
