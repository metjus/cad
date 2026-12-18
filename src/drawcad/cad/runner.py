"""Run the CAD worker in a separate process with a time limit.

Used by the UI process (rebuild after a change in the dimension table, final
verification, export) and by the MCP server (build/verify tools for Claude).
"""

from __future__ import annotations

import json
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

DEFAULT_TIMEOUT_S = 60.0


@dataclass
class BuildRequest:
    model: Path
    out_dir: Path
    analysis: Path | None = None
    params: dict[str, float] | None = None
    mesh: bool = True
    brep: bool = False
    exports: list[tuple[str, str, Path]] = field(default_factory=list)  # (format, quality, path)
    measure: list[dict] | None = None  # measurement specs, see drawcad.cad.measure
    views: list[dict] | None = None  # 2D view specs, see drawcad.cad.drawviews
    printability: dict | None = None  # {"printer": [x, y, z], "min_wall": mm}
    timeout_s: float = DEFAULT_TIMEOUT_S


@dataclass
class BuildResult:
    ok: bool
    timed_out: bool
    data: dict  # content of result.json, empty if the worker crashed
    stderr: str

    @property
    def error(self) -> str | None:
        if self.timed_out:
            return "the model did not finish within the time limit"
        if not self.data:
            return "the CAD worker crashed: " + (self.stderr.strip().splitlines() or ["?"])[-1]
        return self.data.get("error")


def build_command(req: BuildRequest, python: str | None = None) -> list[str]:
    cmd = [
        python or sys.executable,
        "-I",
        "-X",
        "utf8",
        "-m",
        "drawcad.cad.worker",
        "--model",
        str(req.model),
        "--out",
        str(req.out_dir),
    ]
    if req.analysis:
        cmd += ["--analysis", str(req.analysis)]
    if req.params:
        params_file = req.out_dir / "params.json"
        req.out_dir.mkdir(parents=True, exist_ok=True)
        params_file.write_text(json.dumps(req.params, indent=2), encoding="utf-8")
        cmd += ["--params", str(params_file)]
    if req.measure:
        measure_file = req.out_dir / "measure.json"
        req.out_dir.mkdir(parents=True, exist_ok=True)
        measure_file.write_text(json.dumps(req.measure, indent=2), encoding="utf-8")
        cmd += ["--measure", str(measure_file)]
    if req.views:
        views_file = req.out_dir / "views.json"
        req.out_dir.mkdir(parents=True, exist_ok=True)
        views_file.write_text(json.dumps(req.views, indent=2), encoding="utf-8")
        cmd += ["--views", str(views_file)]
    if req.printability is not None:
        print_file = req.out_dir / "printability-request.json"
        req.out_dir.mkdir(parents=True, exist_ok=True)
        print_file.write_text(json.dumps(req.printability), encoding="utf-8")
        cmd += ["--printability", str(print_file)]
    if req.mesh:
        cmd.append("--mesh")
    if req.brep:
        cmd.append("--brep")
    for fmt, quality, path in req.exports:
        cmd += ["--export", f"{fmt}:{quality}={path}"]
    return cmd


def run_build(req: BuildRequest, python: str | None = None) -> BuildResult:
    result_file = req.out_dir / "result.json"
    if result_file.exists():
        result_file.unlink()
    cmd = build_command(req, python)
    creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    try:
        proc = subprocess.run(
            cmd,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=req.timeout_s,
            creationflags=creationflags,
            cwd=req.model.parent,
        )
    except subprocess.TimeoutExpired as exc:
        # the worker starts no child processes, so killing it is enough
        stderr = exc.stderr if isinstance(exc.stderr, str) else ""
        return BuildResult(ok=False, timed_out=True, data={}, stderr=stderr)

    data = {}
    if result_file.exists():
        data = json.loads(result_file.read_text(encoding="utf-8"))
    return BuildResult(ok=bool(data.get("ok")), timed_out=False, data=data, stderr=proc.stderr)
