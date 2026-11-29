#pragma once
#include "app/OcctViewWidget.h"

#include <AIS_Shape.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pnt2d.hxx>

#include <QObject>
#include <functional>
#include <vector>

namespace hcad::app {

// Drawing tools for sketch mode: rectangle (two corners), circle (centre and
// a point on the rim) and polygon (corners, closed on the first corner or
// with Enter). Points snap to the grid (snap step, default 1 mm); hold Ctrl
// for free placement. A cross marks the snapped point under the mouse.
// Preview and cross are drawn on top of the model so a sketch on a face is
// never hidden. Finished shapes are reported as signals in sketch (u, v)
// coordinates; the owner turns them into document entities.
class SketchMode : public QObject, public ViewTool {
  Q_OBJECT
public:
  enum class Tool { None, Rectangle, Circle, Polygon };

  explicit SketchMode(OcctViewWidget* view);

  void begin(const gp_Ax3& frame);
  void end();
  bool active() const { return active_; }
  const gp_Ax3& frame() const { return frame_; }

  void setTool(Tool t);
  Tool tool() const { return tool_; }
  // Drops the shape being drawn; returns false if nothing was in progress.
  bool cancelCurrent();
  // Closes the polygon being drawn (needs three corners).
  bool closePolygon();
  // Shows the in-progress preview again (after the scene was rebuilt).
  void redisplay();

  // Grid snap step in mm (0 = off). The construction grid follows it.
  void setSnapStep(double mm);
  double snapStep() const { return snapStep_; }
  // Last snapped cursor position in sketch coordinates.
  bool cursor(gp_Pnt2d& out) const { out = cursor_; return hasCursor_; }

  // Same as clicking at the given sketch coordinates (for tests).
  void clickAt(double u, double v);

  // Keys offered to the shape editor first while no drawing tool is active.
  void setSelectKeys(std::function<bool(int)> f) { selectKeys_ = std::move(f); }

  void toolClick(const QPoint& px, Qt::KeyboardModifiers mods) override;
  void toolHover(const QPoint& px, Qt::KeyboardModifiers mods) override;
  bool toolKey(int key) override;

signals:
  void rectangleDrawn(double x, double y, double w, double h);
  void circleDrawn(double cx, double cy, double diameter);
  void polygonDrawn(const std::vector<gp_Pnt2d>& corners);
  void cursorMoved(double u, double v);
  void finishRequested();
  void toolChanged(SketchMode::Tool t);
  void emptyClick(); // click on nothing while no drawing tool is active
  void statusText(const QString& text);

private:
  bool toSketch(const QPoint& px, Qt::KeyboardModifiers mods, gp_Pnt2d& out) const;
  void addPoint(const gp_Pnt2d& p, bool nearFirst);
  void updatePreview();
  void clearPreview();
  void updateCross();
  void clearCross();
  QString hint() const;

  OcctViewWidget* view_;
  gp_Ax3 frame_;
  bool active_ = false;
  Tool tool_ = Tool::None;
  std::vector<gp_Pnt2d> points_;
  gp_Pnt2d cursor_;
  bool hasCursor_ = false;
  Handle(AIS_Shape) preview_;
  Handle(AIS_InteractiveObject) cross_;
  double snapStep_ = 1.0;
  std::function<bool(int)> selectKeys_;
};

} // namespace hcad::app
