"""The whole workflow with a scripted stand-in for Claude that uses the real tools."""

import json
import shutil
import threading
from pathlib import Path

import pytest

from drawcad.agent_runner.base import AgentResult, AgentRun, AgentRunner, Finished, SessionStarted
from drawcad.agent_tools.tools import ProjectTools
from drawcad.cad.runner import BuildResult
from drawcad.core.analysis_schema import load_analysis
from drawcad.core.project import Project
from drawcad.core.versions import create_version, list_versions
from drawcad.core.workflow import UserResolution, Workflow, apply_resolutions, failure_report

FIXTURES = Path(__file__).parents[1] / "fixtures" / "bracket"


def missing_analysis() -> dict:
    data = json.loads((FIXTURES / "analysis.json").read_text(encoding="utf-8"))
    data["dimensions"][5].update(value=None, source="missing", confidence=None, reasoning=None)
    data["issues"][0].update(estimate=None, resolution=None)
    return data


class ScriptedRun(AgentRun):
    def __init__(self, fn, job, on_event):
        self._result = None
        self._thread = threading.Thread(target=self._go, args=(fn, job, on_event))
        self._thread.start()

    def _go(self, fn, job, on_event):
        on_event(SessionStarted("sess-42", "fake", True))
        message = fn(job)
        on_event(Finished(True, "success", "sess-42", 3, message))
        self._result = AgentResult(True, "sess-42", message)

    def cancel(self):
        pass

    def wait(self, timeout=None):
        self._thread.join(timeout)
        return self._result

    def is_running(self):
        return self._thread.is_alive()


class ScriptedClaude(AgentRunner):
    def __init__(self, model_sources: list[str]):
        self.model_sources = list(model_sources)
        self.jobs = []

    def check_environment(self):
        raise NotImplementedError

    def start(self, job, on_event):
        self.jobs.append(job)
        return ScriptedRun(getattr(self, job.phase), job, on_event)

    def _tools(self, job):
        return ProjectTools(Project(job.project_dir), job.phase)

    def analysis(self, job):
        self._tools(job).write_analysis(missing_analysis())
        return "Found 7 dimensions; the pocket depth is missing."

    def estimate(self, job):
        tools = self._tools(job)
        data = load_analysis(Path(job.project_dir) / "analysis.json").model_dump()
        data["issues"][0]["estimate"] = {
            "value": 4.0,
            "confidence": 0.6,
            "reasoning": "Half the plate thickness minus 1.",
        }
        tools.write_analysis(data)
        return "I1: 4.0 mm"

    def model(self, job):
        tools = self._tools(job)
        tools.write_model(self.model_sources.pop(0), "all features")
        tools.build()
        return "Modelled."

    repair = model


@pytest.fixture
def project(tmp_path):
    src = tmp_path / "drawing.png"
    src.write_bytes(b"\x89PNG fake")
    return Project.create(tmp_path, "Bracket", inputs=[src])


class Recorder:
    def __init__(self):
        self.states, self.built, self.logs = [], [], []

    def on_state(self, state, message):
        self.states.append(state)

    def on_log(self, text, kind):
        self.logs.append((kind, text))

    def on_agent_event(self, event):
        pass

    def on_version_built(self, version, ok):
        self.built.append((version, ok))

    def on_result(self, build):
        pass


def test_full_flow_with_estimate(project):
    good = (FIXTURES / "model.py").read_text(encoding="utf-8")
    claude = ScriptedClaude([good])
    rec = Recorder()
    wf = Workflow(project, claude, rec)

    wf.start_analysis()
    wf.wait(30)
    assert wf.state == "needs_input"
    assert project.load_meta().session_id == "sess-42"
    assert (project.input_pages / "page-01.png").exists()

    wf.request_estimates(["I1"])
    wf.wait(30)
    assert load_analysis(project.analysis_file).issues[0].estimate.value == 4.0

    wf.resolve({"I1": UserResolution("estimated")})
    wf.wait(60)
    assert wf.state == "done", rec.logs
    assert rec.states == [
        "analyzing",
        "needs_input",
        "estimating",
        "needs_input",
        "modeling",
        "verifying",
        "done",
    ]
    assert [j.new_session for j in claude.jobs] == [True, False, False]
    assert all(j.session_id == "sess-42" for j in claude.jobs[1:])
    d6 = load_analysis(project.analysis_file).dimension("D6")
    assert d6.source == "estimated" and d6.value == 4.0
    assert rec.built and rec.built[-1][1] is True

    step = wf.export("step")
    assert step.ok and Path(step.data["exports"]["step"]).exists()
    stl = wf.export("stl", "coarse")
    assert stl.ok


def test_failed_verification_triggers_repair(project):
    good = (FIXTURES / "model.py").read_text(encoding="utf-8")
    wrong = good.replace("(HOLE_X, WIDTH / 2, THICKNESS)", "(HOLE_X + 0.5, WIDTH / 2, THICKNESS)")
    claude = ScriptedClaude([wrong, good])
    rec = Recorder()
    wf = Workflow(project, claude, rec)
    wf.start_analysis()
    wf.wait(30)
    wf.resolve({"I1": UserResolution("user", 4.0)})
    wf.wait(90)
    assert wf.state == "done"
    assert [j.phase for j in claude.jobs] == ["analysis", "model", "repair"]
    assert "D5" in claude.jobs[-1].prompt and "attempt 1 of 3" in claude.jobs[-1].prompt


def test_stop_on_missing_data(project):
    wf = Workflow(project, ScriptedClaude([]), Recorder())
    wf.start_analysis()
    wf.wait(30)
    wf.resolve({"I1": UserResolution("stopped")})
    wf.wait(30)
    assert wf.state == "stopped"


def test_apply_resolutions_requires_values():
    from drawcad.core.analysis_schema import Analysis

    analysis = Analysis.model_validate(missing_analysis())
    with pytest.raises(ValueError, match="enter a value"):
        apply_resolutions(analysis, {"I1": UserResolution("user")})
    with pytest.raises(ValueError, match="no estimate"):
        apply_resolutions(analysis, {"I1": UserResolution("estimated")})
    done = apply_resolutions(analysis, {"I1": UserResolution("user", 3.5)})
    assert done.dimension("D6").source == "user" and done.is_ready_for_modeling()


def test_pdf_pages_are_rasterised(tmp_path):
    import pymupdf

    from drawcad.core.inputs import prepare_inputs

    pdf = tmp_path / "drawing.pdf"
    with pymupdf.open() as doc:
        for _ in range(2):
            doc.new_page(width=595, height=842).insert_text((72, 72), "120")
        doc.save(pdf)
    project = Project.create(tmp_path, "pdf", inputs=[pdf])
    pages = prepare_inputs(project, dpi=100)
    assert [p.name for p in pages] == ["page-01.png", "page-02.png"]


class EditingClaude(ScriptedClaude):
    """Also answers chat edits and independent reviews."""

    def edit(self, job):
        tools = self._tools(job)
        source = (Path(job.project_dir) / "model.py").read_text(encoding="utf-8")
        tools.write_model(source.replace("Box(30, 20,", "Box(32, 20,"), "wider pocket")
        tools.build()
        return "Made the pocket 32 mm wide."

    def review(self, job):
        tools = self._tools(job)
        tools.draw_views(["top"])
        tools.report_review(
            "Matches the drawing except the pocket width.",
            [{"severity": "warning", "view": None, "description": "pocket looks wider"}],
        )
        return "Done."


def _finished_project(project, claude, rec, **kw):
    wf = Workflow(project, claude, rec, **kw)
    wf.start_analysis()
    wf.wait(30)
    wf.resolve({"I1": UserResolution("user", 4.0)})
    wf.wait(90)
    assert wf.state == "done", rec.logs
    return wf


def test_dimension_table_change_rebuilds_without_claude(project):
    good = (FIXTURES / "model.py").read_text(encoding="utf-8")
    claude, rec = ScriptedClaude([good]), Recorder()
    wf = _finished_project(project, claude, rec)
    jobs = len(claude.jobs)

    assert wf.editable_dimensions() == {
        "D1": "LENGTH",
        "D2": "WIDTH",
        "D3": "THICKNESS",
        "D4": "HOLE_D",
        "D5": "HOLE_X",
        "D6": "POCKET_DEPTH",
    }
    with pytest.raises(ValueError, match="D7 do not drive"):
        wf.apply_dimension_changes({"D7": 95.0})

    wf.apply_dimension_changes({"D1": 130.0, "D6": 5.0})
    wf.wait(90)
    assert wf.state == "done", rec.logs
    assert len(claude.jobs) == jobs  # Claude was not involved
    analysis = load_analysis(project.analysis_file)
    assert analysis.dimension("D1").value == 130.0 and analysis.dimension("D1").source == "user"
    assert analysis.dimension("D7").value == pytest.approx(100.0)  # derived pitch followed
    assert "LENGTH = 130.0" in project.model_file.read_text(encoding="utf-8")
    assert ("app", "D7 follows the change: 100 mm.") in rec.logs


def test_dimension_change_that_breaks_the_model_is_undone(project):
    good = (FIXTURES / "model.py").read_text(encoding="utf-8")
    wf = _finished_project(project, ScriptedClaude([good]), Recorder())
    before = project.model_file.read_text(encoding="utf-8")
    versions = project.load_meta().current_version
    rec = wf.listener = Recorder()
    wf.apply_dimension_changes({"D4": 100.0})  # the holes remove the whole plate
    wf.wait(90)
    assert wf.state == "failed"
    assert project.model_file.read_text(encoding="utf-8") == before
    assert load_analysis(project.analysis_file).dimension("D4").value == 6.6
    assert project.load_meta().current_version == versions
    del rec


def test_chat_edit_and_independent_review(project):
    good = (FIXTURES / "model.py").read_text(encoding="utf-8")
    claude, rec = EditingClaude([good]), Recorder()
    wf = _finished_project(project, claude, rec, independent_review=True)
    review_job = claude.jobs[-1]
    assert review_job.phase == "review" and review_job.new_session
    assert review_job.session_id != "sess-42"
    assert project.load_meta().session_id == "sess-42"  # the main session is kept
    assert ("review", "Independent check: Matches the drawing except the pocket width.") in rec.logs

    wf.independent_review = False
    wf.start_edit("Make the pocket 32 mm wide.")
    wf.wait(90)
    assert wf.state == "done", rec.logs
    edit_job = claude.jobs[-1]
    assert edit_job.phase == "edit" and not edit_job.new_session
    assert "Make the pocket 32 mm wide." in edit_job.prompt
    assert "Box(32, 20," in project.model_file.read_text(encoding="utf-8")
    assert ("user", "Make the pocket 32 mm wide.") in rec.logs


def test_fix_review_findings_with_one_click(project):
    good = (FIXTURES / "model.py").read_text(encoding="utf-8")
    claude, rec = EditingClaude([good]), Recorder()
    wf = _finished_project(project, claude, rec, independent_review=True)
    review = wf.review_findings()
    assert review is not None and review["findings"][0]["description"] == "pocket looks wider"

    wf.independent_review = False
    wf.start_fix_review()
    wf.wait(90)
    assert wf.state == "done", rec.logs
    job = claude.jobs[-1]
    assert job.phase == "edit" and not job.new_session
    assert "1. WARNING: pocket looks wider" in job.prompt and "zoom_drawing" in job.prompt
    assert ("user", "Fix the findings of the check.") in rec.logs
    assert wf.review_findings() is None  # the new version has not been checked yet


def test_chat_edit_with_attached_picture(project, tmp_path):
    good = (FIXTURES / "model.py").read_text(encoding="utf-8")
    claude, rec = EditingClaude([good]), Recorder()
    wf = _finished_project(project, claude, rec)
    photo = tmp_path / "photo of part.JPG"
    photo.write_bytes(b"jpeg")
    wf.start_edit("make it like on the photo", attachments=[photo])
    wf.wait(90)
    assert wf.state == "done", rec.logs
    stored = sorted((project.root / "attachments").iterdir())
    assert len(stored) == 1 and stored[0].suffix == ".jpg"
    prompt = claude.jobs[-1].prompt
    assert str(stored[0]) in prompt and "Read" in prompt
    assert ("user", "make it like on the photo  [1 picture attached]") in rec.logs
    with pytest.raises(ValueError, match="picture not found"):
        wf.start_edit("again", attachments=[tmp_path / "missing.png"])


def _drawing_png(path: Path, dpi: int) -> Path:
    import pymupdf

    doc = pymupdf.open()
    page = doc.new_page(width=842, height=595)
    page.draw_rect(pymupdf.Rect(100, 100, 400, 300), width=1)
    page.insert_text((450, 120), "R2.5  42.0", fontsize=8)
    page.get_pixmap(dpi=dpi).save(str(path))
    return path


class TranscribingClaude(ScriptedClaude):
    def transcribe(self, job):
        tools = self._tools(job)
        page = tools.project.input_images()[0].name
        tools.write_transcription(
            [
                {
                    "id": "T1",
                    "page": page,
                    "region": [1400, 330, 1600, 380],
                    "kind": "dimension",
                    "text": "R2.5",
                    "certain": True,
                },
                {
                    "id": "T2",
                    "page": page,
                    "region": [1650, 330, 1850, 380],
                    "kind": "dimension",
                    "text": "42.0",
                    "certain": False,
                    "alternatives": ["42.8"],
                    "comment": "the last digit could be 0 or 8",
                },
            ]
        )
        return "2 items, 1 uncertain."


def test_redraw_poor_drawing_then_analyse_with_confirmed_readings(tmp_path):
    src = _drawing_png(tmp_path / "scan.png", 100)
    project = Project.create(tmp_path, "Poor", inputs=[src])
    claude, rec = TranscribingClaude([]), Recorder()
    wf = Workflow(project, claude, rec)
    wf.start_redraw()
    wf.wait(60)
    assert wf.state == "redraw_review", rec.logs
    assert project.load_meta().enhanced
    (page,) = project.input_images()
    import pymupdf

    assert pymupdf.Pixmap(str(page)).width == 3200  # enlarged from 1170 px
    assert (project.redrawn_dir / f"{page.stem}.png").exists()

    from drawcad.core.transcription import load_transcription

    t = load_transcription(project.transcription_file)
    with pytest.raises(ValueError, match="T2"):
        wf.accept_redraw(t)  # nothing is used before the user decides
    t.items[1].text = "42.8"
    t.items[1].confirmed_by_user = True
    wf.accept_redraw(t)
    wf.wait(30)
    job = claude.jobs[-1]
    assert job.phase == "analysis"
    assert '"R2.5"' in job.prompt and '"42.8" (confirmed by the user)' in job.prompt
    assert ("app", "Using 1 enhanced page image(s).") in rec.logs
    assert project.input_images() == [page]  # not re-created from the original


# --- phase 3: switching the AI, history restore, export gate, print check ----

GOOD = (FIXTURES / "model.py").read_text(encoding="utf-8")


@pytest.fixture
def done_project(tmp_path):
    project = Project.create(tmp_path, "bracket", [])
    shutil.copy(FIXTURES / "analysis.json", project.analysis_file)
    shutil.copy(FIXTURES / "model.py", project.model_file)
    create_version(project, "model")
    return project


def test_switching_the_ai_starts_a_new_session(done_project):
    claude = ScriptedClaude([GOOD])
    wf = Workflow(done_project, claude)
    wf.start_modeling()
    wf.wait(120)
    meta = done_project.load_meta()
    assert meta.session_id == "sess-42" and meta.session_provider == "claude"

    gpt = ScriptedClaude([GOOD, GOOD])
    gpt.provider = "chatgpt"
    wf.runner = gpt
    wf.start_modeling()
    wf.wait(120)
    job = gpt.jobs[0]
    assert job.new_session and job.session_id != "sess-42"
    assert job.prompt.startswith("This project was started with another AI assistant")
    assert done_project.load_meta().session_provider == "chatgpt"

    wf.start_modeling()  # same AI again: the session is resumed
    wf.wait(120)
    assert not gpt.jobs[1].new_session and gpt.jobs[1].session_id == "sess-42"


def test_export_only_after_verification_and_restore(done_project):
    wf = Workflow(done_project, ScriptedClaude([]))
    assert not wf.export_allowed()  # not built yet
    assert wf.check_current().ok
    assert wf.export_allowed()
    good = len(list_versions(done_project))

    broken = GOOD.replace("HOLE_D = 6.6", "HOLE_D = 7.6")
    done_project.model_file.write_text(broken, encoding="utf-8")
    create_version(done_project, "broken", author="user")
    assert not wf.check_current().ok
    assert not wf.export_allowed()

    wf.restore(good)
    wf.wait(120)
    assert done_project.load_meta().state == "done"
    assert wf.export_allowed()
    assert done_project.model_file.read_text(encoding="utf-8") == GOOD
    assert list_versions(done_project)[-1].label == f"restored version {good:04d}"
    assert wf._restored_from == f"{good:04d}"


def test_print_check_does_not_touch_the_version(done_project):
    wf = Workflow(done_project, ScriptedClaude([]))
    assert wf.check_current().ok
    result = wf.check_printability((200, 200, 200), 0.8)
    assert result.data["printability"]["fits"]
    assert wf.export_allowed()  # the version's result.json is unchanged


def test_failure_report_has_traceback_and_hints():
    build = BuildResult(
        False,
        False,
        {
            "stage": "build",
            "error": "build() failed: StdFail_NotDone: BRep_API: command not done",
            "traceback": 'File "model.py", line 20, in build\n    fillet(...)',
        },
        "",
    )
    text = failure_report(build)
    assert "line 20" in text and "Hint: Fillets and chamfers" in text


def test_reported_mistake_is_checked_against_the_drawing(project, tmp_path):
    good = (FIXTURES / "model.py").read_text(encoding="utf-8")
    claude, rec = EditingClaude([good]), Recorder()
    wf = _finished_project(project, claude, rec)
    shot = tmp_path / "view.png"
    shot.write_bytes(b"\x89PNG fake")
    wf.start_edit("the hole on the left should be further up", attachments=[shot], mistake=True)
    wf.wait(90)
    assert wf.state == "done", rec.logs
    prompt = claude.jobs[-1].prompt
    assert "reports a mistake" in prompt and "not a verified fact" in prompt
    assert "'Fixed:'" in prompt and "'Not a mistake:'" in prompt
    assert any(
        kind == "user" and text.startswith("Possible mistake: the hole on the left")
        for kind, text in rec.logs
    )


class NoToleranceClaude(ScriptedClaude):
    def analysis(self, job):
        data = missing_analysis()
        data["drawing"]["general_tolerance"] = None
        self._tools(job).write_analysis(data)
        return "No general tolerance on the drawing."


def test_default_tolerance_fills_a_missing_one(project):
    claude, rec = NoToleranceClaude([]), Recorder()
    wf = Workflow(project, claude, rec, default_tolerance="ISO 2768-f")
    wf.start_analysis()
    wf.wait(30)
    assert "ISO 2768-f" in claude.jobs[0].prompt
    analysis = load_analysis(project.analysis_file)
    assert analysis.drawing.general_tolerance == "ISO 2768-f"
    assert any("ISO 2768-f" in text for _, text in rec.logs)
