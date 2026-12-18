"""The modelling workflow (docs/ARCHITECTURE.md, chapter 4), without any UI.

    new -> analyzing -> needs_input -> (estimating ->) modeling -> verifying -> done
                                 \\-> stopped          repairing <-/   \\-> failed

    done -> editing (chat) -> verifying ...
    done -> verifying (dimension table changed by the user, no Claude) -> done | failed
    done -> reviewing (optional independent check, fresh session) -> done

Long steps run on a background thread; the UI follows them through the
WorkflowListener callbacks (called from that thread).
"""

from __future__ import annotations

import json
import shutil
import threading
import time
import uuid
from collections.abc import Callable
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Literal, Protocol

from drawcad.agent_runner import tasks
from drawcad.agent_runner.base import AgentEvent, AgentJob, AgentResult, AgentRunner, SessionStarted
from drawcad.cad.params import ParamsError, apply_overrides, parse_params
from drawcad.cad.runner import BuildRequest, BuildResult, run_build
from drawcad.core.analysis_schema import Analysis, load_analysis, save_analysis
from drawcad.core.inputs import low_resolution_pages, prepare_inputs
from drawcad.core.project import Project, State
from drawcad.core.quality import enhance_image
from drawcad.core.transcription import (
    Transcription,
    load_transcription,
    render_redrawn,
    save_transcription,
)
from drawcad.core.versions import create_version, current_version

MAX_REPAIRS = 3
EVENT_POLL_S = 0.5


class WorkflowListener(Protocol):
    def on_state(self, state: State, message: str) -> None: ...
    def on_log(self, text: str, kind: str) -> None: ...
    def on_agent_event(self, event: AgentEvent) -> None: ...
    def on_version_built(self, version: int, ok: bool) -> None: ...
    def on_result(self, build: BuildResult) -> None: ...


class NullListener:
    def on_state(self, state, message):
        pass

    def on_log(self, text, kind):
        pass

    def on_agent_event(self, event):
        pass

    def on_version_built(self, version, ok):
        pass

    def on_result(self, build):
        pass


class WorkflowBusy(RuntimeError):
    pass


class EditError(ValueError):
    """A change in the dimension table that cannot be applied without Claude."""


@dataclass(frozen=True)
class UserResolution:
    method: Literal["user", "estimated", "stopped"]
    value: float | None = None


def apply_resolutions(analysis: Analysis, resolutions: dict[str, UserResolution]) -> Analysis:
    """Write the user's choices for blocking issues into the analysis.

    "user": the value the user typed; "estimated": the issue's estimate,
    accepted by the user. The dimension's value and source are updated too.
    """
    data = analysis.model_dump()
    dims = {d["id"]: d for d in data["dimensions"]}
    for issue in data["issues"]:
        choice = resolutions.get(issue["id"])
        if choice is None:
            continue
        dim = dims.get(issue.get("dimension") or "")
        if choice.method == "stopped":
            issue["resolution"] = {"method": "stopped", "value": None}
            continue
        if choice.method == "user":
            if choice.value is None:
                raise ValueError(f"{issue['id']}: enter a value")
            value = float(choice.value)
            if dim is not None:
                dim.update(value=value, source="user", confidence=None, reasoning=None)
        else:
            estimate = issue.get("estimate")
            if not estimate:
                raise ValueError(f"{issue['id']}: there is no estimate to accept")
            value = float(choice.value if choice.value is not None else estimate["value"])
            if dim is not None:
                dim.update(
                    value=value,
                    source="estimated",
                    confidence=estimate["confidence"],
                    reasoning=estimate["reasoning"],
                )
        issue["resolution"] = {"method": choice.method, "value": value}
    return Analysis.model_validate(data)


def describe_printability(report: dict) -> str:
    from drawcad.cad.printability import describe

    return describe(report)


def failure_report(build: BuildResult) -> str:
    """Everything an AI needs to repair a failed build: error, traceback, problems, hints."""
    from drawcad.cad.hints import hints_for

    data = build.data or {}
    parts: list[str] = []
    if data.get("error") or not data:
        parts.append(f"Build failed at stage '{data.get('stage', '?')}': {build.error}")
        if data.get("traceback"):
            parts.append(data["traceback"])
    validity = data.get("validity") or {}
    if validity and not validity.get("ok"):
        parts.append("Solid problems: " + "; ".join(validity.get("errors") or []))
    if data.get("verify_summary"):
        parts.append(data["verify_summary"])
    if not parts:
        parts.append(build.error or "verification failed")
    hints = hints_for("\n".join(parts))
    parts += [f"Hint: {h}" for h in hints]
    return "\n".join(parts)


class Workflow:
    def __init__(
        self,
        project: Project,
        runner: AgentRunner,
        listener: WorkflowListener | None = None,
        python: str | None = None,
        build_timeout_s: float = 60.0,
        builder: Callable[[BuildRequest, str | None], BuildResult] = run_build,
        independent_review: bool = False,
        default_tolerance: str | None = None,
    ):
        self.independent_review = independent_review
        self.default_tolerance = default_tolerance  # for drawings without a general tolerance
        self.project = project
        self.runner = runner
        self.listener = listener or NullListener()
        self.python = python
        self.build_timeout_s = build_timeout_s
        self._build = builder
        self._lock = threading.Lock()
        self._thread: threading.Thread | None = None
        self._current_run = None
        self._cancelled = False
        self._restored_from: str | None = None  # told to the AI with the next change

    # --- state -----------------------------------------------------------

    @property
    def state(self) -> State:
        return self.project.load_meta().state

    def _set_state(self, state: State, message: str = "") -> None:
        self.project.update_meta(state=state)
        self.listener.on_state(state, message)

    def busy(self) -> bool:
        return self._thread is not None and self._thread.is_alive()

    def wait(self, timeout: float | None = None) -> None:
        if self._thread is not None:
            self._thread.join(timeout)

    def _start(self, target: Callable[[], None]) -> None:
        with self._lock:
            if self.busy():
                raise WorkflowBusy("another step is still running")
            self._cancelled = False
            self._thread = threading.Thread(target=self._guarded(target), daemon=True)
            self._thread.start()

    def _guarded(self, target: Callable[[], None]) -> Callable[[], None]:
        def run() -> None:
            try:
                target()
            except Exception as exc:  # report, never kill the app
                self.listener.on_log(f"Unexpected error: {exc}", "error")
                self._set_state("failed", str(exc))

        return run

    def cancel(self) -> None:
        self._cancelled = True
        if self._current_run is not None:
            self._current_run.cancel()

    # --- agent -----------------------------------------------------------

    def _run_agent(self, phase, prompt: str, separate_session: bool = False) -> AgentResult:
        """Run Claude. All phases share one session, except a separate one (the review)."""
        meta = self.project.load_meta()
        provider = getattr(self.runner, "provider", "claude")
        other_provider = (meta.session_provider or "claude") != provider
        new_session = separate_session or meta.session_id is None or other_provider
        session_id = str(uuid.uuid4()) if new_session else meta.session_id
        if new_session and not separate_session and meta.session_id and other_provider:
            prompt = (
                "This project was started with another AI assistant. Look at get_context, "
                "analysis.json and model.py (if they exist) before you continue.\n\n" + prompt
            )
        job = AgentJob(
            phase, self.project.root, prompt, session_id=session_id, new_session=new_session
        )

        def on_event(event: AgentEvent) -> None:
            if isinstance(event, SessionStarted) and event.session_id and not separate_session:
                self.project.update_meta(session_id=event.session_id, session_provider=provider)
            self.listener.on_agent_event(event)

        _, offset = self.project.read_events()
        run = self.runner.start(job, on_event)
        self._current_run = run
        try:
            while run.is_running():
                time.sleep(EVENT_POLL_S)
                offset = self._forward_build_events(offset)
            result = run.wait()
            self._forward_build_events(offset)
        finally:
            self._current_run = None
        if (
            not separate_session
            and new_session
            and self.project.load_meta().session_id is None
            and result.session_id
        ):
            self.project.update_meta(session_id=result.session_id, session_provider=provider)
        return result

    def _forward_build_events(self, offset: int) -> int:
        events, offset = self.project.read_events(offset)
        for e in events:
            if e.get("type") == "build_finished":
                self.listener.on_version_built(int(e["version"]), bool(e.get("ok")))
        return offset

    def _agent_failed(self, result: AgentResult) -> bool:
        if result.cancelled or self._cancelled:
            self._set_state("stopped", "Cancelled.")
            return True
        if not result.ok:
            self.listener.on_log(result.message, "error")
            self._set_state("failed", result.message)
            return True
        self.listener.on_log(result.message, "claude")
        return False

    # --- steps -----------------------------------------------------------

    def start_analysis(self) -> None:
        self._start(self._analysis)

    # --- poor drawings: enhance, transcribe, let the user confirm ------------

    def start_redraw(self) -> None:
        """Enhance the pages and let Claude transcribe their text for the user to check."""
        self._start(self._redraw)

    def _redraw(self) -> None:
        self._set_state("transcribing")
        pages = prepare_inputs(self.project)
        for page in pages:
            enhanced = page.with_name(page.stem + ".png")
            size = enhance_image(page, enhanced)
            if enhanced != page:
                page.unlink()
            self.listener.on_log(f"Enhanced {enhanced.name} to {size[0]} x {size[1]} px.", "app")
        self.project.update_meta(enhanced=True)
        self.project.transcription_file.unlink(missing_ok=True)
        result = self._run_agent("transcribe", tasks.transcribe_task(self.project))
        if self._agent_failed(result):
            return
        if not self.project.transcription_file.exists():
            self._set_state("failed", "Claude finished without transcribing the drawing.")
            return
        t = load_transcription(self.project.transcription_file)
        open_items = len(t.open_items())
        self._set_state(
            "redraw_review",
            f"{len(t.items)} text items read, {open_items} need your check."
            if open_items
            else f"{len(t.items)} text items read, all of them clearly.",
        )

    def accept_redraw(self, transcription: Transcription) -> None:
        """The user checked the transcription: save it, redraw the pages, start the analysis."""
        if transcription.open_items():
            ids = ", ".join(i.id for i in transcription.open_items())
            raise ValueError(f"confirm or mark as unreadable first: {ids}")
        save_transcription(transcription, self.project.transcription_file)
        self.render_redrawn_pages(transcription)
        self.start_analysis()

    def render_redrawn_pages(self, transcription: Transcription) -> list[Path]:
        out = []
        for page in self.project.input_images():
            target = self.project.redrawn_dir / f"{page.stem}.png"
            out.append(render_redrawn(page, transcription.for_page(page.name), target))
        return out

    def _analysis(self) -> None:
        self._set_state("analyzing")
        if self.project.load_meta().enhanced and self.project.input_images():
            pages = self.project.input_images()  # enhanced and transcribed: keep them
            self.listener.on_log(f"Using {len(pages)} enhanced page image(s).", "app")
            small = []
        else:
            pages = prepare_inputs(self.project)
            self.listener.on_log(f"Prepared {len(pages)} page image(s).", "app")
            small = low_resolution_pages(pages)
        if small:
            self.listener.on_log(
                "Low resolution: " + ", ".join(small) + ". Small dimension text may be "
                "unreadable; a PDF or a scan at 300 dpi gives better results.",
                "verify",
            )
        result = self._run_agent(
            "analysis", tasks.analysis_task(self.project, self.default_tolerance)
        )
        if self._agent_failed(result):
            return
        if not self.project.analysis_file.exists():
            self._set_state("failed", "Claude finished without writing analysis.json.")
            return
        self._after_analysis()

    def _after_analysis(self) -> None:
        analysis = load_analysis(self.project.analysis_file)
        if self.default_tolerance and not analysis.drawing.general_tolerance:
            data = analysis.model_dump()
            data["drawing"]["general_tolerance"] = self.default_tolerance
            analysis = Analysis.model_validate(data)
            save_analysis(analysis, self.project.analysis_file)
            self.listener.on_log(
                f"The drawing gives no general tolerance; using your default "
                f"{self.default_tolerance}.",
                "app",
            )
        if any(i.resolution and i.resolution.method == "stopped" for i in analysis.issues):
            self._set_state("stopped", "Modelling stopped because of missing data.")
        elif analysis.is_ready_for_modeling():
            self._modeling()
        else:
            n = len(analysis.blocking_issues())
            self._set_state("needs_input", f"{n} item(s) need your input.")

    def request_estimates(self, issue_ids: list[str]) -> None:
        if not issue_ids:
            raise ValueError("choose at least one item to estimate")
        self._start(lambda: self._estimate(issue_ids))

    def _estimate(self, issue_ids: list[str]) -> None:
        self._set_state("estimating")
        result = self._run_agent("estimate", tasks.estimate_task(issue_ids))
        if self._agent_failed(result):
            return
        self._set_state("needs_input", "Estimates are ready for your review.")

    def resolve(self, resolutions: dict[str, UserResolution]) -> None:
        """Apply the user's answers; continue with modelling when nothing is left."""
        analysis = apply_resolutions(load_analysis(self.project.analysis_file), resolutions)
        save_analysis(analysis, self.project.analysis_file)
        create_version(self.project, "missing data resolved", author="user")
        self._start(self._after_analysis)

    def start_modeling(self) -> None:
        self._start(self._modeling)

    def _modeling(self) -> None:
        self._set_state("modeling")
        result = self._run_agent("model", tasks.model_task(self.project))
        if self._agent_failed(result):
            return
        self._verify_and_repair()

    def _verify_and_repair(self) -> None:
        for attempt in range(1, MAX_REPAIRS + 2):
            self._set_state("verifying")
            build = self.check_current()
            self.listener.on_result(build)
            if build.ok:
                if self.independent_review:
                    self._review()
                self._set_state("done", "The model passed verification.")
                return
            summary = failure_report(build)
            self.listener.on_log(summary.split("\n", 1)[0], "verify")
            if attempt > MAX_REPAIRS:
                break
            self._set_state("repairing", f"Repair attempt {attempt} of {MAX_REPAIRS}.")
            result = self._run_agent("repair", tasks.repair_task(summary, attempt, MAX_REPAIRS))
            if self._agent_failed(result):
                return
        self._set_state("failed", "The model still fails verification after repairs.")

    def start_repair(self) -> None:
        """Let Claude fix a model that fails verification (e.g. after a table edit)."""
        self._start(self._verify_and_repair)

    # --- changes after the model is done ----------------------------------

    def start_edit(
        self,
        request: str,
        restored_from: str | None = None,
        attachments: list[Path] | None = None,
        mistake: bool = False,
    ) -> None:
        """A change described in words (chat), optionally with pictures; the AI edits, then the
        usual verification. mistake=True: the user reports an error and suggests where; the
        AI checks it against the drawing before it changes anything."""
        if not request.strip():
            raise ValueError("describe the change")
        if not self.project.model_file.exists():
            raise ValueError("there is no model to change yet")
        copied = self._store_attachments(attachments or [])
        restored_from = restored_from or self._restored_from
        self._restored_from = None
        self._start(lambda: self._edit(request, restored_from, attachments=copied, mistake=mistake))

    def _store_attachments(self, files: list[Path]) -> list[Path]:
        """Copy pictures into the project, where Claude may read them and they stay on record."""
        if not files:
            return []
        folder = self.project.root / "attachments"
        folder.mkdir(parents=True, exist_ok=True)
        stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
        copied = []
        for i, src in enumerate(files, 1):
            src = Path(src)
            if not src.is_file():
                raise ValueError(f"picture not found: {src}")
            dest = folder / f"{stamp}-{i}{src.suffix.lower()}"
            shutil.copy2(src, dest)
            copied.append(dest)
        return copied

    def _edit(
        self,
        request: str,
        restored_from: str | None,
        log_text: str | None = None,
        attachments: list[Path] | None = None,
        mistake: bool = False,
    ) -> None:
        self._set_state("editing")
        line = log_text or request.strip()
        if mistake:
            line = "Possible mistake: " + line
        if attachments:
            line += f"  [{len(attachments)} picture{'s' if len(attachments) > 1 else ''} attached]"
        self.listener.on_log(line, "user")
        task = (
            tasks.mistake_task(request, restored_from, attachments)
            if mistake
            else tasks.edit_task(request, restored_from, attachments)
        )
        result = self._run_agent("edit", task)
        if self._agent_failed(result):
            return
        self._verify_and_repair()

    def review_findings(self) -> dict | None:
        """The review of the current version, if it reported anything to fix."""
        version = current_version(self.project)
        path = version.path / "review.json" if version else None
        if path is None or not path.exists():
            return None
        review = json.loads(path.read_text(encoding="utf-8"))
        actionable = [f for f in review["findings"] if f["severity"] in ("error", "warning")]
        return {**review, "findings": actionable} if actionable else None

    def start_fix_review(self) -> None:
        """Send the findings of the independent check to Claude to fix (one click)."""
        review = self.review_findings()
        if review is None:
            raise ValueError("the independent check found nothing to fix")
        request = tasks.fix_review_task(review["summary"], review["findings"])
        self._start(lambda: self._edit(request, None, log_text="Fix the findings of the check."))

    def editable_dimensions(self) -> dict[str, str]:
        """Dimension ids that drive a model parameter, mapped to the parameter name."""
        if not self.project.model_file.exists():
            return {}
        try:
            params = parse_params(self.project.model_file.read_text(encoding="utf-8"))
        except ParamsError:
            return {}
        return {p.dim: p.name for p in params if p.dim}

    def apply_dimension_changes(self, changes: dict[str, float]) -> None:
        """New values from the dimension table: rebuild and verify without Claude.

        Dimensions that drive a parameter change both analysis.json (source
        'user') and the parameter literal in model.py. Derived dimensions
        without a parameter of their own (e.g. a pitch computed from two
        others) take the value the rebuilt model measures, with a note.
        """
        if not changes:
            return
        editable = self.editable_dimensions()
        not_editable = sorted(set(changes) - set(editable))
        if not_editable:
            raise EditError(
                f"{', '.join(not_editable)} do not drive a parameter of the model; "
                "describe the change in the chat instead"
            )
        for dim, value in changes.items():
            if not value > 0:
                raise EditError(f"{dim}: the value must be greater than 0")
        self._start(lambda: self._apply_dimension_changes(changes))

    def _apply_dimension_changes(self, changes: dict[str, float]) -> None:
        self._set_state("verifying", "Rebuilding with the new dimensions.")
        source = self.project.model_file.read_text(encoding="utf-8")
        analysis = load_analysis(self.project.analysis_file)
        old_source, old_analysis = source, analysis
        data = analysis.model_dump()
        dims = {d["id"]: d for d in data["dimensions"]}
        for dim_id, value in changes.items():
            dims[dim_id].update(value=float(value), source="user", confidence=None, reasoning=None)
        self.project.model_file.write_text(apply_overrides(source, changes), encoding="utf-8")
        save_analysis(Analysis.model_validate(data), self.project.analysis_file)
        names = ", ".join(f"{k} = {v:g}" for k, v in changes.items())

        derived = self._remeasure_derived(set(changes))
        if derived is None:  # the model no longer builds: put everything back
            self.project.model_file.write_text(old_source, encoding="utf-8")
            save_analysis(old_analysis, self.project.analysis_file)
            self._set_state(
                "failed",
                f"With {names} the model is no longer one valid solid; the change was undone.",
            )
            return
        for dim_id, value in derived.items():
            self.listener.on_log(f"{dim_id} follows the change: {value:g} mm.", "app")

        create_version(self.project, f"dimensions changed: {names}", author="user")
        build = self.check_current()
        self.listener.on_result(build)
        if build.ok:
            self._set_state("done", f"Rebuilt with {names}; all dimensions pass.")
        else:
            summary = failure_report(build).split("\n", 1)[0]
            self.listener.on_log(summary, "verify")
            self._set_state(
                "failed",
                "The changed model fails verification. Use 'Fix with Claude' to repair it.",
            )

    def _remeasure_derived(self, changed: set[str]) -> dict[str, float] | None:
        """Update derived dimensions without own parameter from the rebuilt model."""
        analysis = load_analysis(self.project.analysis_file)
        driving = set(self.editable_dimensions())
        derived_ids = {
            d.id
            for d in analysis.dimensions
            if d.source == "derived" and d.id not in driving and d.id not in changed
        }
        version = current_version(self.project)
        probe = BuildRequest(
            model=self.project.model_file,
            out_dir=self.project.internal_dir / "probe",
            mesh=False,
            timeout_s=self.build_timeout_s,
        )
        result = self._build(probe, self.python)
        if not result.data or result.data.get("error"):
            return None
        if not (result.data.get("validity") or {}).get("ok"):
            return None  # e.g. a hole wider than the plate splits the part
        checks = [c for c in result.data["build"]["checks"] if c["dim"] in derived_ids]
        if not checks:
            return {}
        probe.measure = [{"kind": c["kind"], "params": c["params"]} for c in checks]
        result = self._build(probe, self.python)
        if not result.data or result.data.get("error"):
            return None
        updates = {}
        for check, m in zip(checks, result.data.get("measurements") or [], strict=False):
            if "value" in m:
                updates[check["dim"]] = round(float(m["value"]), 6)
        if updates:
            data = analysis.model_dump()
            for d in data["dimensions"]:
                if d["id"] in updates and abs(d["value"] - updates[d["id"]]) > 1e-9:
                    d["reasoning"] = (
                        f"{d.get('reasoning') or ''} (updated to {updates[d['id']]:g} after "
                        f"{', '.join(sorted(changed))} changed)"
                    ).strip()
                    d["value"] = updates[d["id"]]
            save_analysis(Analysis.model_validate(data), self.project.analysis_file)
        del version
        return updates

    # --- independent review -----------------------------------------------

    def start_review(self) -> None:
        self._start(self._review_only)

    def _review_only(self) -> None:
        self._review()
        self._set_state("done", "Review finished.")

    def _review(self) -> None:
        """Fresh Claude session that sees only the drawing and the model's views."""
        self._set_state("reviewing", "Independent check of the model against the drawing.")
        result = self._run_agent("review", tasks.review_task(self.project), separate_session=True)
        if result.cancelled or self._cancelled or not result.ok:
            self.listener.on_log(f"Independent check did not finish: {result.message}", "error")
            return
        version = current_version(self.project)
        review_file = version.path / "review.json" if version else None
        if review_file is None or not review_file.exists():
            self.listener.on_log("The independent check wrote no result.", "error")
            return
        review = json.loads(review_file.read_text(encoding="utf-8"))
        self.listener.on_log(f"Independent check: {review['summary']}", "review")
        for f in review["findings"]:
            where = f" ({f['view']})" if f.get("view") else ""
            kind = "error" if f["severity"] == "error" else "review"
            self.listener.on_log(f"{f['severity'].upper()}{where}: {f['description']}", kind)

    # --- synchronous helpers (call from any thread) ----------------------

    def check_current(self) -> BuildResult:
        """Independent build and verification of the current version."""
        version = current_version(self.project)
        if version is None or not self.project.model_file.exists():
            return BuildResult(False, False, {"error": "there is no model yet"}, "")
        req = BuildRequest(
            model=self.project.model_file,
            out_dir=version.path,
            analysis=self.project.analysis_file,
            mesh=True,
            timeout_s=self.build_timeout_s,
        )
        result = self._build(req, self.python)
        self.listener.on_version_built(version.number, result.ok)
        return result

    def export(self, fmt: str, quality: str = "standard", path: Path | None = None) -> BuildResult:
        version = current_version(self.project)
        if version is None:
            raise ValueError("there is no model to export")
        name = self.project.load_meta().name
        from drawcad.core.project import slugify

        target = path or self.project.exports_dir / f"{slugify(name)}-v{version.name}.{fmt}"
        req = BuildRequest(
            model=self.project.model_file,
            out_dir=self.project.internal_dir / "export",
            mesh=False,
            exports=[(fmt, quality, target)],
            timeout_s=self.build_timeout_s * 2,
        )
        return self._build(req, self.python)

    def check_printability(
        self, printer: tuple[float, float, float] | None = None, min_wall: float | None = None
    ) -> BuildResult:
        """3D printing advice for the current version (no AI)."""
        version = current_version(self.project)
        if version is None or not self.project.model_file.exists():
            raise ValueError("there is no model to check")
        opts: dict = {}
        if printer:
            opts["printer"] = list(printer)
        if min_wall:
            opts["min_wall"] = min_wall
        req = BuildRequest(
            model=self.project.model_file,
            out_dir=self.project.internal_dir / "printability",
            mesh=False,
            printability=opts,
            timeout_s=self.build_timeout_s * 2,
        )
        return self._build(req, self.python)

    # --- version history ----------------------------------------------------

    def restore(self, number: int) -> None:
        """Make an old version current (as a new version), then build and verify it."""
        from drawcad.core.versions import restore_version

        if self.busy():
            raise WorkflowBusy("another step is still running")
        version = restore_version(self.project, number)
        self._restored_from = f"{number:04d}"
        self.listener.on_log(f"Restored version {number:04d} as {version.name}.", "app")
        self._start(self._check_restored)

    def _check_restored(self) -> None:
        if not self.project.model_file.exists():
            if self.project.analysis_file.exists():
                analysis = load_analysis(self.project.analysis_file)
                if analysis.is_ready_for_modeling():
                    self._set_state("stopped", "Restored an analysis without a model.")
                else:
                    self._set_state("needs_input", "Restored an analysis with missing values.")
            else:
                self._set_state("new", "Restored a version without analysis or model.")
            return
        self._set_state("verifying", "Checking the restored version.")
        build = self.check_current()
        self.listener.on_result(build)
        if build.ok:
            self._set_state("done", "The restored version passes verification.")
        else:
            self.listener.on_log(failure_report(build).split("\n", 1)[0], "verify")
            self._set_state("failed", "The restored version fails verification.")

    def export_allowed(self) -> bool:
        """Only a version that passed verification is exported."""
        version = current_version(self.project)
        result = version.result() if version else None
        return bool(result and result.get("ok") and result.get("verify"))
