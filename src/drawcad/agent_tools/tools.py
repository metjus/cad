"""The tools Claude uses, independent of the MCP transport.

Each public method of ProjectTools is one MCP tool (see server.py). Methods
return plain text for Claude and raise ToolFailure for anything Claude must
fix; the message says what to fix.
"""

from __future__ import annotations

import json
from collections.abc import Callable
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path
from typing import Any

from pydantic import ValidationError

from drawcad.cad.hints import hints_for
from drawcad.cad.params import ParamsError, parse_params
from drawcad.cad.runner import BuildRequest, BuildResult, run_build
from drawcad.cad.sanitize import ModelSourceError, check_model_source, clean_model_source
from drawcad.cad.standards import TABLES, StandardError, lookup
from drawcad.core.analysis_schema import (
    Analysis,
    load_analysis,
    normalize_analysis,
    save_analysis,
)
from drawcad.core.project import Project
from drawcad.core.versions import create_version, current_version

PHASES = ("transcribe", "analysis", "estimate", "model", "repair", "edit", "review")

_MODEL_TOOLS = (
    "get_context",
    "write_model",
    "edit_model",
    "build",
    "verify",
    "measure",
    "draw_views",
    "render_views",
    "zoom_drawing",
    "lookup_standard",
    "check_printability",
)

PHASE_TOOLS: dict[str, tuple[str, ...]] = {
    "transcribe": ("get_context", "zoom_drawing", "write_transcription"),
    "analysis": ("get_context", "write_analysis", "zoom_drawing", "lookup_standard"),
    "estimate": ("get_context", "write_analysis", "zoom_drawing", "lookup_standard"),
    "model": _MODEL_TOOLS,
    "repair": _MODEL_TOOLS,
    "edit": ("write_analysis", *_MODEL_TOOLS),
    # independent check: sees the drawing and the model's views, never model.py
    "review": ("get_context", "zoom_drawing", "draw_views", "render_views", "report_review"),
}

MAX_MODEL_BYTES = 200_000


REVIEW_SEVERITIES = ("error", "warning", "note")
COVERAGE_WARNING_PCT = 85.0
ZOOM_TARGET_PX = 1400  # images larger than ~1568 px are scaled down before Claude sees them
ZOOM_MAX_FACTOR = 4.0


class ToolFailure(ValueError):
    """An error Claude should read and fix."""


@dataclass
class ToolOutput:
    """Text plus images (PNG files) that Claude sees directly."""

    text: str
    images: list[Path] = field(default_factory=list)


def _validation_message(exc: ValidationError, data=None) -> str:
    errors = exc.errors()
    lines = []
    for err in errors[:30]:
        loc = ".".join(str(p) for p in err["loc"]) or "(root)"
        loc = _readable_loc(err["loc"], data) or loc
        msg = err["msg"].removeprefix("Value error, ")
        line = f"- {loc}: {msg}"
        if err.get("type") not in ("missing", "model_type") and "input" in err:
            got = repr(err["input"])
            if len(got) <= 60 and not isinstance(err["input"], dict | list):
                line += f" (got {got})"
        lines.append(line)
    if len(errors) > 30:
        lines.append(f"- ... and {len(errors) - 30} more")
    head = f"analysis.json is not valid ({len(errors)} problem{'s' if len(errors) != 1 else ''}): "
    head += lines[0].removeprefix("- ") if lines else "unknown error"
    return (
        head
        + "\n"
        + "\n".join(lines)
        + "\nFix these fields and call write_analysis again with the whole document. "
        "The parameter schema lists every field and allowed value."
    )


def _readable_loc(loc: tuple, data) -> str:
    """dimensions.3.kind -> dimensions[D4].kind, when the item has an id."""
    parts: list[str] = []
    node = data
    for p in loc:
        if isinstance(p, int) and isinstance(node, list) and 0 <= p < len(node):
            node = node[p]
            ident = node.get("id") if isinstance(node, dict) else None
            parts[-1:] = [f"{parts[-1]}[{ident or p}]"] if parts else [f"[{ident or p}]"]
            continue
        parts.append(str(p))
        node = node.get(p) if isinstance(node, dict) else None
    return ".".join(parts)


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
            ctx["views"] = [
                {"id": v.id, "type": v.type, "source": v.source, "region": v.region}
                for v in analysis.views
            ]
        if self.phase == "review":  # the reviewer judges the result, not the code
            for key in ("model_file", "model_exists", "resolved_issues"):
                ctx.pop(key, None)
        return json.dumps(ctx, indent=2, ensure_ascii=False)

    # --- analysis --------------------------------------------------------

    def write_analysis(self, analysis: dict) -> str:
        """Validate and save analysis.json."""
        meta = self.project.load_meta()
        if isinstance(analysis, str):  # the whole document sent as a JSON string
            try:
                analysis = json.loads(analysis)
            except json.JSONDecodeError as exc:
                raise ToolFailure(
                    f"analysis.json is not valid JSON: {exc}. Pass the document as an object."
                ) from exc
        analysis, adjusted = normalize_analysis(analysis)
        try:
            parsed = Analysis.model_validate(analysis)
        except ValidationError as exc:
            raise ToolFailure(_validation_message(exc, analysis)) from exc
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
        if adjusted:
            summary += " Adjusted spelling: " + "; ".join(adjusted[:10]) + "."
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

    def _check_model_source(self, source: str) -> tuple[str, list[str]]:
        """Clean model.py (fences, typographic characters, imports) and check its contract.

        Returns the cleaned source and notes for the AI (what was fixed, what is missing).
        """
        if not isinstance(source, str) or not source.strip():
            raise ToolFailure("model.py is empty; send the whole file as source")
        if len(source.encode("utf-8")) > MAX_MODEL_BYTES:
            raise ToolFailure("model.py is too large")
        try:
            cleaned = clean_model_source(source)
        except ModelSourceError as exc:
            raise ToolFailure(str(exc)) from exc
        source = cleaned.source
        try:
            params = parse_params(source)
        except ParamsError as exc:
            raise ToolFailure(f"model.py breaks the contract: {exc}") from exc
        known = None
        if self.project.analysis_file.exists():
            known = {d.id for d in load_analysis(self.project.analysis_file).dimensions}
            unknown = sorted({p.dim for p in params if p.dim and p.dim not in known})
            if unknown:
                raise ToolFailure(
                    f"parameter tags refer to unknown dimensions: {', '.join(unknown)}"
                )
        try:
            warnings = check_model_source(source, known)
        except ModelSourceError as exc:
            raise ToolFailure(f"model.py was not saved: {exc}") from exc
        notes = [f"fixed: {f}" for f in cleaned.fixes] + [f"note: {w}" for w in warnings]
        return source, notes

    def write_model(self, source: str, step: str) -> str:
        """Replace model.py completely."""
        source, notes = self._check_model_source(source)
        self.project.model_file.write_text(source, encoding="utf-8")
        version = create_version(self.project, step or "model")
        text = f"Saved model.py as version {version.name} ({step}). Call build to check it."
        if notes:
            text += "\n" + "\n".join(notes)
        return text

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

    def _build(
        self,
        *,
        require_analysis: bool,
        measure: list[dict] | None = None,
        views: list[dict] | None = None,
    ) -> BuildResult:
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
            mesh=measure is None and views is None,
            measure=measure,
            views=views,
            timeout_s=self.build_timeout_s,
        )
        result = self._run(req, self.python)
        if measure is None and views is None:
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
            for hint in hints_for(f"{data['error']}\n{data.get('traceback') or ''}"):
                text += "\nHint: " + hint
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
        if validity.get("healed"):
            lines.append(
                f"Note: the app {validity['healed']}. Fix model.py so this is not needed "
                "(make features overlap instead of touching)."
            )
        for warning in validity.get("warnings") or []:
            lines.append("Warning: " + warning)
        if not validity["ok"]:
            lines += ["Hint: " + h for h in hints_for("; ".join(validity["errors"]))]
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

    def check_printability(self) -> str:
        """3D printing advice for the current model (wall thickness, overhangs, size)."""
        version = current_version(self.project)
        if version is None or not self.project.model_file.exists():
            raise ToolFailure("there is no model yet; use write_model first")
        from drawcad.cad.printability import describe

        req = BuildRequest(
            model=self.project.model_file,
            out_dir=self.project.internal_dir / "printability",
            mesh=False,
            printability={},
            timeout_s=self.build_timeout_s * 2,
        )
        result = self._run(req, self.python)
        if not result.data or result.data.get("error") or "printability" not in result.data:
            return self._describe(result)
        return describe(result.data["printability"])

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

    # --- views -----------------------------------------------------------

    def _view_image(self, source: str) -> Path | None:
        """The page image a view of analysis.json refers to."""
        candidate = Path(source)
        if not candidate.is_absolute():
            candidate = self.project.root / source
        if candidate.is_file():
            return candidate
        name = Path(source).name
        return next((p for p in self.project.input_images() if p.name == name), None)

    def _view_specs(self, views: list[str] | None) -> list[dict]:
        from drawcad.cad.drawviews import VIEW_DIRECTIONS

        drawing_views = []
        if self.project.analysis_file.exists():
            drawing_views = load_analysis(self.project.analysis_file).views
        by_id = {v.id: v for v in drawing_views}
        if not views:  # every drawing view that has a standard direction, else the basics
            views = [v.id for v in drawing_views if v.type in VIEW_DIRECTIONS] or [
                "front",
                "top",
                "right",
            ]
        specs = []
        for name in views:
            if name in by_id:
                v = by_id[name]
                if v.type not in VIEW_DIRECTIONS:
                    raise ToolFailure(
                        f"view {v.id} is a '{v.type}' view; only standard views can be drawn: "
                        + ", ".join(VIEW_DIRECTIONS)
                    )
                spec = {"view": v.type, "id": v.id, "detail": v.type == "detail"}
                image = self._view_image(v.source)
                if image and v.region:
                    spec.update(image=str(image), region=list(v.region))
                specs.append(spec)
            elif name in VIEW_DIRECTIONS:
                specs.append({"view": name})
            else:
                raise ToolFailure(
                    f"unknown view '{name}': use a view id from analysis.json "
                    f"({', '.join(by_id) or 'none'}) or one of {', '.join(VIEW_DIRECTIONS)}"
                )
        return specs

    def draw_views(self, views: list[str] | None = None) -> ToolOutput:
        """2D views with hidden lines; drawing views with a region also get an overlay."""
        result = self._build(require_analysis=False, views=self._view_specs(views))
        if not result.data or result.data.get("error"):
            raise ToolFailure(self._describe(result))
        lines, images = [], []
        for v in result.data.get("views") or []:
            label = f"{v['id']} ({v['view']})" if v.get("id") else v["view"]
            if v.get("error"):
                lines.append(f"{label}: ERROR {v['error']}")
                continue
            w, h = v["model_size_mm"]
            line = f"{label}: model outline {w:.3f} x {h:.3f} mm"
            if "overlay" in v:
                cov = v["coverage_pct"]
                line += (
                    f"; aligned on the drawing at {v['mm_per_px']:.4f} mm/px, "
                    f"{cov:.0f} % of the model's edges lie on drawing lines "
                    f"(mean distance {v['mean_distance_px']:.1f} px)"
                )
                if cov < COVERAGE_WARNING_PCT:
                    line += (
                        " - WARNING: large parts of the model do not match the drawing; look "
                        "for red lines without a drawing line under them"
                    )
                images.append(Path(v["overlay"]))
                line += ". Overlay: red = visible model edges, blue dashed = hidden."
            elif v.get("overlay_error"):
                line += f"; could not align on the drawing: {v['overlay_error']}"
                images.append(Path(v["png"]))
            else:
                images.append(Path(v["png"]))
            lines.append(line)
        lines.append(
            "Compare every line of the drawing with the model: missing or shifted holes, "
            "chamfers, fillets, steps and slots show up as lines that do not match."
        )
        return ToolOutput("\n".join(lines), images)

    def render_views(self, views: list[str] | None = None) -> ToolOutput:
        """Shaded images of the current version."""
        from drawcad.cad.drawviews import VIEW_DIRECTIONS

        views = views or ["iso", "front", "top", "right"]
        unknown = [v for v in views if v not in VIEW_DIRECTIONS]
        if unknown:
            raise ToolFailure(
                f"unknown views {', '.join(unknown)}; use {', '.join(VIEW_DIRECTIONS)}"
            )
        version = current_version(self.project)
        if version is None or not (version.path / "mesh.npz").exists():
            result = self._build(require_analysis=False)
            if not result.ok and not (result.data and result.data.get("mesh")):
                raise ToolFailure(self._describe(result))
            version = current_version(self.project)
        try:
            from drawcad.viewer.render import render_views_isolated

            paths = render_views_isolated(
                version.path, version.path / "renders", views, python=self.python
            )
        except Exception as exc:  # no OpenGL etc.
            raise ToolFailure(f"rendering is not available here: {exc}") from exc
        return ToolOutput(
            f"Shaded views of version {version.name}: {', '.join(views)} "
            "(front = seen from -Y, top = seen from +Z, right = seen from +X).",
            paths,
        )

    def zoom_drawing(self, image: str, region: list[float]) -> ToolOutput:
        """A part of an input page at full resolution (enlarged when small)."""
        import pymupdf

        path = Path(image)
        if not path.is_absolute():
            path = self.project.root / image
        pages = {p.resolve() for p in self.project.input_images()}
        if path.resolve() not in pages:
            by_name = {p.name: p for p in self.project.input_images()}
            if Path(image).name not in by_name:
                raise ToolFailure(
                    "image must be one of the input pages: "
                    + ", ".join(str(p) for p in self.project.input_images())
                )
            path = by_name[Path(image).name]
        if len(region) != 4:
            raise ToolFailure("region is [x0, y0, x1, y1] in pixels of the page image")
        pix = pymupdf.Pixmap(str(path))
        x0, y0, x1, y1 = (float(v) for v in region)
        x0, x1 = max(0.0, min(x0, x1)), min(float(pix.width), max(x0, x1))
        y0, y1 = max(0.0, min(y0, y1)), min(float(pix.height), max(y0, y1))
        w, h = x1 - x0, y1 - y0
        if w < 8 or h < 8:
            raise ToolFailure(
                f"region is empty or outside the image ({pix.width} x {pix.height} px)"
            )
        zoom = min(ZOOM_MAX_FACTOR, ZOOM_TARGET_PX / max(w, h))
        doc = pymupdf.open()
        page = doc.new_page(width=w * zoom, height=h * zoom)
        page.insert_image(
            pymupdf.Rect(-x0 * zoom, -y0 * zoom, (pix.width - x0) * zoom, (pix.height - y0) * zoom),
            filename=str(path),
            keep_proportion=False,
        )
        out_dir = self.project.internal_dir / "zoom"
        out_dir.mkdir(parents=True, exist_ok=True)
        out = out_dir / f"{path.stem}-{int(x0)}-{int(y0)}-{int(x1)}-{int(y1)}.png"
        page.get_pixmap(alpha=False).save(str(out))
        doc.close()
        note = (
            f"{path.name} [{x0:.0f}, {y0:.0f}, {x1:.0f}, {y1:.0f}] of {pix.width} x {pix.height} "
            f"px, shown at {zoom:.2f}x."
        )
        if zoom < 1:
            note += " The region is larger than can be shown sharply; zoom into a smaller one."
        return ToolOutput(note, [out])

    # --- transcription of a poor drawing ---------------------------------

    def write_transcription(self, items: list[dict]) -> ToolOutput:
        """Validate and save transcription.json and draw the clean pages for checking."""
        from drawcad.core.transcription import (
            Transcription,
            render_redrawn,
            save_transcription,
        )

        if isinstance(items, str):
            try:
                items = json.loads(items)
            except json.JSONDecodeError as exc:
                raise ToolFailure(f"items is not valid JSON: {exc}") from exc
        try:
            parsed = Transcription.model_validate({"items": items})
        except ValidationError as exc:
            raise ToolFailure(
                _validation_message(exc, {"items": items})
                .replace("analysis.json", "the transcription")
                .replace("write_analysis", "write_transcription")
            ) from exc
        pages = {p.name: p for p in self.project.input_images()}
        for item in parsed.items:
            page = pages.get(Path(item.page).name)
            if page is None:
                raise ToolFailure(f"{item.id}: page must be one of {', '.join(pages)}")
            item.page = page.name
        save_transcription(parsed, self.project.transcription_file)
        images = []
        for name, page in pages.items():
            out = self.project.redrawn_dir / f"{page.stem}.png"
            images.append(render_redrawn(page, parsed.for_page(name), out))
        uncertain = [i.id for i in parsed.items if not i.certain]
        text = (
            f"Saved {len(parsed.items)} text items, {len(uncertain)} uncertain"
            + (f" ({', '.join(uncertain[:30])})" if uncertain else "")
            + ". The clean pages are attached: blue text is your reading typeset over the "
            "original, red frames are uncertain items. Check that every blue text sits on its "
            "original place and matches it; correct and call again if not."
        )
        return ToolOutput(text, images)

    # --- independent review ---------------------------------------------

    def report_review(self, summary: str, findings: list[dict]) -> str:
        """Store the independent reviewer's verdict for the current version."""
        version = current_version(self.project)
        if version is None:
            raise ToolFailure("there is no model version to review")
        clean = []
        for i, f in enumerate(findings):
            severity = f.get("severity")
            text = (f.get("description") or "").strip()
            if severity not in REVIEW_SEVERITIES or not text:
                raise ToolFailure(
                    f"finding {i + 1}: needs severity ({', '.join(REVIEW_SEVERITIES)}) "
                    "and description"
                )
            clean.append({"severity": severity, "view": f.get("view"), "description": text})
        review = {
            "version": version.number,
            "created": datetime.now().isoformat(timespec="seconds"),
            "summary": summary.strip(),
            "findings": clean,
            "ok": not any(f["severity"] == "error" for f in clean),
        }
        (version.path / "review.json").write_text(
            json.dumps(review, indent=2, ensure_ascii=False), encoding="utf-8"
        )
        self.project.append_event("reviewed", version=version.number, ok=review["ok"])
        errors = sum(f["severity"] == "error" for f in clean)
        return f"Review saved for version {version.name}: {len(clean)} findings, {errors} errors."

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
