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
// a point on the rim), polygon (corners, closed on the first corner or with
// Enter), line (a chain of lines, click by click) and arc (start, end, a
// point on the arc). Clicks near an existing sketch point snap to it. Points snap to the grid (snap step, default 1 mm); hold Ctrl
// for free placement. A cross marks the snapped point under the mouse.
// Preview and cross are drawn on top of the model so a sketch on a face is
// never hidden. Finished shapes are reported as signals in sketch (u, v)
// coordinates; the owner turns them into document entities.
class SketchMode : public QObject, public ViewTool {
  Q_OBJECT
public:
  enum class Tool { None, Rectangle, Circle, Polygon, Line, Arc };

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
  // Snap to existing sketch points: given a point and a tolerance (mm),
  // returns true with the snapped point and its reference ("L1.P2").
  using PointSnap = std::function<bool(const gp_Pnt2d&, double, gp_Pnt2d&, std::string&)>;
  void setPointSnap(PointSnap f) { pointSnap_ = std::move(f); }
  // Same as clickAt, with the snap reference given (for tests).
  void clickAtRef(double u, double v, const std::string& ref);

  void toolClick(const QPoint& px, Qt::KeyboardModifiers mods) override;
  void toolHover(const QPoint& px, Qt::KeyboardModifiers mods) override;
  bool toolKey(int key) override;

signals:
  void rectangleDrawn(double x, double y, double w, double h);
  void circleDrawn(double cx, double cy, double diameter);
  void polygonDrawn(const std::vector<gp_Pnt2d>& corners);
  // A line from a to b. `startRef` / `endRef`: existing sketch points the
  // ends were snapped to (empty if none). `continues`: starts where the
  // previous line of this chain ended. `closes`: ends at the chain's start.
  void lineDrawn(const gp_Pnt2d& a, const gp_Pnt2d& b, const QString& startRef, const QString& endRef, bool continues, bool closes);
  // Arc counter-clockwise from angle a1 to a2 (degrees) about the centre.
  // `startRef` / `endRef` belong to the arc's start (a1) and end (a2).
  void arcDrawn(const gp_Pnt2d& centre, double radius, double a1, double a2, const QString& startRef, const QString& endRef);
  void cursorMoved(double u, double v);
  void finishRequested();
  void toolChanged(SketchMode::Tool t);
  void emptyClick(); // click on nothing while no drawing tool is active
  void statusText(const QString& text);

private:
  bool toSketch(const QPoint& px, Qt::KeyboardModifiers mods, gp_Pnt2d& out, std::string* ref = nullptr) const;
  void addPoint(const gp_Pnt2d& p, bool nearFirst, const std::string& ref = {});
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
  PointSnap pointSnap_;
  std::vector<std::string> refs_; // snap reference of each point in points_
  int chainLines_ = 0;            // lines drawn in the current line chain
  std::string cursorRef_;
};

} // namespace hcad::app
