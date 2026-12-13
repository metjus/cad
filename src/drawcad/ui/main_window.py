"""Main window: environment check, start screen and project screen."""

from __future__ import annotations

import sys
import threading
from pathlib import Path

from PySide6.QtCore import QObject, Signal
from PySide6.QtWidgets import QMainWindow, QMessageBox, QStackedWidget

from drawcad.agent_runner.base import AgentRunner, EnvironmentStatus
from drawcad.agent_runner.environment import open_login_console
from drawcad.app.settings import AppSettings
from drawcad.core.project import Project
from drawcad.core.workflow import Workflow
from drawcad.ui import strings_en as S
from drawcad.ui.bridge import WorkflowBridge
from drawcad.ui.screens.environment import EnvironmentScreen
from drawcad.ui.screens.project import ProjectScreen
from drawcad.ui.screens.start import StartScreen


class _EnvSignal(QObject):
    done = Signal(object)


class MainWindow(QMainWindow):
    def __init__(self, settings: AppSettings, runner: AgentRunner, check_on_start: bool = True):
        super().__init__()
        self.settings = settings
        self.runner = runner
        self.environment: EnvironmentStatus | None = None
        self.setWindowTitle(S.APP_NAME)
        self.resize(1600, 960)

        self.stack = QStackedWidget()
        self.setCentralWidget(self.stack)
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
        parent = Path(self.settings.projects_dir)
        parent.mkdir(parents=True, exist_ok=True)
        project = Project.create(parent, name, [Path(f) for f in files], note=note)
        self.open_project(project.root)
        self.workflow.start_analysis()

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
            "analyzing",
            "estimating",
            "modeling",
            "verifying",
            "repairing",
            "editing",
        ):
            project.update_meta(state="stopped")
        screen = ProjectScreen(project, self.workflow, bridge)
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
