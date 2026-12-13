"""Start the DrawCAD desktop app."""

from __future__ import annotations

import sys
from pathlib import Path


def main(argv: list[str] | None = None) -> int:
    from PySide6.QtWidgets import QApplication

    from drawcad.agent_runner.claude_cli import ClaudeCliRunner, ClaudeSettings
    from drawcad.app.settings import AppSettings
    from drawcad.ui import strings_en as S
    from drawcad.ui.main_window import MainWindow

    app = QApplication(argv if argv is not None else sys.argv)
    app.setApplicationName(S.APP_NAME)
    app.setStyleSheet((Path(__file__).parents[1] / "ui" / "style.qss").read_text(encoding="utf-8"))

    settings = AppSettings.load()
    runner = ClaudeCliRunner(
        ClaudeSettings(
            executable=settings.claude_path,
            model=settings.model,
            effort=settings.effort,
            python=sys.executable,
            build_timeout_s=settings.build_timeout_s,
        )
    )
    window = MainWindow(settings, runner)
    window.show()
    return app.exec()
