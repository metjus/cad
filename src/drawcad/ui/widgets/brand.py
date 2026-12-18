"""The DrawCAD look: logo, blueprint background, step pipeline and the AI badge."""

from __future__ import annotations

from pathlib import Path

from PySide6.QtCore import QRectF, Qt, Signal
from PySide6.QtGui import QColor, QIcon, QLinearGradient, QPainter, QPen, QPixmap, QRadialGradient
from PySide6.QtSvg import QSvgRenderer
from PySide6.QtWidgets import QFrame, QHBoxLayout, QLabel, QWidget

from drawcad.ui import theme

ASSETS = Path(__file__).resolve().parents[1] / "assets"
LOGO_SVG = ASSETS / "logo.svg"


def logo_pixmap(size: int) -> QPixmap:
    pixmap = QPixmap(size, size)
    pixmap.fill(Qt.GlobalColor.transparent)
    painter = QPainter(pixmap)
    painter.setRenderHint(QPainter.RenderHint.Antialiasing)
    QSvgRenderer(str(LOGO_SVG)).render(painter, QRectF(0, 0, size, size))
    painter.end()
    return pixmap


def app_icon() -> QIcon:
    icon = QIcon()
    for size in (16, 24, 32, 48, 64, 128, 256):
        icon.addPixmap(logo_pixmap(size))
    return icon


class LogoMark(QLabel):
    def __init__(self, size: int = 32, parent=None):
        super().__init__(parent)
        self.setFixedSize(size, size)
        self.setPixmap(
            logo_pixmap(size * 2).scaled(
                size,
                size,
                Qt.AspectRatioMode.KeepAspectRatio,
                Qt.TransformationMode.SmoothTransformation,
            )
        )


class Wordmark(QWidget):
    """Logo and the name, as in the window header."""

    def __init__(self, size: int = 28, parent=None):
        super().__init__(parent)
        row = QHBoxLayout(self)
        row.setContentsMargins(0, 0, 0, 0)
        row.setSpacing(10)
        row.addWidget(LogoMark(size))
        name = QLabel(f"Draw<span style='color:{theme.ACCENT}'>CAD</span>")
        name.setObjectName("wordmark")
        name.setTextFormat(Qt.TextFormat.RichText)
        row.addWidget(name)


class BlueprintBackground(QWidget):
    """A dark blueprint: fine and coarse grid lines and a soft glow."""

    def paintEvent(self, event):  # noqa: N802 - Qt API
        p = QPainter(self)
        r = self.rect()
        bg = QLinearGradient(0, 0, 0, r.height())
        bg.setColorAt(0, QColor(theme.PAPER_TOP))
        bg.setColorAt(1, QColor(theme.BG))
        p.fillRect(r, bg)
        glow = QRadialGradient(r.width() * 0.22, r.height() * 0.2, max(r.width(), 1) * 0.55)
        glow.setColorAt(0, QColor(61, 220, 255, 34))
        glow.setColorAt(1, QColor(61, 220, 255, 0))
        p.fillRect(r, glow)
        glow2 = QRadialGradient(r.width() * 0.9, r.height() * 0.95, max(r.width(), 1) * 0.5)
        glow2.setColorAt(0, QColor(124, 92, 255, 30))
        glow2.setColorAt(1, QColor(124, 92, 255, 0))
        p.fillRect(r, glow2)
        fine = QPen(QColor(*theme.GRID, 14 if theme.current == "dark" else 18))
        coarse = QPen(QColor(*theme.GRID, 30 if theme.current == "dark" else 34))
        step = 24
        for i, x in enumerate(range(0, r.width(), step)):
            p.setPen(coarse if i % 5 == 0 else fine)
            p.drawLine(x, 0, x, r.height())
        for i, y in enumerate(range(0, r.height(), step)):
            p.setPen(coarse if i % 5 == 0 else fine)
            p.drawLine(0, y, r.width(), y)
        p.end()


# --- the steps of a project ----------------------------------------------------

PIPELINE = [
    ("read", "Read", {"new", "transcribing", "redraw_review", "analyzing"}),
    ("ask", "Your input", {"needs_input", "estimating"}),
    ("model", "Model", {"modeling", "editing"}),
    ("verify", "Verify", {"verifying", "repairing", "reviewing"}),
    ("done", "Verified", {"done"}),
]


def pipeline_position(state: str) -> int:
    for i, (_, _, states) in enumerate(PIPELINE):
        if state in states:
            return i
    return -1


class StepPipeline(QWidget):
    """Read > Your input > Model > Verify > Verified, the current step highlighted."""

    def __init__(self, parent=None):
        super().__init__(parent)
        row = QHBoxLayout(self)
        row.setContentsMargins(0, 0, 0, 0)
        row.setSpacing(6)
        self.chips: list[QLabel] = []
        for i, (_, label, _) in enumerate(PIPELINE):
            if i:
                arrow = QLabel("›")
                arrow.setObjectName("chipArrow")
                row.addWidget(arrow)
            chip = QLabel(label)
            chip.setObjectName("chip")
            self.chips.append(chip)
            row.addWidget(chip)
        self._last = 0

    def set_state(self, state: str) -> None:
        pos = pipeline_position(state)
        failed = state in ("failed", "stopped")
        if pos >= 0:
            self._last = pos
        current = self._last if pos < 0 else pos
        for i, chip in enumerate(self.chips):
            if failed and i == current:
                value = "failed"
            elif i < current or (state == "done" and i == current):
                value = "done"
            elif i == current:
                value = "current"
            else:
                value = ""
            chip.setProperty("state", value)
            chip.style().unpolish(chip)
            chip.style().polish(chip)

    def states(self) -> list[str]:
        return [str(c.property("state") or "") for c in self.chips]


class AiBadge(QFrame):
    """Which AI and model DrawCAD uses; a click opens the settings."""

    clicked = Signal()

    def __init__(self, parent=None):
        super().__init__(parent)
        self.setObjectName("aiBadge")
        self.setCursor(Qt.CursorShape.PointingHandCursor)
        row = QHBoxLayout(self)
        row.setContentsMargins(10, 4, 12, 4)
        row.setSpacing(8)
        self.dot = QLabel()
        self.dot.setObjectName("aiDot")
        self.text = QLabel("")
        self.text.setObjectName("aiBadgeText")
        row.addWidget(self.dot)
        row.addWidget(self.text)

    def set_ai(self, name: str, model: str, ready: bool | None) -> None:
        self.text.setText(f"{name}  ·  {model}")
        colour = {True: theme.OK, False: theme.DANGER, None: theme.MUTED}[ready]
        self.dot.setStyleSheet(f"background: {colour}; border-radius: 4px;")

    def mousePressEvent(self, event):  # noqa: N802 - Qt API
        self.clicked.emit()
        super().mousePressEvent(event)
