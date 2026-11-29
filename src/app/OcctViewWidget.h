#pragma once
#include "app/Preferences.h"

#include <AIS_InteractiveContext.hxx>
#include <AIS_Trihedron.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <AIS_ViewCube.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <V3d_View.hxx>
#include <Graphic3d_Camera.hxx>
#include <functional>
#include <V3d_Viewer.hxx>

#include <QPoint>
#include <set>
#include <QWidget>

namespace hcad::app {

enum class SelectionMode { Object, Vertex, Edge, Face };

// A draggable 3D handle (e.g. the arrow of a fillet or extrude). While one
// is set, a left press on it starts a drag instead of a pick.
class ViewHandle {
public:
  virtual ~ViewHandle() = default;
  virtual bool handleHit(const QPoint& px) const = 0;
  virtual void handlePress(const QPoint& px) = 0;
  virtual void handleHover(bool over) = 0;
  virtual void handleDrag(const QPoint& px, Qt::KeyboardModifiers mods) = 0;
  virtual void handleRelease() = 0;
};

// Interactive tool that takes over left clicks in the viewport (sketching).
// Navigation (middle/right mouse, wheel) keeps working while it is active.
class ViewTool {
public:
  virtual ~ViewTool() = default;
  virtual void toolClick(const QPoint& px, Qt::KeyboardModifiers mods) = 0;
  virtual void toolHover(const QPoint& px, Qt::KeyboardModifiers mods) = 0;
  // Return true if the key was handled.
  virtual bool toolKey(int key) = 0;
};
const char* toString(SelectionMode m);

// Native OCCT viewport hosted in a Qt widget. Presentation only: it knows
// nothing about features or parameters.
class OcctViewWidget : public QWidget {
  Q_OBJECT
public:
  explicit OcctViewWidget(QWidget* parent = nullptr);

  const Handle(AIS_InteractiveContext)& context() const { return context_; }
  const Handle(V3d_View)& view() const { return view_; }
  bool isReady() const { return !view_.IsNull(); }

  QPaintEngine* paintEngine() const override { return nullptr; }

  void setSelectionMode(SelectionMode m);
  SelectionMode selectionMode() const { return mode_; }
  void activateSelectionMode(const Handle(AIS_InteractiveObject)& obj);
  // Helper objects are displayed but never selectable (control cages...).
  void markHelper(const Handle(AIS_InteractiveObject)& obj) { helpers_.insert(obj.get()); }
  void clearHelpers() { helpers_.clear(); }

  // CAD-style navigation (owner decision 2026-11-29): MMB pan,
  // Shift+MMB orbit, Ctrl+MMB / wheel zoom, RMB drag pan.
  static QString navigationHint();

  void setGridVisible(bool on);
  bool gridVisible() const { return grid_; }
  void setAxesVisible(bool on);
  bool axesVisible() const { return axes_; }
  void setViewCubeVisible(bool on);
  bool viewCubeVisible() const { return cubeOn_; }
  void setPerspective(bool on);
  bool perspective() const;

  void fitAll();
  // Orbit as if the mouse was dragged by (dx, dy) physical pixels.
  void orbitBy(int dx, int dy);
  void setStandardView(V3d_TypeOfOrientation o, bool animate = false);
  void redraw();
  // Redraws are held back between begin/endBatch (no half-built frames).
  void beginBatch() { ++batch_; }
  void endBatch();

  // Smooth camera move to `target` (about a third of a second).
  void animateTo(const Handle(Graphic3d_Camera)& target);
  bool isAnimating() const;
  // Jumps to the end of a running camera animation.
  void finishAnimation();
  Handle(Graphic3d_Camera) cameraCopy() const;
  static void setAnimationMs(int ms) { animationMs_ = ms; }

  void setHandle(ViewHandle* h) { handle_ = h; handleOver_ = false; }
  ViewHandle* handle() const { return handle_; }

  // Picks at a position in physical pixels (as V3d_View::Convert returns).
  bool pickAtPixel(int x, int y, bool extend);
  // Projects a 3D point to physical pixel coordinates.
  QPoint project(double x, double y, double z) const;
  bool dump(const QString& path);

  void setTool(ViewTool* t) { tool_ = t; }
  ViewTool* tool() const { return tool_; }
  // Point under a pixel position on a plane; false if the view ray is
  // parallel to it.
  bool planePoint(const QPoint& px, const gp_Pln& plane, gp_Pnt& out) const;
  // View ray through a pixel (physical pixels).
  bool pixelRay(const QPoint& px, gp_Pnt& origin, gp_Dir& dir) const;
  // Moves the construction grid onto a sketch plane (default: XY).
  // Looks against `normal` (the eye sits on the normal side) with `up` up.
  void lookAlong(const gp_Dir& normal, const gp_Dir& up, bool animate = false);
  // `step` is the spacing of the grid lines in mm.
  void setGridPlane(const gp_Ax3& plane, double step = 10.0);
  double gridStep() const { return gridStep_; }
  // Physical pixels per logical pixel.
  double pixelRatio() const { return devicePixelRatioF(); }

signals:
  void viewReady();
  void viewOrientationChanged();
  void selectionChanged();
  void cursorModel(double x, double y, double z);
  void doubleClicked(const QPoint& px); // left button, device pixels

protected:
  void showEvent(QShowEvent*) override;
  void paintEvent(QPaintEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void keyPressEvent(QKeyEvent*) override;

private:
  void initViewer();
  QPoint toPixels(const QPointF& logical) const;
  void syncSize();
  QSize lastSize_;

  Handle(V3d_Viewer) viewer_;
  Handle(V3d_View) view_;
  Handle(AIS_InteractiveContext) context_;
  bool handleViewCubeClick();
  void beginOrbit();
  void orbit(int dx, int dy);
  gp_Pnt pivot_;
  Handle(AIS_Trihedron) axesObj_;
  SelectionMode mode_ = SelectionMode::Object;
  Handle(AIS_ViewCube) cube_;
  bool grid_ = true, axes_ = true, cubeOn_ = true;
  double gridStep_ = 10.0;
  std::set<const AIS_InteractiveObject*> helpers_;

  enum class Drag { None, Orbit, Pan, Zoom, Handle } drag_ = Drag::None;
  int batch_ = 0;
  bool pendingRedraw_ = false;
  class QTimer* animTimer_ = nullptr;
  Handle(Graphic3d_Camera) animFrom_, animTo_;
  qint64 animStart_ = 0;
  static inline int animationMs_ = 350;
  void animationStep();
  // Applies a camera change made by `change` either at once or animated.
  void moveCamera(bool animate, const std::function<void()>& change);
  ViewHandle* handle_ = nullptr;
  bool handleOver_ = false;
  QPoint pressPos_, lastPos_;
  bool moved_ = false;
  ViewTool* tool_ = nullptr;
};

} // namespace hcad::app
