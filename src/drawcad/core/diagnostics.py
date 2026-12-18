"""One zip file with everything needed to understand a problem ("Export log").

Contents:
  report.txt              app version, system, chosen AI and model, AI status, the
                          visible step log and the last error
  settings.json           the app settings (no secrets are stored there)
  project/project.json    state of the open project, its analysis.json and model.py
  project/versions/NNNN/  version.json and result.json of the last versions
  project/logs/           the AI run logs (newest first, size-limited)
  project/.drawcad/       events.jsonl and the prompts the app sent

Input drawings and exports are not included (they can be large or confidential).
"""

from __future__ import annotations

import json
import platform
import sys
import zipfile
from datetime import datetime
from pathlib import Path

from drawcad import __version__
from drawcad.core.project import Project
from drawcad.core.versions import list_versions

MAX_LOG_BYTES = 8_000_000  # all AI logs together
LAST_VERSIONS = 5


def _add_file(z: zipfile.ZipFile, path: Path, arcname: str) -> int:
    if path.is_file():
        z.write(path, arcname)
        return path.stat().st_size
    return 0


def build_report(
    target: Path,
    *,
    project: Project | None = None,
    settings: dict | None = None,
    ai_status: str = "",
    step_log: list[str] | None = None,
    note: str = "",
) -> Path:
    target = Path(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    lines = [
        f"DrawCAD {__version__} - problem report",
        f"Created: {datetime.now().isoformat(timespec='seconds')}",
        f"System: {platform.platform()} / Python {sys.version.split()[0]}",
    ]
    if settings:
        provider = settings.get("ai_provider", "claude")
        model = settings.get("chatgpt_model") if provider == "chatgpt" else settings.get("model")
        effort = settings.get("chatgpt_effort") if provider == "chatgpt" else settings.get("effort")
        lines.append(f"AI: {provider}, model {model}, effort {effort}")
    if ai_status:
        lines.append(f"AI status: {ai_status}")
    if note:
        lines += ["", "Note:", note]
    if project is not None and project.exists():
        meta = project.load_meta()
        lines += [
            "",
            f"Project: {meta.name} ({project.root})",
            f"State: {meta.state}, mode {meta.mode}, version {meta.current_version}",
        ]
        versions = list_versions(project)
        if versions:
            result = versions[-1].result() or {}
            if result.get("error"):
                lines += ["", "Last build error:", str(result["error"])]
                if result.get("traceback"):
                    lines.append(str(result["traceback"]))
            if result.get("verify_summary"):
                lines += ["", "Last verification:", str(result["verify_summary"])]
    if step_log:
        lines += ["", "Step log:", *step_log]

    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("report.txt", "\n".join(lines) + "\n")
        if settings is not None:
            z.writestr("settings.json", json.dumps(settings, indent=2, ensure_ascii=False))
        if project is not None and project.exists():
            root = project.root
            for name in ("project.json", "analysis.json", "model.py", "transcription.json"):
                _add_file(z, root / name, f"project/{name}")
            for v in list_versions(project)[-LAST_VERSIONS:]:
                for name in ("version.json", "result.json", "verify.json", "review.json"):
                    _add_file(z, v.path / name, f"project/versions/{v.name}/{name}")
            budget = MAX_LOG_BYTES
            logs = sorted(project.logs_dir.glob("*"), key=lambda p: p.stat().st_mtime, reverse=True)
            for log in logs:
                if log.is_file() and log.stat().st_size <= budget:
                    budget -= _add_file(z, log, f"project/logs/{log.name}")
            internal = project.internal_dir
            _add_file(z, internal / "events.jsonl", "project/.drawcad/events.jsonl")
            for prompt in sorted(internal.glob("*.md")):
                _add_file(z, prompt, f"project/.drawcad/{prompt.name}")
    return target
