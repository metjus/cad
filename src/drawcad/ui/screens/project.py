"""Project screen: step log, 3D viewer, missing data, dimension table, export."""

from __future__ import annotations

import os
import subprocess
import sys
import threading
from pathlib import Path

from PySide6.QtCore import Signal
from PySide6.QtWidgets import (
    QCheckBox,
    QComboBox,
    QDialog,
    QFileDialog,
    QFrame,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QMessageBox,
    QPlainTextEdit,
    QPushButton,
    QScrollArea,
    QSplitter,
    QStackedWidget,
    QVBoxLayout,
    QWidget,
)

from drawcad.app.settings import AppSettings
from drawcad.core.analysis_schema import Analysis, load_analysis
from drawcad.core.project import Project
from drawcad.core.versions import current_version, get_version
from drawcad.core.workflow import EditError, Workflow, WorkflowBusy, describe_printability
from drawcad.ui import strings_en as S
from drawcad.ui.bridge import WorkflowBridge
from drawcad.ui.widgets.brand import StepPipeline
from drawcad.ui.widgets.compare_dialog import CompareDialog
from drawcad.ui.widgets.dimension_table import DimensionTable
from drawcad.ui.widgets.drop import (
    IMAGE_SUFFIXES,
    AttachmentStrip,
    DropGroupBox,
    install_paste_shortcut,
)
from drawcad.ui.widgets.history_dialog import HistoryDialog
from drawcad.ui.widgets.issue_card import IssueCard
from drawcad.ui.widgets.step_log import StepLog
from drawcad.viewer.view_widget import ModelViewer

RUNNING = {
    "transcribing",
    "analyzing",
    "estimating",
    "modeling",
    "verifying",
    "repairing",
    "editing",
    "reviewing",
}
PAGE_NONE, PAGE_MISSING, PAGE_ACTIONS, PAGE_REDRAW = range(4)


def open_in_explorer(path: Path) -> None:
    if sys.platform == "win32":
        os.startfile(path)  # noqa: S606
    elif sys.platform == "darwin":
        subprocess.Popen(["open", str(path)])
    else:
        subprocess.Popen(["xdg-open", str(path)])


class ProjectScreen(QWidget):
    back_requested = Signal()
    _export_done = Signal(object, str)
    _print_done = Signal(object)

    def __init__(
        self,
        project: Project,
        workflow: Workflow,
        bridge: WorkflowBridge,
        settings: AppSettings | None = None,
        parent=None,
    ):
        super().__init__(parent)
        self.project = project
        self.workflow = workflow
        self.bridge = bridge
        self.settings = settings or AppSettings()
        self.workflow.independent_review = self.settings.independent_review
        self._cards: list[IssueCard] = []
        self._state = project.load_meta().state
        self._pending_version: int | None = None  # built while live preview was off

        root = QVBoxLayout(self)
        root.setContentsMargins(0, 0, 0, 0)
        root.setSpacing(0)
        root.addWidget(self._build_header())

        splitter = QSplitter()
        self.log = StepLog()
        log_box = QFrame()
        lb = QVBoxLayout(log_box)
        lb.setContentsMargins(8, 8, 4, 8)
        h = QLabel(S.LOG_TITLE)
        h.setObjectName("h2")
        lb.addWidget(h)
        lb.addWidget(self.log, 1)
        splitter.addWidget(log_box)
        self.viewer = ModelViewer()
        splitter.addWidget(self.viewer)
        splitter.addWidget(self._build_side())
        splitter.setStretchFactor(0, 2)
        splitter.setStretchFactor(1, 5)
        splitter.setStretchFactor(2, 4)
        splitter.setSizes([280, 680, 660])
        root.addWidget(splitter, 1)

        bridge.state_changed.connect(self._on_state)
        bridge.log.connect(self.log.add)
        bridge.log.connect(self._write_step_log)
        bridge.version_built.connect(self._on_version_built)
        bridge.result.connect(lambda _r: self._refresh_table())
        self._export_done.connect(self._on_export_done)
        self._print_done.connect(self._on_print_done)
        self.apply_appearance()
        self.refresh()

    # --- layout ----------------------------------------------------------

    def _build_header(self) -> QWidget:
        bar = QFrame()
        bar.setObjectName("header")
        row = QHBoxLayout(bar)
        row.setContentsMargins(12, 8, 12, 8)
        back = QPushButton(S.BACK_HOME)
        back.clicked.connect(self.back_requested)
        row.addWidget(back)
        back.setObjectName("ghost")
        self.title = QLabel(self.project.load_meta().name)
        self.title.setObjectName("h2")
        row.addWidget(self.title)
        row.addSpacing(16)
        self.pipeline = StepPipeline()
        row.addWidget(self.pipeline)
        self.state_label = QLabel("")
        self.state_label.setObjectName("stateLabel")
        row.addWidget(self.state_label, 1)
        self.live = QCheckBox(S.LIVE_PREVIEW)
        self.live.setChecked(self.settings.live_preview)
        self.live.toggled.connect(self._on_live_toggled)
        row.addWidget(self.live)
        self.compare_button = QPushButton(S.COMPARE_DRAWING)
        self.compare_button.clicked.connect(self._compare)
        row.addWidget(self.compare_button)
        self.review_button = QPushButton(S.RUN_REVIEW)
        self.review_button.clicked.connect(lambda: self._safe(self.workflow.start_review))
        row.addWidget(self.review_button)
        self.fix_findings_button = QPushButton(S.FIX_FINDINGS)
        self.fix_findings_button.setObjectName("primary")
        self.fix_findings_button.setToolTip(S.FIX_FINDINGS_TIP)
        self.fix_findings_button.clicked.connect(lambda: self._safe(self.workflow.start_fix_review))
        row.addWidget(self.fix_findings_button)
        self.cancel_button = QPushButton(S.CANCEL)
        self.cancel_button.clicked.connect(self.workflow.cancel)
        row.addWidget(self.cancel_button)
        self.history_button = QPushButton(S.HISTORY)
        self.history_button.clicked.connect(self.open_history)
        row.addWidget(self.history_button)
        folder = QPushButton(S.OPEN_FOLDER)
        folder.setObjectName("ghost")
        folder.clicked.connect(lambda: open_in_explorer(self.project.root))
        row.addWidget(folder)
        return bar

    def _build_side(self) -> QWidget:
        side = QWidget()
        col = QVBoxLayout(side)
        col.setContentsMargins(4, 8, 8, 8)
        self.state_message = QLabel("")
        self.state_message.setWordWrap(True)
        self.state_message.setObjectName("stateMessage")
        col.addWidget(self.state_message)

        self.pages = QStackedWidget()
        self.pages.addWidget(QWidget())
        self.pages.addWidget(self._build_missing_page())
        self.pages.addWidget(self._build_actions_page())
        self.pages.addWidget(self._build_redraw_page())
        col.addWidget(self.pages)

        self.table_box = QGroupBox(S.TABLE_TITLE)
        tb = QVBoxLayout(self.table_box)
        self.table = DimensionTable()
        self.table.changes_changed.connect(self._on_table_changes)
        tb.addWidget(self.table)
        legend = QLabel(S.LEGEND)
        legend.setObjectName("muted")
        legend.setWordWrap(True)
        tb.addWidget(legend)
        self.changes_bar = QWidget()
        cb = QHBoxLayout(self.changes_bar)
        cb.setContentsMargins(0, 0, 0, 0)
        self.changes_label = QLabel("")
        self.changes_label.setWordWrap(True)
        cb.addWidget(self.changes_label, 1)
        discard = QPushButton(S.DISCARD_CHANGES)
        discard.clicked.connect(lambda: self._refresh_table())
        apply = QPushButton(S.APPLY_CHANGES)
        apply.setObjectName("primary")
        apply.clicked.connect(self._apply_changes)
        cb.addWidget(discard)
        cb.addWidget(apply)
        self.changes_bar.hide()
        tb.addWidget(self.changes_bar)
        col.addWidget(self.table_box, 1)

        self.chat_box = DropGroupBox(S.CHAT_TITLE, IMAGE_SUFFIXES)
        chat_col = QVBoxLayout(self.chat_box)
        chat = QHBoxLayout()
        self.chat_input = QPlainTextEdit()
        self.chat_input.setPlaceholderText(S.CHAT_PLACEHOLDER)
        self.chat_input.setFixedHeight(64)
        self.chat_input.setAcceptDrops(False)  # dropped pictures go to the box, not as text
        chat.addWidget(self.chat_input, 1)
        send = QPushButton(S.CHAT_SEND)
        send.setObjectName("primary")
        send.clicked.connect(self._send_chat)
        chat.addWidget(send)
        chat_col.addLayout(chat)
        self.attachments = AttachmentStrip(lambda: self.project.internal_dir / "pasted")
        self.attach_view = QPushButton(S.CHAT_ATTACH_VIEW)
        self.attach_view.setToolTip(S.CHAT_ATTACH_VIEW_TIP)
        self.attach_view.clicked.connect(self._attach_3d_view)
        self.attachments.layout().insertWidget(1, self.attach_view)
        chat_col.addWidget(self.attachments)
        self.mistake = QCheckBox(S.CHAT_MISTAKE)
        self.mistake.setToolTip(S.CHAT_MISTAKE_TIP)
        self.mistake.toggled.connect(self._on_mistake_toggled)
        chat_col.addWidget(self.mistake)
        self.chat_box.files_dropped.connect(self.attachments.add)
        install_paste_shortcut(self.chat_input, self.attachments)
        col.addWidget(self.chat_box)

        auto = QCheckBox(S.AUTO_REVIEW)
        auto.setChecked(self.settings.independent_review)
        auto.toggled.connect(self._on_auto_review)
        col.addWidget(auto)

        self.export_box = QGroupBox(S.EXPORT_TITLE)
        eb = QHBoxLayout(self.export_box)
        self.export_format = QComboBox()
        for key, label in S.EXPORT_FORMATS.items():
            self.export_format.addItem(label, key)
        self.export_format.setCurrentIndex(
            max(0, self.export_format.findData(self.settings.export_format))
        )
        self.export_format.currentIndexChanged.connect(self._on_format)
        self.export_format.currentIndexChanged.connect(self._remember_export)
        eb.addWidget(self.export_format, 2)
        self.quality_label = QLabel(S.EXPORT_QUALITY)
        eb.addWidget(self.quality_label)
        self.quality = QComboBox()
        for key, label in S.EXPORT_QUALITIES.items():
            self.quality.addItem(label, key)
        self.quality.setCurrentIndex(max(0, self.quality.findData(self.settings.export_quality)))
        self.quality.currentIndexChanged.connect(self._remember_export)
        eb.addWidget(self.quality, 1)
        export = QPushButton(S.EXPORT_BUTTON)
        export.setObjectName("primary")
        export.clicked.connect(lambda: self._export(self.export_format.currentData()))
        eb.addWidget(export)
        self.print_button = QPushButton(S.PRINT_CHECK)
        self.print_button.clicked.connect(self._print_check)
        eb.addWidget(self.print_button)
        self._on_format()
        col.addWidget(self.export_box)
        return side

    def _build_missing_page(self) -> QWidget:
        page = QWidget()
        col = QVBoxLayout(page)
        col.setContentsMargins(0, 0, 0, 0)
        title = QLabel(S.MISSING_TITLE)
        title.setObjectName("h2")
        col.addWidget(title)
        intro = QLabel(S.MISSING_INTRO)
        intro.setWordWrap(True)
        col.addWidget(intro)
        self.cards_host = QWidget()
        self.cards_layout = QVBoxLayout(self.cards_host)
        self.cards_layout.setContentsMargins(0, 0, 0, 0)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setWidget(self.cards_host)
        scroll.setMinimumHeight(220)
        col.addWidget(scroll, 1)
        self.missing_error = QLabel("")
        self.missing_error.setObjectName("error")
        col.addWidget(self.missing_error)
        row = QHBoxLayout()
        row.addStretch(1)
        est = QPushButton(S.MISSING_ESTIMATE_RUN)
        est.clicked.connect(self._estimate_selected)
        cont = QPushButton(S.MISSING_CONTINUE)
        cont.setObjectName("primary")
        cont.clicked.connect(self._continue)
        row.addWidget(est)
        row.addWidget(cont)
        col.addLayout(row)
        return page

    def _build_redraw_page(self) -> QWidget:
        page = QWidget()
        col = QVBoxLayout(page)
        col.setContentsMargins(0, 0, 0, 0)
        text = QLabel(S.REDRAW_REVIEW_TEXT)
        text.setWordWrap(True)
        col.addWidget(text)
        row = QHBoxLayout()
        row.addStretch(1)
        button = QPushButton(S.REDRAW_REVIEW_BUTTON)
        button.setObjectName("primary")
        button.clicked.connect(self.open_redraw_dialog)
        row.addWidget(button)
        col.addLayout(row)
        return page

    def open_redraw_dialog(self) -> None:
        from drawcad.core.transcription import load_transcription
        from drawcad.ui.widgets.redraw_dialog import RedrawDialog

        if not self.project.transcription_file.exists():
            return
        dialog = RedrawDialog(
            self.project, load_transcription(self.project.transcription_file), self
        )
        if dialog.exec() == QDialog.DialogCode.Accepted:
            self._safe(lambda: self.workflow.accept_redraw(dialog.transcription))

    def _build_actions_page(self) -> QWidget:
        page = QWidget()
        row = QHBoxLayout(page)
        row.setContentsMargins(0, 0, 0, 0)
        self.retry_analysis = QPushButton(S.RETRY_ANALYSIS)
        self.retry_analysis.clicked.connect(lambda: self._safe(self.workflow.start_analysis))
        self.retry_model = QPushButton(S.RETRY_MODEL)
        self.retry_model.setObjectName("primary")
        self.retry_model.clicked.connect(lambda: self._safe(self.workflow.start_modeling))
        self.fix_button = QPushButton(S.FIX_WITH_AI)
        self.fix_button.setObjectName("primary")
        self.fix_button.clicked.connect(lambda: self._safe(self.workflow.start_repair))
        row.addStretch(1)
        row.addWidget(self.retry_analysis)
        row.addWidget(self.retry_model)
        row.addWidget(self.fix_button)
        return page

    # --- state -----------------------------------------------------------

    def _analysis(self) -> Analysis | None:
        try:
            return load_analysis(self.project.analysis_file)
        except (OSError, ValueError):
            return None

    def refresh(self) -> None:
        meta = self.project.load_meta()
        self._on_state(meta.state, "")
        version = current_version(self.project)
        if version and (version.path / "mesh.npz").exists():
            self._on_version_built(version.number, True)
        self._refresh_table()

    def _has_model(self) -> bool:
        version = current_version(self.project)
        return bool(self.project.model_file.exists() and version)

    def _on_state(self, state: str, message: str) -> None:
        self._state = state
        self.state_label.setText(S.STATE_TEXT.get(state, state))
        self.pipeline.set_state(state)
        self.history_button.setEnabled(state not in RUNNING)
        self.state_message.setText(message)
        running = state in RUNNING
        has_model = self._has_model()
        self.cancel_button.setVisible(running)
        self.compare_button.setEnabled(not running and has_model)
        self.review_button.setEnabled(not running and has_model and state == "done")
        self.fix_findings_button.setVisible(
            not running and has_model and self.workflow.review_findings() is not None
        )
        self.chat_box.setEnabled(not running and has_model and state in ("done", "failed"))
        if not running and self._pending_version is not None:
            number, self._pending_version = self._pending_version, None
            self._on_version_built(number, True)
        if state == "needs_input":
            self._show_issues()
            self.pages.setCurrentIndex(PAGE_MISSING)
        elif state == "redraw_review":
            self.pages.setCurrentIndex(PAGE_REDRAW)
        elif state in ("failed", "stopped"):
            analysis = self._analysis()
            ready = bool(analysis and analysis.is_ready_for_modeling())
            self.retry_model.setVisible(ready and not has_model)
            self.fix_button.setVisible(ready and has_model)
            self.pages.setCurrentIndex(PAGE_ACTIONS)
        else:
            self.pages.setCurrentIndex(PAGE_NONE)
        self.pages.setVisible(self.pages.currentIndex() != PAGE_NONE)
        self.export_box.setEnabled(state == "done")
        self._refresh_table()

    def _refresh_table(self) -> None:
        analysis = self._analysis()
        self.table_box.setVisible(analysis is not None)
        if analysis is None:
            return
        version = current_version(self.project)
        result = version.result() if version else None
        rows = (result or {}).get("verify", {}) or {}
        idle = self._state not in RUNNING and self._state != "needs_input"
        self.table.set_editable(set(self.workflow.editable_dimensions()) if idle else set())
        self.table.show_analysis(analysis, rows.get("rows"))

    def _on_version_built(self, number: int, ok: bool) -> None:
        if not self.live.isChecked() and self._state in RUNNING:
            self._pending_version = number  # shown when the run ends
            return
        try:
            version = get_version(self.project, number)
        except KeyError:
            return
        analysis = self._analysis()
        estimated: set[str] = set()
        failed: set[str] = set()
        if analysis:
            estimated = {
                d.belongs_to
                for d in analysis.dimensions
                if d.source == "estimated" and d.belongs_to
            }
            result = version.result() or {}
            for row in (result.get("verify") or {}).get("rows", []):
                if row["status"] == "fail":
                    dim = next((d for d in analysis.dimensions if d.id == row["dim"]), None)
                    if dim and dim.belongs_to:
                        failed.add(dim.belongs_to)
        self.viewer.show_version(version.path, estimated, failed)
        self._refresh_table()

    # --- missing data ----------------------------------------------------

    def _show_issues(self) -> None:
        while self.cards_layout.count():
            item = self.cards_layout.takeAt(0)
            if item.widget():
                item.widget().deleteLater()
        self._cards = []
        analysis = self._analysis()
        if analysis is None:
            return
        dims = {d.id: d for d in analysis.dimensions}
        for issue in analysis.blocking_issues():
            card = IssueCard(issue, dims.get(issue.dimension or ""))
            self._cards.append(card)
            self.cards_layout.addWidget(card)
        warnings = [i for i in analysis.issues if i.severity == "warning"]
        if warnings:
            label = QLabel(S.WARNINGS_TITLE + ":\n" + "\n".join(f"- {w.message}" for w in warnings))
            label.setWordWrap(True)
            label.setObjectName("muted")
            self.cards_layout.addWidget(label)
        self.cards_layout.addStretch(1)
        self.missing_error.setText("")

    def _estimate_selected(self) -> None:
        ids = [c.issue.id for c in self._cards if c.wants_estimate()]
        if not ids:
            self.missing_error.setText(S.MISSING_NEED_ANSWER)
            return
        self._safe(lambda: self.workflow.request_estimates(ids))

    def _continue(self) -> None:
        if any(c.wants_estimate() for c in self._cards):
            self.missing_error.setText(S.MISSING_NEED_ESTIMATES)
            return
        answers = {c.issue.id: c.resolution() for c in self._cards}
        if any(v is None for v in answers.values()):
            self.missing_error.setText(S.MISSING_NEED_ANSWER)
            return
        self._safe(lambda: self.workflow.resolve(answers))

    def _safe(self, action) -> None:
        try:
            action()
        except (WorkflowBusy, ValueError) as exc:
            self.log.add(str(exc), "error")

    # --- changes, comparison, review -------------------------------------

    def _on_live_toggled(self, on: bool) -> None:
        self.settings.live_preview = on
        self.settings.save()
        if on and self._pending_version is not None:
            number, self._pending_version = self._pending_version, None
            self._on_version_built(number, True)

    def _on_auto_review(self, on: bool) -> None:
        self.settings.independent_review = on
        self.settings.save()
        self.workflow.independent_review = on

    def _on_table_changes(self, changes: dict) -> None:
        self.changes_bar.setVisible(bool(changes))
        self.changes_label.setText(S.CHANGES_PENDING.format(n=len(changes)))

    def _apply_changes(self) -> None:
        changes = self.table.pending_changes()
        bad = [d for d, v in changes.items() if isinstance(v, str)]
        if bad:
            self.changes_label.setText(S.NOT_A_NUMBER.format(dim=", ".join(bad)))
            return
        try:
            self.workflow.apply_dimension_changes(changes)
        except (EditError, WorkflowBusy, ValueError) as exc:
            self.changes_label.setText(str(exc))
            return
        self.changes_bar.hide()

    def _send_chat(self) -> None:
        text = self.chat_input.toPlainText().strip()
        if not text:
            return
        try:
            self.workflow.start_edit(
                text, attachments=self.attachments.files(), mistake=self.mistake.isChecked()
            )
        except (WorkflowBusy, ValueError) as exc:
            self.log.add(str(exc), "error")
            return
        self.chat_input.clear()
        self.attachments.clear()
        self.mistake.setChecked(False)

    def _compare(self) -> None:
        dialog = CompareDialog(
            self.project, self.workflow.python, self.workflow.build_timeout_s, self
        )
        dialog.show()

    # --- export ----------------------------------------------------------

    def _export(self, fmt: str) -> None:
        version = current_version(self.project)
        if version is None:
            return
        quality = self.quality.currentData()
        if not self.workflow.export_allowed():
            self.log.add(S.EXPORT_NOT_VERIFIED, "error")
            return
        default = self.project.exports_dir / f"{self.project.root.name}-v{version.name}.{fmt}"
        path, _ = QFileDialog.getSaveFileName(self, S.SAVE_AS, str(default), f"*.{fmt}")
        if not path:
            return

        def run() -> None:
            result = self.workflow.export(fmt, quality, Path(path))
            self._export_done.emit(result, path)

        threading.Thread(target=run, daemon=True).start()

    def _on_format(self) -> None:
        mesh = self.export_format.currentData() != "step"
        self.quality.setVisible(mesh)
        self.quality_label.setVisible(mesh)

    def _on_export_done(self, result, path: str) -> None:
        if result.ok:
            self.log.add(S.EXPORT_DONE.format(path=path), "result")
            for check in (result.data.get("export_checks") or {}).values():
                if "triangles" in check:
                    detail = (
                        f"{check['triangles']} triangles, watertight, volume within "
                        f"{check['volume_deviation_pct']:.2f} % of the solid"
                    )
                else:
                    detail = "re-imported as one valid solid with the same volume"
                self.log.add(S.EXPORT_CHECKED.format(detail=detail), "result")
        else:
            self.log.add(S.EXPORT_FAILED.format(error=result.error), "error")

    # --- 3D print check and history -----------------------------------------

    def _print_check(self) -> None:
        self.print_button.setEnabled(False)
        self.log.add(S.PRINT_RUNNING, "app")
        printer = tuple(self.settings.printer_volume_mm)

        def run() -> None:
            try:
                result = self.workflow.check_printability(printer)
            except (ValueError, OSError) as exc:
                result = exc
            self._print_done.emit(result)

        threading.Thread(target=run, daemon=True).start()

    def _on_print_done(self, result) -> None:
        self.print_button.setEnabled(True)
        if isinstance(result, Exception):
            self.log.add(str(result), "error")
            return
        report = (result.data or {}).get("printability")
        if not report:
            self.log.add(S.EXPORT_FAILED.format(error=result.error), "error")
            return
        text = describe_printability(report)
        self.log.add(text, "result" if report["ok"] else "verify")
        box = QMessageBox(self)
        box.setWindowTitle(S.PRINT_TITLE)
        box.setIcon(QMessageBox.Icon.Information if report["ok"] else QMessageBox.Icon.Warning)
        box.setText(text)
        box.exec()

    def open_history(self) -> None:
        dialog = HistoryDialog(self.project, self)
        dialog.restore_requested.connect(lambda n: self._safe(lambda: self.workflow.restore(n)))
        dialog.exec()

    # --- settings that change how things look ---------------------------------

    def apply_appearance(self) -> None:
        from drawcad.ui import theme

        self.table.set_units(self.settings.units, self.settings.decimals)
        self.viewer.set_units(self.settings.units, self.settings.decimals)
        self.viewer.set_background(theme.VIEWER_BOTTOM, theme.VIEWER_TOP)
        self._refresh_table()

    def _remember_export(self) -> None:
        self.settings.export_format = self.export_format.currentData()
        self.settings.export_quality = self.quality.currentData()
        self.settings.save()

    def _write_step_log(self, text: str, kind: str) -> None:
        """Keep the step log on disk too, so it survives a restart and goes into a report."""
        from datetime import datetime

        try:
            self.project.logs_dir.mkdir(parents=True, exist_ok=True)
            stamp = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
            with (self.project.logs_dir / "steps.log").open("a", encoding="utf-8") as f:
                for line in text.strip().splitlines() or [""]:
                    f.write(f"{stamp} [{kind}] {line}\n")
        except OSError:
            pass

    # --- chat: pointing at a mistake -------------------------------------------

    def _on_mistake_toggled(self, on: bool) -> None:
        self.chat_input.setPlaceholderText(S.CHAT_MISTAKE_PLACEHOLDER if on else S.CHAT_PLACEHOLDER)
        self.chat_input.viewport().update()

    def _attach_3d_view(self) -> None:
        """A screenshot of the 3D view as the user sees it now (rotated, cut, measured)."""
        from datetime import datetime

        folder = self.project.internal_dir / "pasted"
        folder.mkdir(parents=True, exist_ok=True)
        path = folder / f"view-{datetime.now().strftime('%Y%m%d-%H%M%S')}.png"
        try:
            self.viewer.snapshot(path)
        except Exception as exc:  # no OpenGL context, nothing shown yet
            self.log.add(f"{S.CHAT_ATTACH_VIEW_FAILED} ({exc})", "error")
            return
        if path.exists():
            self.attachments.add([path])
