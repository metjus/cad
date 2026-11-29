#pragma once
#include "app/OcctViewWidget.h"

#include <AIS_Shape.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pnt2d.hxx>

#include <QObject>
#include <vector>

namespace hcad::app {

// Drawing tools for sketch mode: rectangle (two corners), circle (centre and
// a point on the rim) and polygon (corners, closed on the first corner or
// with Enter). Points snap to a 1 mm grid on the sketch plane; hold Ctrl for
// free placement. Finished shapes are reported as signals in sketch (u, v)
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

  double snapStep = 1.0; // mm

  // Same as clicking at the given sketch coordinates (for tests).
  void clickAt(double u, double v);

  void toolClick(const QPoint& px, Qt::KeyboardModifiers mods) override;
  void toolHover(const QPoint& px, Qt::KeyboardModifiers mods) override;
  bool toolKey(int key) override;

signals:
  void rectangleDrawn(double x, double y, double w, double h);
  void circleDrawn(double cx, double cy, double diameter);
  void polygonDrawn(const std::vector<gp_Pnt2d>& corners);
  void cursorMoved(double u, double v);
  void finishRequested();
  void statusText(const QString& text);

private:
  bool toSketch(const QPoint& px, Qt::KeyboardModifiers mods, gp_Pnt2d& out) const;
  void addPoint(const gp_Pnt2d& p, bool nearFirst);
  void updatePreview();
  void clearPreview();
  QString hint() const;

  OcctViewWidget* view_;
  gp_Ax3 frame_;
  bool active_ = false;
  Tool tool_ = Tool::None;
  std::vector<gp_Pnt2d> points_;
  gp_Pnt2d cursor_;
  bool hasCursor_ = false;
  Handle(AIS_Shape) preview_;
};

} // namespace hcad::app
