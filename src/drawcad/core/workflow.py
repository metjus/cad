"""The modelling workflow (docs/ARCHITECTURE.md, chapter 4), without any UI.

    new -> analyzing -> needs_input -> (estimating ->) modeling -> verifying -> done
                                 \\-> stopped          repairing <-/   \\-> failed

Long steps run on a background thread; the UI follows them through the
WorkflowListener callbacks (called from that thread).
"""

from __future__ import annotations

import threading
import time
import uuid
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path
from typing import Literal, Protocol

from drawcad.agent_runner import tasks
from drawcad.agent_runner.base import AgentEvent, AgentJob, AgentResult, AgentRunner, SessionStarted
from drawcad.cad.runner import BuildRequest, BuildResult, run_build
from drawcad.core.analysis_schema import Analysis, load_analysis, save_analysis
from drawcad.core.inputs import prepare_inputs
from drawcad.core.project import Project, State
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


class Workflow:
    def __init__(
        self,
        project: Project,
        runner: AgentRunner,
        listener: WorkflowListener | None = None,
        python: str | None = None,
        build_timeout_s: float = 60.0,
        builder: Callable[[BuildRequest, str | None], BuildResult] = run_build,
    ):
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

    def _run_agent(self, phase, prompt: str) -> AgentResult:
        meta = self.project.load_meta()
        new_session = meta.session_id is None
        session_id = meta.session_id or str(uuid.uuid4())
        job = AgentJob(
            phase, self.project.root, prompt, session_id=session_id, new_session=new_session
        )

        def on_event(event: AgentEvent) -> None:
            if isinstance(event, SessionStarted) and event.session_id:
                self.project.update_meta(session_id=event.session_id)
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
        if new_session and self.project.load_meta().session_id is None and result.session_id:
            self.project.update_meta(session_id=result.session_id)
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

    def _analysis(self) -> None:
        self._set_state("analyzing")
        pages = prepare_inputs(self.project)
        self.listener.on_log(f"Prepared {len(pages)} page image(s).", "app")
        result = self._run_agent("analysis", tasks.analysis_task(self.project))
        if self._agent_failed(result):
            return
        if not self.project.analysis_file.exists():
            self._set_state("failed", "Claude finished without writing analysis.json.")
            return
        self._after_analysis()

    def _after_analysis(self) -> None:
        analysis = load_analysis(self.project.analysis_file)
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
                self._set_state("done", "The model passed verification.")
                return
            summary = build.data.get("verify_summary") or build.error or "verification failed"
            self.listener.on_log(summary, "verify")
            if attempt > MAX_REPAIRS:
                break
            self._set_state("repairing", f"Repair attempt {attempt} of {MAX_REPAIRS}.")
            result = self._run_agent("repair", tasks.repair_task(summary, attempt, MAX_REPAIRS))
            if self._agent_failed(result):
                return
        self._set_state("failed", "The model still fails verification after repairs.")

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
