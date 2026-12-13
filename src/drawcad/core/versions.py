"""Versions of a project: one snapshot folder per change.

A version holds copies of model.py and analysis.json as they were after the
change, a version.json with its label, and the build outputs (result.json,
mesh.npz, faces.json) once it has been built. Restoring an old version never
deletes history: it creates a new version with the old content.
"""

from __future__ import annotations

import json
import shutil
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

from drawcad.core.project import Project

SNAPSHOT_FILES = ("model.py", "analysis.json")


@dataclass(frozen=True)
class Version:
    number: int
    path: Path
    label: str
    created: str
    author: str  # "claude" | "user" | "app"

    @property
    def name(self) -> str:
        return f"{self.number:04d}"

    def result(self) -> dict | None:
        f = self.path / "result.json"
        return json.loads(f.read_text(encoding="utf-8")) if f.exists() else None


def _read(path: Path) -> Version:
    info = json.loads((path / "version.json").read_text(encoding="utf-8"))
    return Version(int(path.name), path, info["label"], info["created"], info["author"])


def list_versions(project: Project) -> list[Version]:
    if not project.versions_dir.exists():
        return []
    dirs = [
        d
        for d in project.versions_dir.iterdir()
        if d.is_dir() and d.name.isdigit() and (d / "version.json").exists()
    ]
    return [_read(d) for d in sorted(dirs, key=lambda d: int(d.name))]


def get_version(project: Project, number: int) -> Version:
    path = project.versions_dir / f"{number:04d}"
    if not (path / "version.json").exists():
        raise KeyError(f"version {number} does not exist")
    return _read(path)


def current_version(project: Project) -> Version | None:
    number = project.load_meta().current_version
    return get_version(project, number) if number else None


def create_version(project: Project, label: str, author: str = "claude") -> Version:
    """Snapshot the current model.py and analysis.json as a new version."""
    existing = list_versions(project)
    number = existing[-1].number + 1 if existing else 1
    path = project.versions_dir / f"{number:04d}"
    path.mkdir(parents=True)
    for name in SNAPSHOT_FILES:
        src = project.root / name
        if src.exists():
            shutil.copy2(src, path / name)
    created = datetime.now().isoformat(timespec="seconds")
    (path / "version.json").write_text(
        json.dumps({"label": label, "created": created, "author": author}, indent=2),
        encoding="utf-8",
    )
    project.update_meta(current_version=number)
    project.append_event("version_created", version=number, label=label, author=author)
    return Version(number, path, label, created, author)


def restore_version(project: Project, number: int) -> Version:
    """Make an old version current again, as a new version."""
    old = get_version(project, number)
    for name in SNAPSHOT_FILES:
        src = old.path / name
        dst = project.root / name
        if src.exists():
            shutil.copy2(src, dst)
        elif dst.exists():
            dst.unlink()
    return create_version(project, f"restored version {old.name}", author="user")
