"""3D viewer: rotate, zoom, pan, standard views, section plane and
point-to-point measuring with snapping to exact B-rep points.

Mouse: left drag rotates, middle drag (or Shift + left) pans, wheel zooms.
"""

from __future__ import annotations

from pathlib import Path

import numpy as np
import vtkmodules.qt

vtkmodules.qt.PyQtImpl = "PySide6"

import vtkmodules.vtkInteractionStyle  # noqa: E402,F401
import vtkmodules.vtkRenderingOpenGL2  # noqa: E402,F401  (registers the OpenGL backend)
from PySide6.QtCore import Qt, Signal  # noqa: E402
from PySide6.QtWidgets import (  # noqa: E402
    QButtonGroup,
    QHBoxLayout,
    QLabel,
    QSizePolicy,
    QSlider,
    QToolButton,
    QVBoxLayout,
    QWidget,
)
from vtkmodules.qt.QVTKRenderWindowInteractor import QVTKRenderWindowInteractor  # noqa: E402
from vtkmodules.vtkCommonDataModel import vtkPlane  # noqa: E402
from vtkmodules.vtkFiltersSources import vtkLineSource, vtkSphereSource  # noqa: E402
from vtkmodules.vtkInteractionStyle import vtkInteractorStyleTrackballCamera  # noqa: E402
from vtkmodules.vtkInteractionWidgets import vtkOrientationMarkerWidget  # noqa: E402
from vtkmodules.vtkRenderingAnnotation import vtkAxesActor  # noqa: E402
from vtkmodules.vtkRenderingCore import (  # noqa: E402
    vtkActor,
    vtkCellPicker,
    vtkLightKit,
    vtkPolyDataMapper,
    vtkRenderer,
)

from drawcad.ui import strings_en as S  # noqa: E402
from drawcad.viewer.mesh import LoadedModel, load_version  # noqa: E402

SNAP_FRACTION = 0.03  # snap radius as a fraction of the model diagonal
VIEWS = {
    "front": ((0, -1, 0), (0, 0, 1)),
    "top": ((0, 0, 1), (0, 1, 0)),
    "right": ((1, 0, 0), (0, 0, 1)),
    "iso": ((1, -1, 1), (0, 0, 1)),
}


class ModelViewer(QWidget):
    measured = Signal(str)  # text of the last measurement

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self._model: LoadedModel | None = None
        self._actor: vtkActor | None = None
        self._edge_actor: vtkActor | None = None
        self._clip_plane: vtkPlane | None = None
        self._clip_axis: int | None = None
        self._measure_points: list[np.ndarray] = []
        self._measure_actors: list[vtkActor] = []

        self.vtk = QVTKRenderWindowInteractor(self)
        self.renderer = vtkRenderer()
        self.renderer.SetBackground(0.043, 0.071, 0.125)  # bottom: the app background
        self.renderer.SetBackground2(0.13, 0.19, 0.29)  # top
        self.renderer.GradientBackgroundOn()
        self.vtk.GetRenderWindow().AddRenderer(self.renderer)
        light_kit = vtkLightKit()
        light_kit.AddLightsToRenderer(self.renderer)
        self.interactor = self.vtk.GetRenderWindow().GetInteractor()
        self.interactor.SetInteractorStyle(vtkInteractorStyleTrackballCamera())
        self.picker = vtkCellPicker()
        self.picker.SetTolerance(0.0005)
        self.interactor.AddObserver("LeftButtonPressEvent", self._on_left_press, 1.0)

        axes = vtkAxesActor()
        self._axes_widget = vtkOrientationMarkerWidget()
        self._axes_widget.SetOrientationMarker(axes)
        self._axes_widget.SetInteractor(self.interactor)
        self._axes_widget.SetViewport(0.0, 0.0, 0.14, 0.2)

        self.empty_label = QLabel(S.VIEWER_EMPTY, self)
        self.empty_label.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.empty_label.setObjectName("viewerEmpty")

        layout = QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)
        toolbar = self._build_toolbar()
        toolbar.setSizePolicy(QSizePolicy.Policy.Preferred, QSizePolicy.Policy.Fixed)
        layout.addWidget(toolbar)
        layout.addWidget(self.vtk, 1)
        layout.addWidget(self.empty_label, 1)
        self.vtk.hide()

    # --- toolbar ---------------------------------------------------------

    def _tool(self, text: str, tip: str, checkable: bool = False) -> QToolButton:
        b = QToolButton()
        b.setText(text)
        b.setToolTip(tip)
        b.setCheckable(checkable)
        return b

    def _build_toolbar(self) -> QWidget:
        bar = QWidget()
        bar.setObjectName("viewerToolbar")
        row = QHBoxLayout(bar)
        row.setContentsMargins(8, 4, 8, 4)
        fit = self._tool(S.VIEW_FIT, S.VIEW_FIT_TIP)
        fit.clicked.connect(self.fit)
        row.addWidget(fit)
        for name, label in (
            ("front", S.VIEW_FRONT),
            ("top", S.VIEW_TOP),
            ("right", S.VIEW_RIGHT),
            ("iso", S.VIEW_ISO),
        ):
            b = self._tool(label, label)
            b.clicked.connect(lambda _=False, n=name: self.set_view(n))
            row.addWidget(b)
        row.addSpacing(16)

        row.addWidget(QLabel(S.SECTION))
        self.section_group = QButtonGroup(self)
        self.section_group.setExclusive(False)
        for axis, label in enumerate(("X", "Y", "Z")):
            b = self._tool(label, S.SECTION_TIP.format(axis=label), checkable=True)
            self.section_group.addButton(b, axis)
            row.addWidget(b)
        self.section_group.idToggled.connect(self._on_section_toggled)
        self.section_slider = QSlider(Qt.Orientation.Horizontal)
        self.section_slider.setRange(0, 1000)
        self.section_slider.setValue(500)
        self.section_slider.setFixedWidth(140)
        self.section_slider.setEnabled(False)
        self.section_slider.valueChanged.connect(self._update_section)
        row.addWidget(self.section_slider)
        row.addSpacing(16)

        self.measure_button = self._tool(S.MEASURE, S.MEASURE_TIP, checkable=True)
        self.measure_button.toggled.connect(self._on_measure_toggled)
        row.addWidget(self.measure_button)
        self.measure_label = QLabel("")
        self.measure_label.setObjectName("measureLabel")
        self.measure_label.setTextInteractionFlags(Qt.TextInteractionFlag.TextSelectableByMouse)
        row.addWidget(self.measure_label, 1)
        return bar

    # --- model -----------------------------------------------------------

    def show_version(
        self,
        version_dir: Path,
        estimated_features: set[str] | None = None,
        failed_features: set[str] | None = None,
        keep_camera: bool = True,
    ) -> bool:
        if not (version_dir / "mesh.npz").exists():
            return False
        first = self._model is None
        self._model = load_version(version_dir, estimated_features, failed_features)
        if self._actor is not None:
            self.renderer.RemoveActor(self._actor)
            self.renderer.RemoveActor(self._edge_actor)
        mapper = vtkPolyDataMapper()
        mapper.SetInputData(self._model.polydata)
        mapper.SetScalarModeToUseCellData()
        self._actor = vtkActor()
        self._actor.SetMapper(mapper)
        prop = self._actor.GetProperty()
        prop.SetAmbient(0.25)
        prop.SetDiffuse(0.75)
        prop.SetSpecular(0.15)
        self.renderer.AddActor(self._actor)
        edge_mapper = vtkPolyDataMapper()
        edge_mapper.SetInputData(self._model.edges)
        edge_mapper.SetResolveCoincidentTopologyToPolygonOffset()
        self._edge_actor = vtkActor()
        self._edge_actor.SetMapper(edge_mapper)
        self._edge_actor.GetProperty().SetColor(0.15, 0.17, 0.2)
        self._edge_actor.GetProperty().SetLineWidth(1.2)
        self._edge_actor.GetProperty().LightingOff()
        self.renderer.AddActor(self._edge_actor)
        if self._clip_axis is not None:
            self._apply_clip()
        self.empty_label.hide()
        self.vtk.show()
        self._axes_widget.SetEnabled(1)
        self._axes_widget.InteractiveOff()
        self._clear_measure()
        if first or not keep_camera:
            self.set_view("iso")
        else:
            self.render()
        return True

    def clear(self) -> None:
        if self._actor is not None:
            self.renderer.RemoveActor(self._actor)
            self.renderer.RemoveActor(self._edge_actor)
        self._actor = None
        self._model = None
        self._clear_measure()
        self.vtk.hide()
        self.empty_label.show()

    def render(self) -> None:
        # a VTK window that was never shown has no OpenGL context yet; rendering it then
        # crashes on Windows. It renders itself when it is first painted.
        if self.vtk.isVisible():
            self.vtk.GetRenderWindow().Render()

    def set_background(self, bottom: tuple, top: tuple) -> None:
        self.renderer.SetBackground(*bottom)
        self.renderer.SetBackground2(*top)
        self.render()

    def set_units(self, units: str, decimals: int) -> None:
        """How measured distances are shown: "mm" or "in"."""
        self._units = units if units in ("mm", "in") else "mm"
        self._decimals = max(0, min(6, int(decimals)))

    def snapshot(self, path: Path) -> None:
        """Save the 3D view as PNG (also used for screenshots in tests)."""
        from vtkmodules.vtkIOImage import vtkPNGWriter
        from vtkmodules.vtkRenderingCore import vtkWindowToImageFilter

        self.render()
        grab = vtkWindowToImageFilter()
        grab.SetInput(self.vtk.GetRenderWindow())
        grab.ReadFrontBufferOff()
        grab.Update()
        writer = vtkPNGWriter()
        writer.SetFileName(str(path))
        writer.SetInputConnection(grab.GetOutputPort())
        writer.Write()

    def fit(self) -> None:
        self.renderer.ResetCamera()
        self.render()

    def set_view(self, name: str) -> None:
        direction, up = VIEWS[name]
        camera = self.renderer.GetActiveCamera()
        camera.SetFocalPoint(0, 0, 0)
        camera.SetPosition(*direction)
        camera.SetViewUp(*up)
        if name != "iso":
            camera.ParallelProjectionOn()
        self.renderer.ResetCamera()
        self.render()

    # --- section ---------------------------------------------------------

    def _on_section_toggled(self, axis: int, checked: bool) -> None:
        if checked:
            for b in self.section_group.buttons():
                if self.section_group.id(b) != axis:
                    b.blockSignals(True)
                    b.setChecked(False)
                    b.blockSignals(False)
            self._clip_axis = axis
        elif self._clip_axis == axis:
            self._clip_axis = None
        self.section_slider.setEnabled(self._clip_axis is not None)
        self._apply_clip()

    def _update_section(self, _value: int) -> None:
        self._apply_clip()

    def _apply_clip(self) -> None:
        if self._actor is None:
            return
        mapper = self._actor.GetMapper()
        mapper.RemoveAllClippingPlanes()
        self._edge_actor.GetMapper().RemoveAllClippingPlanes()
        if self._clip_axis is not None and self._model is not None:
            lo = self._model.bounds[2 * self._clip_axis]
            hi = self._model.bounds[2 * self._clip_axis + 1]
            pos = lo + (hi - lo) * self.section_slider.value() / 1000
            origin = [0.0, 0.0, 0.0]
            origin[self._clip_axis] = pos
            normal = [0.0, 0.0, 0.0]
            normal[self._clip_axis] = -1.0
            plane = vtkPlane()
            plane.SetOrigin(*origin)
            plane.SetNormal(*normal)
            mapper.AddClippingPlane(plane)
            self._edge_actor.GetMapper().AddClippingPlane(plane)
        self.render()

    # --- measuring -------------------------------------------------------

    def _on_measure_toggled(self, on: bool) -> None:
        self._clear_measure()
        self.measure_label.setText(S.MEASURE_HINT if on else "")

    def _snap(self, point: np.ndarray) -> tuple[np.ndarray, str]:
        model = self._model
        if model is None or len(model.snap_points) == 0:
            return point, "surface"
        b = model.bounds
        diagonal = float(np.linalg.norm([b[1] - b[0], b[3] - b[2], b[5] - b[4]]))
        d = np.linalg.norm(model.snap_points - point, axis=1)
        i = int(np.argmin(d))
        if d[i] <= SNAP_FRACTION * diagonal:
            return model.snap_points[i], model.snap_kinds[i]
        return point, "surface"

    def _on_left_press(self, obj, event) -> None:
        if not self.measure_button.isChecked() or self._model is None:
            obj.GetInteractorStyle().OnLeftButtonDown()
            return
        x, y = self.interactor.GetEventPosition()
        if not self.picker.Pick(x, y, 0, self.renderer):
            return
        point, kind = self._snap(np.array(self.picker.GetPickPosition()))
        self.add_measure_point(point, kind)

    def add_measure_point(self, point: np.ndarray, kind: str = "surface") -> None:
        if len(self._measure_points) == 2:
            self._clear_measure()
        self._measure_points.append(np.asarray(point, dtype=float))
        self._add_marker(point)
        if len(self._measure_points) == 2:
            a, b = self._measure_points
            delta = b - a
            self._add_line(a, b)
            units = getattr(self, "_units", "mm")
            factor = 1 / 25.4 if units == "in" else 1.0
            n = getattr(self, "_decimals", 3)
            d, dx, dy, dz = (float(v) * factor for v in (np.linalg.norm(delta), *np.abs(delta)))
            text = S.MEASURE_RESULT.format(d=d, dx=dx, dy=dy, dz=dz)
            if units != "mm" or n != 3:
                text = f"Distance {d:.{n}f} {units}   dX {dx:.{n}f}   dY {dy:.{n}f}   dZ {dz:.{n}f}"
            self.measure_label.setText(text)
            self.measured.emit(text)
        else:
            self.measure_label.setText(S.MEASURE_SECOND.format(kind=kind))
        self.render()

    def _add_marker(self, point) -> None:
        b = self._model.bounds if self._model else (0, 1, 0, 1, 0, 1)
        size = 0.008 * float(np.linalg.norm([b[1] - b[0], b[3] - b[2], b[5] - b[4]]))
        sphere = vtkSphereSource()
        sphere.SetCenter(*point)
        sphere.SetRadius(max(size, 0.05))
        self._add_overlay(sphere, (0.1, 0.35, 0.8))

    def _add_line(self, a, b) -> None:
        line = vtkLineSource()
        line.SetPoint1(*a)
        line.SetPoint2(*b)
        actor = self._add_overlay(line, (0.1, 0.35, 0.8))
        actor.GetProperty().SetLineWidth(2.5)

    def _add_overlay(self, source, colour) -> vtkActor:
        mapper = vtkPolyDataMapper()
        mapper.SetInputConnection(source.GetOutputPort())
        actor = vtkActor()
        actor.SetMapper(mapper)
        actor.GetProperty().SetColor(*colour)
        self.renderer.AddActor(actor)
        self._measure_actors.append(actor)
        return actor

    def _clear_measure(self) -> None:
        for a in self._measure_actors:
            self.renderer.RemoveActor(a)
        self._measure_actors.clear()
        self._measure_points.clear()
        if self.measure_button.isChecked():
            self.measure_label.setText(S.MEASURE_HINT)
        self.render()
