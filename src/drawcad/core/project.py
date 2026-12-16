"""A modelling project on disk (docs/ARCHITECTURE.md, chapter 12).

<project>/
  project.json
  input/original/   files as the user gave them
  input/pages/      rasterised pages and images (PNG) that Claude reads
  analysis.json     current analysis
  model.py          current model
  versions/0001/    snapshot per change, plus build outputs
  exports/
  logs/
  .drawcad/         mcp.json, events.jsonl
"""

from __future__ import annotations

import json
import re
import shutil
import unicodedata
from datetime import datetime
from pathlib import Path
from typing import Literal

from pydantic import BaseModel, ConfigDict

PROJECT_FILE = "project.json"

State = Literal[
    "new",
    "transcribing",
    "redraw_review",
    "analyzing",
    "needs_input",
    "estimating",
    "modeling",
    "verifying",
    "repairing",
    "done",
    "editing",
    "reviewing",
    "stopped",
    "failed",
]


class ProjectMeta(BaseModel):
    model_config = ConfigDict(extra="ignore")

    name: str
    created: str
    mode: Literal["drawing", "photo"] = "drawing"
    note: str = ""
    state: State = "new"
    session_id: str | None = None
    session_provider: str | None = None  # "claude" | "chatgpt": whose session session_id is
    current_version: int | None = None
    known_dimension: str | None = None  # photo mode: e.g. "overall height 85 mm"
    enhanced: bool = False  # input pages were enhanced; analysis must not re-create them


def slugify(text: str) -> str:
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    text = re.sub(r"[^A-Za-z0-9]+", "-", text).strip("-").lower()
    return text or "project"


class Project:
    def __init__(self, root: Path):
        self.root = Path(root).resolve()

    # --- paths -----------------------------------------------------------

    @property
    def meta_file(self) -> Path:
        return self.root / PROJECT_FILE

    @property
    def input_original(self) -> Path:
        return self.root / "input" / "original"

    @property
    def input_pages(self) -> Path:
        return self.root / "input" / "pages"

    @property
    def transcription_file(self) -> Path:
        return self.root / "transcription.json"

    @property
    def redrawn_dir(self) -> Path:
        return self.root / "redrawn"

    @property
    def analysis_file(self) -> Path:
        return self.root / "analysis.json"

    @property
    def model_file(self) -> Path:
        return self.root / "model.py"

    @property
    def versions_dir(self) -> Path:
        return self.root / "versions"

    @property
    def exports_dir(self) -> Path:
        return self.root / "exports"

    @property
    def logs_dir(self) -> Path:
        return self.root / "logs"

    @property
    def internal_dir(self) -> Path:
        return self.root / ".drawcad"

    @property
    def events_file(self) -> Path:
        return self.internal_dir / "events.jsonl"

    # --- lifecycle -------------------------------------------------------

    @classmethod
    def create(
        cls,
        parent: Path,
        name: str,
        inputs: list[Path],
        mode: Literal["drawing", "photo"] = "drawing",
        note: str = "",
    ) -> Project:
        stamp = datetime.now().strftime("%Y-%m-%d")
        base = parent / f"{stamp}_{slugify(name)}"
        root = base
        n = 2
        while root.exists():
            root = base.with_name(f"{base.name}-{n}")
            n += 1
        project = cls(root)
        for d in (
            project.input_original,
            project.input_pages,
            project.versions_dir,
            project.exports_dir,
            project.logs_dir,
            project.internal_dir,
        ):
            d.mkdir(parents=True, exist_ok=True)
        for src in inputs:
            shutil.copy2(src, project.input_original / Path(src).name)
        project.save_meta(
            ProjectMeta(
                name=name,
                created=datetime.now().isoformat(timespec="seconds"),
                mode=mode,
                note=note,
            )
        )
        return project

    def exists(self) -> bool:
        return self.meta_file.exists()

    def load_meta(self) -> ProjectMeta:
        return ProjectMeta.model_validate_json(self.meta_file.read_text(encoding="utf-8"))

    def save_meta(self, meta: ProjectMeta) -> None:
        tmp = self.meta_file.with_suffix(".tmp")
        tmp.write_text(meta.model_dump_json(indent=2) + "\n", encoding="utf-8")
        tmp.replace(self.meta_file)

    def update_meta(self, **changes) -> ProjectMeta:
        meta = self.load_meta().model_copy(update=changes)
        self.save_meta(meta)
        return meta

    def input_images(self) -> list[Path]:
        return sorted(
            p
            for p in self.input_pages.glob("*")
            if p.suffix.lower() in (".png", ".jpg", ".jpeg", ".webp")
        )

    def contains(self, path: Path) -> bool:
        try:
            Path(path).resolve().relative_to(self.root)
            return True
        except ValueError:
            return False

    # --- events ----------------------------------------------------------

    def append_event(self, event_type: str, **data) -> None:
        self.internal_dir.mkdir(parents=True, exist_ok=True)
        record = {
            "time": datetime.now().isoformat(timespec="milliseconds"),
            "type": event_type,
            **data,
        }
        with self.events_file.open("a", encoding="utf-8") as f:
            f.write(json.dumps(record) + "\n")

    def read_events(self, offset: int = 0) -> tuple[list[dict], int]:
        """Events written after byte `offset`, and the new offset."""
        if not self.events_file.exists():
            return [], offset
        with self.events_file.open("rb") as f:
            f.seek(offset)
            data = f.read()
        complete, _, _ = data.rpartition(b"\n")
        if not complete:
            return [], offset
        events = [json.loads(line) for line in complete.decode("utf-8").splitlines() if line]
        return events, offset + len(complete) + 1
