"""Start the DrawCAD desktop app."""

from __future__ import annotations

import sys
from pathlib import Path


def main(argv: list[str] | None = None) -> int:
    from PySide6.QtWidgets import QApplication

    from drawcad.app.runners import make_runner
    from drawcad.app.settings import AppSettings
    from drawcad.ui import strings_en as S
    from drawcad.ui.main_window import MainWindow

    if sys.platform == "win32":  # own taskbar icon instead of Python's
        import ctypes

        ctypes.windll.shell32.SetCurrentProcessExplicitAppUserModelID("DrawCAD.DrawCAD")
    app = QApplication(argv if argv is not None else sys.argv)
    app.setApplicationName(S.APP_NAME)
    app.setStyleSheet((Path(__file__).parents[1] / "ui" / "style.qss").read_text(encoding="utf-8"))

    from drawcad.ui.widgets.brand import app_icon

    app.setWindowIcon(app_icon())
    settings = AppSettings.load()
    window = MainWindow(settings, make_runner(settings), runner_factory=make_runner)
    window.show()
    return app.exec()
