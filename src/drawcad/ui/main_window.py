"""Main window: environment check, start screen and project screen."""

from __future__ import annotations

import sys
import threading
from pathlib import Path

from PySide6.QtCore import QObject, Signal
from PySide6.QtWidgets import (
    QApplication,
    QLabel,
    QMainWindow,
    QMessageBox,
    QPushButton,
    QStackedWidget,
    QVBoxLayout,
    QWidget,
)

from drawcad import __version__
from drawcad.agent_runner.base import AgentRunner, EnvironmentStatus
from drawcad.agent_runner.environment import open_login_console
from drawcad.app import updater
from drawcad.app.settings import AppSettings
from drawcad.core.project import Project
from drawcad.core.quality import assess_inputs
from drawcad.core.workflow import Workflow
from drawcad.ui import strings_en as S
from drawcad.ui.bridge import WorkflowBridge
from drawcad.ui.screens.environment import EnvironmentScreen
from drawcad.ui.screens.project import ProjectScreen
from drawcad.ui.screens.start import StartScreen
from drawcad.ui.widgets.update_bar import UpdateBar


class _EnvSignal(QObject):
    done = Signal(object)


class _UpdateSignal(QObject):
    found = Signal(object, bool)  # UpdateInfo | None, manual check
    failed = Signal(str, bool)


class MainWindow(QMainWindow):
    def __init__(
        self,
        settings: AppSettings,
        runner: AgentRunner,
        check_on_start: bool = True,
        check_updates: bool | None = None,
    ):
        super().__init__()
        self.settings = settings
        self.runner = runner
        self.environment: EnvironmentStatus | None = None
        self.setWindowTitle(S.APP_NAME)
        self.resize(1600, 960)

        self.stack = QStackedWidget()
        self.update_bar = UpdateBar(__version__)
        self.update_bar.can_start = lambda: not (self.workflow and self.workflow.busy())
        self.update_bar.skipped.connect(self._skip_version)
        self.update_bar.install_requested.connect(self._install_update)
        self.update_bar.restart_requested.connect(self._restart_after_update)
        central = QWidget()
        layout = QVBoxLayout(central)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)
        layout.addWidget(self.update_bar)
        layout.addWidget(self.stack, 1)
        self.setCentralWidget(central)
        self.statusBar().addPermanentWidget(QLabel(S.VERSION_LABEL.format(version=__version__)))
        self.update_check_button = QPushButton(S.UPDATE_CHECK)
        self.update_check_button.setFlat(True)
        self.update_check_button.clicked.connect(lambda: self.check_for_updates(manual=True))
        self.statusBar().addPermanentWidget(self.update_check_button)
        self._update_signal = _UpdateSignal()
        self._update_signal.found.connect(self._on_update_checked)
        self._update_signal.failed.connect(self._on_update_failed)
        self.env_screen = EnvironmentScreen()
        self.env_screen.check_requested.connect(self.check_environment)
        self.env_screen.sign_in_requested.connect(self._sign_in)
        self.start_screen = StartScreen()
        self.start_screen.create_requested.connect(self.create_project)
        self.start_screen.open_requested.connect(self.open_project)
        self.stack.addWidget(self.env_screen)
        self.stack.addWidget(self.start_screen)
        self.project_screen: ProjectScreen | None = None
        self.workflow: Workflow | None = None

        self._env_signal = _EnvSignal()
        self._env_signal.done.connect(self._on_environment)
        self.start_screen.set_recent(settings.recent_projects)
        if check_on_start:
            self.stack.setCurrentWidget(self.env_screen)
            self.check_environment()
        else:
            self.stack.setCurrentWidget(self.start_screen)
        if updater.is_installed_build():
            updater.cleanup_old()
        if check_updates is None:
            check_updates = settings.check_updates and updater.is_installed_build()
        if check_updates:
            self.check_for_updates(manual=False)

    # --- updates ---------------------------------------------------------

    def check_for_updates(self, manual: bool) -> None:
        if manual:
            self.statusBar().showMessage(S.UPDATE_CHECKING)

        def work() -> None:
            try:
                self._update_signal.found.emit(updater.check_for_update(__version__), manual)
            except updater.UpdateError as exc:
                self._update_signal.failed.emit(str(exc), manual)

        threading.Thread(target=work, daemon=True).start()

    def _on_update_checked(self, info, manual: bool) -> None:
        if info is None:
            if manual:
                self.statusBar().showMessage(S.UPDATE_NONE.format(current=__version__), 8000)
            return
        if not manual and info.version == self.settings.skipped_version:
            return
        self.update_bar.offer(info)

    def _on_update_failed(self, error: str, manual: bool) -> None:
        if manual:  # a silent start-up check stays silent when offline
            self.statusBar().showMessage(S.UPDATE_FAILED.format(error=error), 8000)

    def _skip_version(self, version: str) -> None:
        self.settings.skipped_version = version
        self.settings.save()

    def _restart_after_update(self) -> None:
        try:
            updater.restart_app()
        except OSError as exc:
            self.update_bar._on_failed(str(exc))
            return
        QApplication.quit()

    def _install_update(self, installer: Path) -> None:
        try:
            updater.launch_installer(installer)
        except (OSError, updater.UpdateError) as exc:
            self.update_bar._on_failed(str(exc))
            return
        QApplication.quit()

    # --- environment -----------------------------------------------------

    def check_environment(self) -> None:
        self.env_screen.message.setText(S.ENV_CHECKING)
        threading.Thread(
            target=lambda: self._env_signal.done.emit(self.runner.check_environment()),
            daemon=True,
        ).start()

    def _on_environment(self, status: EnvironmentStatus) -> None:
        self.environment = status
        if status.ok:
            self.statusBar().showMessage(
                S.ENV_READY.format(version=status.version, method=status.auth_method)
            )
            if self.stack.currentWidget() is self.env_screen:
                self.stack.setCurrentWidget(self.start_screen)
        else:
            self.env_screen.show_status(status)
            self.stack.setCurrentWidget(self.env_screen)

    def _sign_in(self) -> None:
        if self.environment and self.environment.executable:
            open_login_console(self.environment.executable)

    # --- projects --------------------------------------------------------

    def create_project(self, name: str, files: list, note: str) -> None:
        files = [Path(f) for f in files]
        choice = self.ask_quality(files)
        if choice == "cancel":
            return
        parent = Path(self.settings.projects_dir)
        parent.mkdir(parents=True, exist_ok=True)
        project = Project.create(parent, name, files, note=note)
        self.open_project(project.root)
        if choice == "redraw":
            self.workflow.start_redraw()
        else:
            self.workflow.start_analysis()

    def ask_quality(self, files: list[Path]) -> str:
        """'analyse' when the drawing is fine or the user continues, 'redraw' or 'cancel'."""
        problems = assess_inputs(files)
        if not problems:
            return "analyse"
        box = QMessageBox(self)
        box.setIcon(QMessageBox.Icon.Warning)
        box.setWindowTitle(S.QUALITY_TITLE)
        box.setText(S.QUALITY_TEXT.format(problems="\n".join(f"- {p}" for p in problems[:8])))
        redraw = box.addButton(S.QUALITY_REDRAW, QMessageBox.ButtonRole.AcceptRole)
        cont = box.addButton(S.QUALITY_CONTINUE, QMessageBox.ButtonRole.DestructiveRole)
        box.addButton(S.CANCEL, QMessageBox.ButtonRole.RejectRole)
        box.setDefaultButton(redraw)
        box.exec()
        clicked = box.clickedButton()
        if clicked is redraw:
            return "redraw"
        if clicked is cont:
            return "analyse"
        return "cancel"

    def open_project(self, root: Path) -> None:
        project = Project(root)
        if not project.exists():
            QMessageBox.warning(self, S.APP_NAME, f"Not a DrawCAD project: {root}")
            return
        if self.workflow is not None and self.workflow.busy():
            self.workflow.cancel()
        bridge = WorkflowBridge()
        self.workflow = Workflow(
            project,
            self.runner,
            bridge,
            python=sys.executable,
            build_timeout_s=self.settings.build_timeout_s,
        )
        # a run that was interrupted (app closed) cannot continue: show it as stopped
        if project.load_meta().state in (
            "transcribing",
            "analyzing",
            "estimating",
            "modeling",
            "verifying",
            "repairing",
            "editing",
            "reviewing",
        ):
            project.update_meta(state="stopped")
        screen = ProjectScreen(project, self.workflow, bridge, self.settings)
        screen.back_requested.connect(self.show_start)
        if self.project_screen is not None:
            self.stack.removeWidget(self.project_screen)
            self.project_screen.deleteLater()
        self.project_screen = screen
        self.stack.addWidget(screen)
        self.stack.setCurrentWidget(screen)
        self.settings.remember_project(project.root)
        self.settings.save()

    def show_start(self) -> None:
        self.start_screen.set_recent(self.settings.recent_projects)
        self.stack.setCurrentWidget(self.start_screen)

    def closeEvent(self, event) -> None:  # noqa: N802 - Qt name
        if self.workflow is not None and self.workflow.busy():
            self.workflow.cancel()
        super().closeEvent(event)
