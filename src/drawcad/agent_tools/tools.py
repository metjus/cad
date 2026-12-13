"""The tools Claude uses, independent of the MCP transport.

Each public method of ProjectTools is one MCP tool (see server.py). Methods
return plain text for Claude and raise ToolFailure for anything Claude must
fix; the message says what to fix.
"""

from __future__ import annotations

import json
from collections.abc import Callable
from pathlib import Path
from typing import Any

from pydantic import ValidationError

from drawcad.cad.params import ParamsError, parse_params
from drawcad.cad.runner import BuildRequest, BuildResult, run_build
from drawcad.cad.standards import TABLES, StandardError, lookup
from drawcad.core.analysis_schema import Analysis, load_analysis, save_analysis
from drawcad.core.project import Project
from drawcad.core.versions import create_version, current_version

PHASES = ("analysis", "estimate", "model", "repair", "edit")

PHASE_TOOLS: dict[str, tuple[str, ...]] = {
    "analysis": ("get_context", "write_analysis", "lookup_standard"),
    "estimate": ("get_context", "write_analysis", "lookup_standard"),
    "model": (
        "get_context",
        "write_model",
        "edit_model",
        "build",
        "verify",
        "measure",
        "lookup_standard",
    ),
    "repair": (
        "get_context",
        "write_model",
        "edit_model",
        "build",
        "verify",
        "measure",
        "lookup_standard",
    ),
    "edit": (
        "get_context",
        "write_analysis",
        "write_model",
        "edit_model",
        "build",
        "verify",
        "measure",
        "lookup_standard",
    ),
}

MAX_MODEL_BYTES = 200_000


class ToolFailure(ValueError):
    """An error Claude should read and fix."""


def _validation_message(exc: ValidationError) -> str:
    lines = []
    for err in exc.errors():
        loc = ".".join(str(p) for p in err["loc"]) or "(root)"
        lines.append(f"- {loc}: {err['msg']}")
    return "analysis.json is not valid:\n" + "\n".join(lines)


class ProjectTools:
    def __init__(
        self,
        project: Project,
        phase: str,
        python: str | None = None,
        build_timeout_s: float = 60.0,
        runner: Callable[[BuildRequest, str | None], BuildResult] = run_build,
    ):
        if phase not in PHASES:
            raise ValueError(f"unknown phase {phase!r}")
        self.project = project
        self.phase = phase
        self.python = python
        self.build_timeout_s = build_timeout_s
        self._run = runner

    def available(self) -> tuple[str, ...]:
        return PHASE_TOOLS[self.phase]

    # --- context ---------------------------------------------------------

    def get_context(self) -> str:
        """Project facts for the current phase."""
        meta = self.project.load_meta()
        version = current_version(self.project)
        ctx: dict[str, Any] = {
            "phase": self.phase,
            "mode": meta.mode,
            "note": meta.note,
            "known_dimension": meta.known_dimension,
            "input_images": [str(p) for p in self.project.input_images()],
            "analysis_file": str(self.project.analysis_file),
            "model_file": str(self.project.model_file),
            "analysis_exists": self.project.analysis_file.exists(),
            "model_exists": self.project.model_file.exists(),
            "current_version": version.name if version else None,
            "units": "mm",
            "max_deviation_mm": 0.01,
        }
        if self.project.analysis_file.exists():
            analysis = load_analysis(self.project.analysis_file)
            ctx["resolved_issues"] = [
                {
                    "issue": i.id,
                    "dimension": i.dimension,
                    "message": i.message,
                    "resolution": i.resolution.model_dump() if i.resolution else None,
                }
                for i in analysis.issues
                if i.resolution
            ]
            ctx["open_blocking_issues"] = [i.id for i in analysis.blocking_issues()]
        return json.dumps(ctx, indent=2, ensure_ascii=False)

    # --- analysis --------------------------------------------------------

    def write_analysis(self, analysis: dict) -> str:
        """Validate and save analysis.json."""
        meta = self.project.load_meta()
        try:
            parsed = Analysis.model_validate(analysis)
        except ValidationError as exc:
            raise ToolFailure(_validation_message(exc)) from exc
        if parsed.mode != meta.mode:
            raise ToolFailure(f"mode must be '{meta.mode}' for this project")
        if meta.mode == "photo" and not parsed.approximate:
            raise ToolFailure("in photo mode the analysis must set approximate: true")
        if self.phase == "estimate":
            self._check_only_estimates_changed(parsed)

        save_analysis(parsed, self.project.analysis_file)
        version = create_version(self.project, f"analysis ({self.phase})")
        blocking = parsed.blocking_issues()
        summary = (
            f"Saved analysis.json as version {version.name}: {len(parsed.dimensions)} dimensions, "
            f"{len(parsed.features)} features, {len(parsed.issues)} issues "
            f"({len(blocking)} blocking and unresolved)."
        )
        return summary

    def _check_only_estimates_changed(self, new: Analysis) -> None:
        if not self.project.analysis_file.exists():
            raise ToolFailure("there is no analysis to add estimates to")
        old = load_analysis(self.project.analysis_file)

        def frozen(a: Analysis) -> dict:
            data = a.model_dump()
            for issue in data["issues"]:
                issue.pop("estimate", None)
            return data

        if frozen(old) != frozen(new):
            raise ToolFailure(
                "in the estimate phase only issues[].estimate may change; "
                "keep every other field exactly as it is"
            )

    # --- model -----------------------------------------------------------

    def _check_model_source(self, source: str) -> None:
        if len(source.encode("utf-8")) > MAX_MODEL_BYTES:
            raise ToolFailure("model.py is too large")
        try:
            params = parse_params(source)
        except ParamsError as exc:
            raise ToolFailure(f"model.py breaks the contract: {exc}") from exc
        if "def build(" not in source:
            raise ToolFailure("model.py must define build() returning the part")
        if "CHECKS" not in source:
            raise ToolFailure("model.py must define CHECKS")
        if self.project.analysis_file.exists():
            known = {d.id for d in load_analysis(self.project.analysis_file).dimensions}
            unknown = sorted({p.dim for p in params if p.dim and p.dim not in known})
            if unknown:
                raise ToolFailure(
                    f"parameter tags refer to unknown dimensions: {', '.join(unknown)}"
                )

    def write_model(self, source: str, step: str) -> str:
        """Replace model.py completely."""
        self._check_model_source(source)
        self.project.model_file.write_text(source, encoding="utf-8")
        version = create_version(self.project, step or "model")
        return f"Saved model.py as version {version.name} ({step}). Call build to check it."

    def edit_model(self, old_text: str, new_text: str, step: str) -> str:
        """Replace one exact occurrence of old_text in model.py."""
        if not self.project.model_file.exists():
            raise ToolFailure("model.py does not exist yet; use write_model first")
        source = self.project.model_file.read_text(encoding="utf-8")
        count = source.count(old_text) if old_text else 0
        if count != 1:
            raise ToolFailure(
                f"old_text must occur exactly once in model.py, found {count} times; "
                "include more surrounding lines"
            )
        return self.write_model(source.replace(old_text, new_text), step)

    # --- build, verify, measure -----------------------------------------

    def _build(self, *, require_analysis: bool, measure: list[dict] | None = None) -> BuildResult:
        version = current_version(self.project)
        if version is None or not self.project.model_file.exists():
            raise ToolFailure("there is no model yet; use write_model first")
        analysis = None
        if self.project.analysis_file.exists():
            if load_analysis(self.project.analysis_file).is_ready_for_modeling():
                analysis = self.project.analysis_file
            elif require_analysis:
                raise ToolFailure("analysis.json still has missing values; it cannot be verified")
        elif require_analysis:
            raise ToolFailure("there is no analysis.json to verify against")

        req = BuildRequest(
            model=self.project.model_file,
            out_dir=version.path,
            analysis=analysis,
            mesh=measure is None,
            measure=measure,
            timeout_s=self.build_timeout_s,
        )
        result = self._run(req, self.python)
        if measure is None:
            self.project.append_event(
                "build_finished",
                version=version.number,
                ok=result.ok,
                verified=analysis is not None,
                error=result.error,
            )
        return result

    @staticmethod
    def _describe(result: BuildResult) -> str:
        if result.timed_out:
            return "BUILD FAILED: the model did not finish within the time limit."
        data = result.data
        if not data:
            return f"BUILD FAILED: {result.error}"
        if data.get("error"):
            text = f"BUILD FAILED at stage '{data.get('stage')}': {data['error']}"
            if data.get("traceback"):
                text += "\n" + data["traceback"]
            return text
        build = data["build"]
        size = ", ".join(f"{v:.3f}" for v in build["bbox"]["size"])
        lines = [
            f"BUILD OK in {build['seconds']} s. Bounding box size (X, Y, Z): {size} mm. "
            f"Volume: {build['volume']:.3f} mm3."
        ]
        validity = data["validity"]
        lines.append(
            "Solid: valid and closed."
            if validity["ok"]
            else "Solid problems: " + "; ".join(validity["errors"])
        )
        if data.get("verify_summary"):
            lines.append(data["verify_summary"])
        else:
            lines.append("Not verified (analysis.json is missing or has missing values).")
        return "\n".join(lines)

    def build(self) -> str:
        """Build the current model.py and verify it if the analysis is complete."""
        return self._describe(self._build(require_analysis=False))

    def verify(self) -> str:
        """Build and verify against analysis.json; must PASS before the run ends."""
        result = self._build(require_analysis=True)
        self.project.append_event("verified", ok=result.ok)
        return self._describe(result)

    def measure(self, specs: list[dict]) -> str:
        """Measure the built model, e.g. [{"kind": "diameter", "params": {...}}]."""
        if not specs:
            raise ToolFailure("give at least one measurement")
        result = self._build(require_analysis=False, measure=specs)
        if not result.data or result.data.get("error"):
            return self._describe(result)
        lines = []
        for m in result.data.get("measurements") or []:
            spec = json.dumps(m["spec"], separators=(",", ":"))
            lines.append(
                f"{spec} -> {m['value']:.4f}" if "value" in m else f"{spec} -> ERROR {m['error']}"
            )
        return "\n".join(lines)

    # --- standards -------------------------------------------------------

    def lookup_standard(self, table: str, args: dict) -> str:
        """Values from ISO tables; see TABLES for the arguments."""
        try:
            return json.dumps(lookup(table, **args), indent=2)
        except StandardError as exc:
            raise ToolFailure(str(exc)) from exc
        except TypeError as exc:
            raise ToolFailure(f"{table}: {exc}; {TABLES.get(table, '')}") from exc


def project_from_path(path: str | Path) -> Project:
    project = Project(Path(path))
    if not project.exists():
        raise SystemExit(f"not a DrawCAD project: {path}")
    return project
