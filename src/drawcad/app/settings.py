"""User settings, stored as JSON in the user's application data folder."""

from __future__ import annotations

import json
import os
import sys
from dataclasses import asdict, dataclass, field
from pathlib import Path


def app_data_dir() -> Path:
    if sys.platform == "win32":
        base = Path(os.environ.get("APPDATA", Path.home() / "AppData" / "Roaming"))
    else:
        base = Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config"))
    return base / "DrawCAD"


def default_projects_dir() -> Path:
    return Path.home() / "Documents" / "DrawCAD" / "Projects"


@dataclass
class AppSettings:
    projects_dir: str = field(default_factory=lambda: str(default_projects_dir()))
    ai_provider: str = "claude"  # "claude" (Claude Code) | "chatgpt" (Codex CLI, ChatGPT login)
    claude_path: str | None = None
    model: str = "opus"  # Claude model
    effort: str = "high"  # Claude effort
    codex_path: str | None = None
    chatgpt_model: str = "gpt-6.3-astra"
    chatgpt_effort: str = "high"
    printer_volume_mm: list[float] = field(default_factory=lambda: [256.0, 256.0, 256.0])
    units: str = "mm"  # how the dimension table and measurements show lengths: "mm" | "in"
    decimals: int = 3  # decimals of measured values
    default_tolerance: str = "ISO 2768-m"  # used when the drawing gives no general tolerance
    export_format: str = "step"  # preselected in the export box
    export_quality: str = "standard"  # mesh quality for STL, 3MF, OBJ, GLB
    theme: str = "dark"  # "dark" | "light"
    font_scale: float = 1.0  # 0.9 small, 1.0 normal, 1.15 large, 1.3 extra large
    build_timeout_s: float = 60.0
    recent_projects: list[str] = field(default_factory=list)
    check_updates: bool = True
    independent_review: bool = False
    live_preview: bool = True
    skipped_version: str | None = None

    @classmethod
    def load(cls, path: Path | None = None) -> AppSettings:
        path = path or app_data_dir() / "settings.json"
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            return cls()
        known = {k: v for k, v in data.items() if k in cls.__dataclass_fields__}
        return cls(**known)

    def save(self, path: Path | None = None) -> None:
        path = path or app_data_dir() / "settings.json"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(asdict(self), indent=2), encoding="utf-8")

    def remember_project(self, project_dir: Path) -> None:
        p = str(project_dir)
        self.recent_projects = [p] + [r for r in self.recent_projects if r != p][:19]
