#include "app/OcctViewWidget.h"

#include <algorithm>
#include <QDateTime>
#include <QTimer>
#include <AIS_AnimationCamera.hxx>
#include <AIS_Shape.hxx>
#include <AIS_Trihedron.hxx>
#include <Bnd_Box.hxx>
#include <Geom_Axis2Placement.hxx>
#include <Standard_Version.hxx>
#include <gp_Ax1.hxx>
#include <gp_Trsf.hxx>
#include <Graphic3d_TransformPers.hxx>
#include <Prs3d_DatumAspect.hxx>
#include <Prs3d_ShadingAspect.hxx>
#include <Prs3d_TextAspect.hxx>
#include <Aspect_DisplayConnection.hxx>
#include <Graphic3d_RenderingParams.hxx>
#include <OpenGl_GraphicDriver.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <Prs3d_PointAspect.hxx>
#include <Image_AlienPixMap.hxx>
#include <Quantity_Color.hxx>

#ifdef _WIN32
#include <WNT_Window.hxx>
#else
#include <Xw_Window.hxx>
#endif

#include <QKeyEvent>
#include <QMouseEvent>
#include <cmath>
#include <cstdio>
#include <Graphic3d_Camera.hxx>
#include <QWheelEvent>

namespace hcad::app {

const char* toString(SelectionMode m) {
  switch (m) {
  case SelectionMode::Object: return "Object";
  case SelectionMode::Vertex: return "Vertex";
  case SelectionMode::Edge: return "Edge";
  case SelectionMode::Face: return "Face";
  }
  return "?";
}

OcctViewWidget::OcctViewWidget(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_PaintOnScreen);
  setAttribute(Qt::WA_NoSystemBackground);
  setAttribute(Qt::WA_NativeWindow);
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setMinimumSize(320, 240);
}

static Quantity_Color rgb(int r, int g, int b) {
  return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB);
}

// Corner overlays (view cube, axis indicator) keep a square-on, orthographic
// look even when the main view uses perspective. OCCT 7.8+ supports this
// directly; older versions (Linux CI uses 7.6) fall back to plain corner
// persistence.
static Handle(Graphic3d_TransformPers) cornerPers(Aspect_TypeOfTriedronPosition corner, int offset) {
#if OCC_VERSION_HEX >= 0x070800
  const Graphic3d_TransModeFlags mode = Graphic3d_TMF_TriedronPers | Graphic3d_TMF_OrthoPers;
#else
  const Graphic3d_TransModeFlags mode = Graphic3d_TMF_TriedronPers;
#endif
  return new Graphic3d_TransformPers(mode, corner, Graphic3d_Vec2i(offset, offset));
}

void OcctViewWidget::initViewer() {
  Handle(Aspect_DisplayConnection) display = new Aspect_DisplayConnection();
  Handle(OpenGl_GraphicDriver) driver = new OpenGl_GraphicDriver(display, false);
  viewer_ = new V3d_Viewer(driver);
  viewer_->SetDefaultLights();
  viewer_->SetLightOn();
  viewer_->SetDefaultViewProj(V3d_XposYnegZpos);

  view_ = viewer_->CreateView();
#ifdef _WIN32
  Handle(WNT_Window) wnd = new WNT_Window(reinterpret_cast<Aspect_Handle>(winId()));
#else
  Handle(Xw_Window) wnd = new Xw_Window(display, static_cast<Aspect_Drawable>(winId()));
#endif
  view_->SetWindow(wnd);
  if (!wnd->IsMapped()) wnd->Map();

  // Neutral charcoal background with a very subtle vertical gradient.
  view_->SetBgGradientColors(rgb(52, 54, 58), rgb(30, 31, 34), Aspect_GradientFillMethod_Vertical);
  bool msaaSet = false;
  const int msaa = qEnvironmentVariableIntValue("HCAD_MSAA", &msaaSet);
  view_->ChangeRenderingParams().NbMsaaSamples = msaaSet ? msaa : 4;
  view_->ChangeRenderingParams().IsAntialiasingEnabled = true;

  // Construction grid on the XY plane: 10 mm cells, 400 x 400 mm.
  viewer_->SetRectangularGridValues(0, 0, 10, 10, 0);
  viewer_->SetRectangularGridGraphicValues(200, 200, 0);
  setGridVisible(grid_);

  context_ = new AIS_InteractiveContext(viewer_);
  context_->SetPixelTolerance(4);
  // Clear selection/hover colours (amber = selected, light blue = hover).
  context_->HighlightStyle(Prs3d_TypeOfHighlight_Selected)->SetColor(rgb(255, 170, 40));
  context_->HighlightStyle(Prs3d_TypeOfHighlight_LocalSelected)->SetColor(rgb(255, 170, 40));
  context_->HighlightStyle(Prs3d_TypeOfHighlight_Dynamic)->SetColor(rgb(110, 180, 255));
  context_->HighlightStyle(Prs3d_TypeOfHighlight_LocalDynamic)->SetColor(rgb(110, 180, 255));
  context_->HighlightStyle(Prs3d_TypeOfHighlight_LocalSelected)->SetDisplayMode(AIS_Shaded);
  context_->DefaultDrawer()->SetFaceBoundaryDraw(true);
  context_->DefaultDrawer()->SetFaceBoundaryAspect(new Prs3d_LineAspect(rgb(20, 20, 22), Aspect_TOL_SOLID, 1.0));
  context_->SetDisplayMode(AIS_Shaded, false);

  // Orientation cube (top right). Clicking a face, edge or corner snaps the
  // camera to that standard view.
  cube_ = new AIS_ViewCube();
  cube_->SetSize(52);
  cube_->SetBoxColor(rgb(70, 74, 80));
  cube_->SetTransparency(0.15);
  cube_->SetFontHeight(11);
  cube_->SetTextColor(Quantity_NOC_WHITE);
  cube_->SetAxesLabels("X", "Y", "Z");
  cube_->SetDrawAxes(false);
  cube_->SetTransformPersistence(cornerPers(Aspect_TOTP_RIGHT_UPPER, 85));
  cube_->SetViewAnimation(Handle(AIS_AnimationCamera)());
  if (cubeOn_) setViewCubeVisible(true);

  // X/Y/Z axis indicator (lower left). An interactive object rather than the
  // V3d triedron so it can use the same orthographic corner persistence.
  axesObj_ = new AIS_Trihedron(new Geom_Axis2Placement(gp::XOY()));
  axesObj_->SetDatumDisplayMode(Prs3d_DM_Shaded);
  axesObj_->SetSize(48);
  axesObj_->SetDatumPartColor(Prs3d_DatumParts_XAxis, rgb(230, 70, 60));
  axesObj_->SetDatumPartColor(Prs3d_DatumParts_YAxis, rgb(90, 200, 90));
  axesObj_->SetDatumPartColor(Prs3d_DatumParts_ZAxis, rgb(70, 130, 240));
  axesObj_->SetDatumPartColor(Prs3d_DatumParts_XArrow, rgb(230, 70, 60));
  axesObj_->SetDatumPartColor(Prs3d_DatumParts_YArrow, rgb(90, 200, 90));
  axesObj_->SetDatumPartColor(Prs3d_DatumParts_ZArrow, rgb(70, 130, 240));
  axesObj_->SetDatumPartColor(Prs3d_DatumParts_Origin, rgb(220, 222, 226));
  axesObj_->SetTextColor(rgb(220, 222, 226));
  axesObj_->SetTransformPersistence(cornerPers(Aspect_TOTP_LEFT_LOWER, 60));
  axesObj_->SetInfiniteState(true); // never affects Fit All
  if (axes_) setAxesVisible(true);

  view_->MustBeResized();
  emit viewReady();
}

void OcctViewWidget::showEvent(QShowEvent*) {
  if (view_.IsNull()) initViewer();
}

void OcctViewWidget::syncSize() {
  if (view_.IsNull()) return;
  // Compare against the size OCCT believes the native window has; the
  // native window may be resized by Qt after our resize event fired.
  const QSize physical = size() * devicePixelRatioF();
  int w = 0, h = 0;
  view_->Window()->Size(w, h);
  const double aspect = physical.height() > 0 ? double(physical.width()) / physical.height() : 1.0;
  if (physical != QSize(w, h) || physical != lastSize_ || std::abs(view_->Camera()->Aspect() - aspect) > 1e-6) {
    lastSize_ = physical;
    view_->MustBeResized();
  }
}

void OcctViewWidget::paintEvent(QPaintEvent*) {
  syncSize();
  if (!view_.IsNull()) view_->Redraw();
}

void OcctViewWidget::resizeEvent(QResizeEvent*) {
  syncSize();
}

void OcctViewWidget::redraw() {
  if (batch_ > 0) {
    pendingRedraw_ = true;
    return;
  }
  syncSize();
  if (!view_.IsNull()) view_->Redraw();
}

void OcctViewWidget::endBatch() {
  if (batch_ > 0) --batch_;
  if (batch_ == 0 && pendingRedraw_) {
    pendingRedraw_ = false;
    redraw();
  }
}

Handle(Graphic3d_Camera) OcctViewWidget::cameraCopy() const {
  Handle(Graphic3d_Camera) c = new Graphic3d_Camera();
  if (!view_.IsNull()) c->Copy(view_->Camera());
  return c;
}

bool OcctViewWidget::isAnimating() const { return animTimer_ && animTimer_->isActive(); }

void OcctViewWidget::finishAnimation() {
  if (!isAnimating()) return;
  animTimer_->stop();
  view_->Camera()->Copy(animTo_);
  view_->Invalidate();
  redraw();
  emit viewOrientationChanged();
}

void OcctViewWidget::animateTo(const Handle(Graphic3d_Camera)& target) {
  if (view_.IsNull()) return;
  finishAnimation();
  if (animationMs_ <= 0 || !isVisible()) {
    view_->Camera()->Copy(target);
    view_->Invalidate();
    redraw();
    emit viewOrientationChanged();
    return;
  }
  animFrom_ = cameraCopy();
  animTo_ = new Graphic3d_Camera();
  animTo_->Copy(target);
  if (!animTimer_) {
    animTimer_ = new QTimer(this);
    animTimer_->setInterval(15);
    connect(animTimer_, &QTimer::timeout, this, &OcctViewWidget::animationStep);
  }
  animStart_ = QDateTime::currentMSecsSinceEpoch();
  animTimer_->start();
}

void OcctViewWidget::animationStep() {
  const double t = std::clamp(double(QDateTime::currentMSecsSinceEpoch() - animStart_) / animationMs_, 0.0, 1.0);
  if (t >= 1.0) {
    finishAnimation();
    return;
  }
  const double e = t * t * (3 - 2 * t); // ease in and out
  Handle(Graphic3d_Camera) cam = view_->Camera();
  Graphic3d_CameraLerp lerp(animFrom_, animTo_);
  lerp.Interpolate(e, cam);
  view_->Invalidate();
  redraw();
}

void OcctViewWidget::moveCamera(bool animate, const std::function<void()>& change) {
  finishAnimation();
  Handle(Graphic3d_Camera) start = cameraCopy();
  change();
  if (!animate) {
    redraw();
    emit viewOrientationChanged();
    return;
  }
  Handle(Graphic3d_Camera) target = cameraCopy();
  view_->Camera()->Copy(start);
  animateTo(target);
}

QPoint OcctViewWidget::toPixels(const QPointF& p) const {
  const double r = devicePixelRatioF();
  return QPoint(static_cast<int>(p.x() * r), static_cast<int>(p.y() * r));
}

void OcctViewWidget::setSelectionMode(SelectionMode m) {
  mode_ = m;
  if (context_.IsNull()) return;
  context_->ClearSelected(false);
  AIS_ListOfInteractive objs;
  context_->DisplayedObjects(objs);
  for (AIS_ListOfInteractive::Iterator it(objs); it.More(); it.Next()) activateSelectionMode(it.Value());
  redraw();
  emit selectionChanged();
}

void OcctViewWidget::activateSelectionMode(const Handle(AIS_InteractiveObject)& obj) {
  if (context_.IsNull() || obj.IsNull()) return;
  context_->Deactivate(obj);
  if (obj == cube_) { context_->Activate(obj, 0); return; }
  if (obj == axesObj_) return; // overlay, never selectable
  if (!obj->IsKind(STANDARD_TYPE(AIS_Shape))) {
    if (mode_ == SelectionMode::Object) context_->Activate(obj, 0);
    return;
  }
  if (helpers_.count(obj.get())) return; // helper geometry, e.g. control cage
  switch (mode_) {
  case SelectionMode::Object: context_->Activate(obj, 0); break;
  case SelectionMode::Vertex: context_->Activate(obj, AIS_Shape::SelectionMode(TopAbs_VERTEX)); break;
  case SelectionMode::Edge: context_->Activate(obj, AIS_Shape::SelectionMode(TopAbs_EDGE)); break;
  case SelectionMode::Face: context_->Activate(obj, AIS_Shape::SelectionMode(TopAbs_FACE)); break;
  }
}

bool OcctViewWidget::handleViewCubeClick() {
  if (cube_.IsNull() || !context_->HasDetected()) return false;
  Handle(AIS_ViewCubeOwner) owner = Handle(AIS_ViewCubeOwner)::DownCast(context_->DetectedOwner());
  if (owner.IsNull()) return false;
  setStandardView(owner->MainOrientation(), true);
  return true;
}

QString OcctViewWidget::navigationHint() {
  return "MMB pan · Shift+MMB orbit · wheel zoom · RMB drag pan";
}

void OcctViewWidget::setGridVisible(bool on) {
  grid_ = on;
  if (viewer_.IsNull()) return;
  if (on) viewer_->ActivateGrid(Aspect_GT_Rectangular, Aspect_GDM_Lines);
  else viewer_->DeactivateGrid();
  redraw();
}

void OcctViewWidget::setAxesVisible(bool on) {
  axes_ = on;
  if (context_.IsNull() || axesObj_.IsNull()) return;
  if (on) {
    if (!context_->IsDisplayed(axesObj_)) context_->Display(axesObj_, 0, -1, false);
    context_->Deactivate(axesObj_);
  } else if (context_->IsDisplayed(axesObj_)) {
    context_->Remove(axesObj_, false);
  }
  redraw();
}

void OcctViewWidget::setViewCubeVisible(bool on) {
  cubeOn_ = on;
  if (context_.IsNull() || cube_.IsNull()) return;
  if (on) {
    if (!context_->IsDisplayed(cube_)) context_->Display(cube_, 0, 0, false);
    activateSelectionMode(cube_);
  } else if (context_->IsDisplayed(cube_)) {
    context_->Remove(cube_, false);
  }
  redraw();
}

void OcctViewWidget::setPerspective(bool on) {
  if (view_.IsNull()) return;
  view_->Camera()->SetProjectionType(on ? Graphic3d_Camera::Projection_Perspective : Graphic3d_Camera::Projection_Orthographic);
  view_->ZFitAll();
  redraw();
}

bool OcctViewWidget::perspective() const {
  return !view_.IsNull() && view_->Camera()->ProjectionType() == Graphic3d_Camera::Projection_Perspective;
}

void OcctViewWidget::fitAll() {
  if (view_.IsNull()) return;
  finishAnimation();
  syncSize();
  view_->FitAll(0.15, false);
  view_->ZFitAll();
  view_->Redraw();
}

void OcctViewWidget::lookAlong(const gp_Dir& n, const gp_Dir& up, bool animate) {
  if (view_.IsNull()) return;
  moveCamera(animate, [&] {
    view_->SetProj(n.X(), n.Y(), n.Z());
    view_->SetUp(up.X(), up.Y(), up.Z());
    syncSize();
    view_->FitAll(0.15, false);
    view_->ZFitAll();
  });
}

void OcctViewWidget::setStandardView(V3d_TypeOfOrientation o, bool animate) {
  if (view_.IsNull()) return;
  moveCamera(animate, [&] {
    view_->SetProj(o);
    // SetProj keeps the previous screen rotation, so a top view reached from
    // an orbited view could come out twisted. Pin the up direction: Y is up
    // when looking along Z (top/bottom), Z is up for every other view.
    double dx, dy, dz;
    view_->Proj(dx, dy, dz);
    if (std::abs(dz) > 0.999) view_->SetUp(0, dz > 0 ? 1 : -1, 0);
    else view_->SetUp(0, 0, 1);
    syncSize();
    view_->FitAll(0.15, false);
    view_->ZFitAll();
  });
}

bool OcctViewWidget::pickAtPixel(int x, int y, bool extend) {
  if (context_.IsNull()) return false;
  syncSize();
  context_->MoveTo(x, y, view_, false);
  if (handleViewCubeClick()) return false;
  if (extend) context_->SelectDetected(AIS_SelectionScheme_XOR);
  else context_->SelectDetected(AIS_SelectionScheme_Replace);
  view_->Redraw();
  emit selectionChanged();
  return context_->NbSelected() > 0;
}

void OcctViewWidget::beginOrbit() {
  // Orbit around the centre of the model, not around the screen centre or a
  // depth guessed from the projection: behaves the same in perspective and
  // orthographic views.
  Bnd_Box box = view_->View()->MinMaxValues();
  if (box.IsVoid() || box.IsOpen()) {
    pivot_ = view_->Camera()->Center();
  } else {
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    pivot_ = gp_Pnt((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2);
  }
}

void OcctViewWidget::orbit(int dx, int dy) {
  if (dx == 0 && dy == 0) return;
  // Turntable orbit: horizontal drag turns around the world Z axis (Z stays
  // up), vertical drag tilts around the camera's horizontal axis.
  constexpr double kRadPerPixel = 0.008;
  Handle(Graphic3d_Camera) cam = view_->Camera();
  const gp_Dir right = cam->Direction().Crossed(cam->Up());
  gp_Trsf yaw, pitch;
  yaw.SetRotation(gp_Ax1(pivot_, gp::DZ()), -dx * kRadPerPixel);
  pitch.SetRotation(gp_Ax1(pivot_, right), -dy * kRadPerPixel);
  const gp_Trsf t = yaw * pitch;
  const gp_Dir up = cam->Up().Transformed(t);
  cam->SetEyeAndCenter(cam->Eye().Transformed(t), cam->Center().Transformed(t));
  cam->SetUp(up);
  cam->OrthogonalizeUp();
  view_->ZFitAll();
  view_->Redraw();
}

void OcctViewWidget::orbitBy(int dx, int dy) {
  if (view_.IsNull()) return;
  finishAnimation();
  beginOrbit();
  orbit(dx, dy);
}

QPoint OcctViewWidget::project(double x, double y, double z) const {
  int px = 0, py = 0;
  if (!view_.IsNull()) view_->Convert(x, y, z, px, py);
  return {px, py};
}

bool OcctViewWidget::dump(const QString& path) {
  if (view_.IsNull()) return false;
  view_->Redraw();
  return view_->Dump(path.toUtf8().constData());
}

bool OcctViewWidget::planePoint(const QPoint& px, const gp_Pln& plane, gp_Pnt& out) const {
  if (view_.IsNull()) return false;
  double x, y, z, dx, dy, dz;
  view_->ConvertWithProj(px.x(), px.y(), x, y, z, dx, dy, dz);
  const gp_Pnt o(x, y, z);
  const gp_Vec d(dx, dy, dz);
  const gp_Vec n(plane.Axis().Direction());
  const double denom = n.Dot(d);
  if (std::abs(denom) < 1e-9) return false;
  const double t = n.Dot(gp_Vec(o, plane.Location())) / denom;
  out = o.Translated(d * t);
  return true;
}

bool OcctViewWidget::pixelRay(const QPoint& px, gp_Pnt& origin, gp_Dir& dir) const {
  if (view_.IsNull()) return false;
  double x, y, z, dx, dy, dz;
  view_->ConvertWithProj(px.x(), px.y(), x, y, z, dx, dy, dz);
  const gp_Vec d(dx, dy, dz);
  if (d.Magnitude() < 1e-12) return false;
  origin.SetCoord(x, y, z);
  dir = gp_Dir(d);
  return true;
}

void OcctViewWidget::setGridPlane(const gp_Ax3& plane, double step) {
  gridStep_ = step;
  if (viewer_.IsNull()) return;
  viewer_->SetPrivilegedPlane(plane);
  viewer_->SetRectangularGridValues(0, 0, step, step, 0);
  // About 200 lines each way, at least 200 mm, at most 1000 mm.
  const double half = std::clamp(step * 100, 200.0, 1000.0);
  viewer_->SetRectangularGridGraphicValues(half, half, 0);
  if (grid_) viewer_->ActivateGrid(Aspect_GT_Rectangular, Aspect_GDM_Lines);
  redraw();
}

void OcctViewWidget::keyPressEvent(QKeyEvent* e) {
  if (tool_ && tool_->toolKey(e->key())) { e->accept(); return; }
  QWidget::keyPressEvent(e);
}

void OcctViewWidget::mousePressEvent(QMouseEvent* e) {
  if (view_.IsNull()) return;
  setFocus(Qt::MouseFocusReason);
  const QPoint p = toPixels(e->position());
  pressPos_ = lastPos_ = p;
  moved_ = false;
  finishAnimation();
  const Qt::KeyboardModifiers mods = e->modifiers();
  if (e->button() == Qt::LeftButton && !(mods & Qt::AltModifier) && handle_ && handle_->handleHit(p)) {
    drag_ = Drag::Handle;
    handle_->handlePress(p);
    return;
  }
  const bool alt = mods & Qt::AltModifier;
  const bool shift = mods & Qt::ShiftModifier;
  const bool ctrl = mods & Qt::ControlModifier;
  if (e->button() == Qt::MiddleButton || (alt && e->button() == Qt::LeftButton)) {
    // CAD-style: MMB pan, Shift+MMB orbit, Ctrl+MMB zoom.
    drag_ = shift ? Drag::Orbit : ctrl ? Drag::Zoom : Drag::Pan;
    if (drag_ == Drag::Orbit) beginOrbit();
  } else if (e->button() == Qt::RightButton) {
    drag_ = Drag::Pan;
  }
}

void OcctViewWidget::mouseMoveEvent(QMouseEvent* e) {
  if (view_.IsNull()) return;
  const QPoint p = toPixels(e->position());
  if ((p - pressPos_).manhattanLength() > 3) moved_ = true;
  switch (drag_) {
  case Drag::Orbit: orbit(p.x() - lastPos_.x(), p.y() - lastPos_.y()); break;
  case Drag::Pan: view_->Pan(p.x() - lastPos_.x(), lastPos_.y() - p.y()); break;
  case Drag::Zoom: view_->Zoom(lastPos_.x(), lastPos_.y(), p.x(), p.y()); break;
  case Drag::Handle: handle_->handleDrag(p, e->modifiers()); break;
  case Drag::None:
    if (handle_) {
      const bool over = handle_->handleHit(p);
      if (over != handleOver_) {
        handleOver_ = over;
        handle_->handleHover(over);
        setCursor(over ? Qt::SizeAllCursor : Qt::ArrowCursor);
      }
      if (over) break;
    }
    if (tool_) {
      tool_->toolHover(p, e->modifiers());
      break;
    }
    context_->MoveTo(p.x(), p.y(), view_, true);
    {
      double x, y, z;
      view_->Convert(p.x(), p.y(), x, y, z);
      emit cursorModel(x, y, z);
    }
    break;
  }
  lastPos_ = p;
}

void OcctViewWidget::mouseReleaseEvent(QMouseEvent* e) {
  if (view_.IsNull()) return;
  const bool wasDrag = drag_ != Drag::None;
  if (drag_ == Drag::Handle && handle_) {
    drag_ = Drag::None;
    handle_->handleRelease();
    return;
  }
  drag_ = Drag::None;
  if (e->button() == Qt::LeftButton && !wasDrag && !moved_) {
    const QPoint p = toPixels(e->position());
    if (tool_) tool_->toolClick(p, e->modifiers());
    else pickAtPixel(p.x(), p.y(), e->modifiers() & Qt::ShiftModifier);
  }
}

void OcctViewWidget::mouseDoubleClickEvent(QMouseEvent* e) {
  // Qt sends press, release, double-click, release: the first click already
  // picked. Treat the double-click as a press too so drags keep working.
  mousePressEvent(e);
  if (e->button() == Qt::LeftButton && !(e->modifiers() & Qt::AltModifier) && drag_ == Drag::None)
    emit doubleClicked(toPixels(e->position()));
}

void OcctViewWidget::wheelEvent(QWheelEvent* e) {
  if (view_.IsNull()) return;
  const QPoint p = toPixels(e->position());
  const int delta = e->angleDelta().y() / 8;
  view_->StartZoomAtPoint(p.x(), p.y());
  view_->ZoomAtPoint(0, 0, delta, delta);
}

} // namespace hcad::app
