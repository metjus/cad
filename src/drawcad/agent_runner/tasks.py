"""The user prompt (task) of each phase, built from the project state.

The phase rules live in prompts/*.md (system prompt). The task only carries
what is specific to this run.
"""

from __future__ import annotations

from drawcad.core.project import Project


def _inputs(project: Project) -> str:
    images = project.input_images()
    if not images:
        return "(no input images)"
    return "\n".join(f"- {p}" for p in images)


def analysis_task(project: Project) -> str:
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


def edit_task(request: str, restored_from: str | None = None) -> str:
    text = ""
    if restored_from:
        text += (
            f"Note: the user restored version {restored_from}; model.py and analysis.json now "
            "have that content. Read them again before changing anything.\n\n"
        )
    return text + f"Change requested by the user:\n{request.strip()}"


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
