import pytest

pytest.importorskip("PySide6")

from PySide6.QtWidgets import QApplication  # noqa: E402

from drawcad.app import updater  # noqa: E402
from drawcad.app.settings import AppSettings  # noqa: E402
from drawcad.ui.main_window import MainWindow  # noqa: E402

INFO = updater.UpdateInfo(
    version="9.0.0",
    installer_url="https://x/setup.exe",
    installer_name="DrawCAD-Setup-9.0.0.exe",
    size=10,
    sha256_url="https://x/setup.sha",
    notes="",
    page_url="",
)


class _Runner:
    def check_environment(self):
        raise AssertionError("not called")


@pytest.fixture
def window(tmp_path, monkeypatch):
    monkeypatch.setattr("drawcad.app.settings.app_data_dir", lambda: tmp_path, raising=True)
    app = QApplication.instance() or QApplication([])
    settings = AppSettings(projects_dir=str(tmp_path / "projects"))
    monkeypatch.setattr(AppSettings, "save", lambda self, path=None: None)
    w = MainWindow(settings, _Runner(), check_on_start=False, check_updates=False)
    yield w
    w.close()
    app.processEvents()


def test_update_is_offered_and_skippable(window):
    window._on_update_checked(INFO, manual=False)
    assert not window.update_bar.isHidden()
    assert "9.0.0" in window.update_bar.message.text()
    window.update_bar.skip.click()
    assert window.settings.skipped_version == "9.0.0"
    assert window.update_bar.isHidden()
    window._on_update_checked(INFO, manual=False)  # skipped: not offered again automatically
    assert window.update_bar.isHidden()
    window._on_update_checked(INFO, manual=True)  # but a manual check shows it
    assert not window.update_bar.isHidden()


def test_update_waits_while_claude_works(window):
    window._on_update_checked(INFO, manual=True)
    window.update_bar.can_start = lambda: False
    window.update_bar.update_now.click()
    assert "Finish or stop" in window.update_bar.message.text()
    assert window.update_bar.update_now.isEnabled()
