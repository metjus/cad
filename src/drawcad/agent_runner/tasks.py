"""The user prompt (task) of each phase, built from the project state.

The phase rules live in prompts/*.md (system prompt). The task only carries
what is specific to this run.
"""

from __future__ import annotations

from pathlib import Path

from drawcad.core.project import Project


def _inputs(project: Project) -> str:
    images = project.input_images()
    if not images:
        return "(no input images)"
    return "\n".join(f"- {p}" for p in images)


def transcribe_task(project: Project) -> str:
    meta = project.load_meta()
    return (
        f"Transcribe all text of the drawing for the part '{meta.name}' (it is of poor quality; "
        "the pages below are already enhanced).\n\nInput images:\n" + _inputs(project)
    )


def analysis_task(project: Project, default_tolerance: str | None = None) -> str:
    meta = project.load_meta()
    lines = [
        f"Analyse the {'technical drawing' if meta.mode == 'drawing' else 'photo'} "
        f"for the part '{meta.name}' and write analysis.json.",
        "",
        "Input images:",
        _inputs(project),
    ]
    if meta.note:
        lines += ["", f"Note from the user (purpose, material, process): {meta.note}"]
    if default_tolerance:
        lines += [
            "",
            f"If the drawing states no general tolerance, use the user's default "
            f"'{default_tolerance}' as drawing.general_tolerance and say so in a warning issue.",
        ]
    if project.transcription_file.exists():
        from drawcad.core.transcription import load_transcription, readings_for_analysis

        lines += [
            "",
            "The drawing is of poor quality, so its text was transcribed first and the user "
            "checked every uncertain reading. Use these readings for every dimension, tolerance "
            "and note instead of reading the digits from the image again; use the image for "
            "geometry and for which feature each text belongs to. An item marked UNREADABLE or "
            "NOT confirmed gives no value: the dimension is missing (a blocking issue).",
            readings_for_analysis(load_transcription(project.transcription_file)),
        ]
    if meta.mode == "photo":
        lines += [
            "",
            "This is a photo, not a drawing: set approximate to true.",
            f"Known dimension from the user: {meta.known_dimension}"
            if meta.known_dimension
            else "The user gave no known dimension: estimate the scale and say how.",
        ]
    return "\n".join(lines)


def estimate_task(issue_ids: list[str]) -> str:
    return (
        "Estimate the missing values for these issues of analysis.json: "
        + ", ".join(issue_ids)
        + ". Fill only issues[].estimate for them."
    )


def model_task(project: Project) -> str:
    meta = project.load_meta()
    text = (
        f"Model the part '{meta.name}' from the confirmed analysis.json. "
        "All missing values are resolved. Build feature by feature and finish with verify PASS."
    )
    if meta.note:
        text += f"\nNote from the user: {meta.note}"
    return text


def repair_task(verify_summary: str, attempt: int, max_attempts: int) -> str:
    return (
        f"The app's independent verification failed (repair attempt {attempt} of "
        f"{max_attempts}). Report:\n\n{verify_summary}\n\nFix model.py and verify again."
    )


def edit_task(
    request: str, restored_from: str | None = None, attachments: list[Path] | None = None
) -> str:
    text = ""
    if restored_from:
        text += (
            f"Note: the user restored version {restored_from}; model.py and analysis.json now "
            "have that content. Read them again before changing anything.\n\n"
        )
    text += f"Change requested by the user:\n{request.strip()}"
    if attachments:
        text += (
            "\n\nThe user attached these pictures to the request (photo, sketch or screenshot). "
            "Read each one with the Read tool before changing anything and use what it shows; "
            "a photo shows shape and arrangement, not exact sizes, so take sizes from the request, "
            "the drawing or the analysis, and ask nothing you can see in the picture:\n"
            + "\n".join(f"- {p}" for p in attachments)
        )
    return text


def mistake_task(
    report: str, restored_from: str | None = None, attachments: list[Path] | None = None
) -> str:
    """The user thinks the model is wrong somewhere and suggests where; check before fixing."""
    text = ""
    if restored_from:
        text += (
            f"Note: the user restored version {restored_from}; model.py and analysis.json now "
            "have that content. Read them again before changing anything.\n\n"
        )
    text += (
        "The user reports a mistake in the finished model. Their description is a hint "
        "where to look, not a verified fact, and may be imprecise:\n\n"
        f"{report.strip()}\n\n"
        "1. Find the place they mean: zoom into the drawing there (zoom_drawing), look at the "
        "model with draw_views and render_views, and measure it (measure).\n"
        "2. Decide from the drawing, not from the user's words, whether the model is wrong. "
        "Check the whole feature: position, size, side, through or blind, count, and whether "
        "a dimension was misread in analysis.json.\n"
        "3. If it is wrong: correct analysis.json first if a value was misread "
        "(write_analysis), then model.py and its CHECKS; verify until PASS and compare with "
        "draw_views again.\n"
        "4. If the drawing shows the model is right, change nothing.\n\n"
        "Your final message: say clearly 'Fixed:' or 'Not a mistake:' and give the reason in "
        "one or two sentences, naming the view and dimension of the drawing you relied on."
    )
    if attachments:
        text += (
            "\n\nThe user attached pictures that show the place (a screenshot of the 3D view, "
            "the drawing or a photo). Look at each one first:\n"
            + "\n".join(f"- {p}" for p in attachments)
        )
    return text


def review_task(project: Project) -> str:
    meta = project.load_meta()
    return (
        f"Check the 3D model of the part '{meta.name}' against its drawing, independently.\n\n"
        "Drawing images:\n" + _inputs(project) + "\n\nFinish with report_review."
    )


def fix_review_task(summary: str, findings: list[dict]) -> str:
    lines = [
        "An independent check compared the finished model with the drawing and reported the "
        "differences below. The checker did not see model.py and can be wrong.",
        "",
        f"Summary: {summary}",
        "",
    ]
    for i, f in enumerate(findings, 1):
        where = f" ({f['view']})" if f.get("view") else ""
        lines.append(f"{i}. {f['severity'].upper()}{where}: {f['description']}")
    lines += [
        "",
        "For each finding: zoom into the drawing (zoom_drawing) and decide whether it is real. "
        "If a dimension was misread, correct it in analysis.json (write_analysis) first, then "
        "fix model.py and its CHECKS, verify until PASS and check with draw_views. Leave "
        "findings you can disprove unchanged. In your final message list each finding as "
        "fixed or not a real difference, with one short reason.",
    ]
    return "\n".join(lines)
