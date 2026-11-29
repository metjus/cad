#pragma once
#include "app/OcctViewWidget.h"

#include <AIS_Shape.hxx>
#include <AIS_TextLabel.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

#include <QObject>

namespace hcad::app {

// An arrow in the viewport that edits one length by dragging (extrude
// distance, fillet radius, chamfer size). The arrow starts at `base`, points
// along `dir` and its tip sits at base + dir * value, so the tip follows the
// mouse along the arrow's line. The value is shown next to the tip. It is
// drawn above the model and never selectable.
class DragHandle : public QObject, public ViewHandle {
  Q_OBJECT
public:
  explicit DragHandle(OcctViewWidget* view);
  ~DragHandle() override;

  void setGeometry(const gp_Pnt& base, const gp_Dir& dir);
  void setValue(double v);
  double value() const { return value_; }
  const gp_Pnt& base() const { return base_; }
  const gp_Dir& direction() const { return dir_; }
  void setRange(double min, double max) { min_ = min; max_ = max; }
  // Shows / removes the arrow; redisplay() puts it back after the scene was
  // rebuilt.
  void show();
  void hide();
  void redisplay();
  bool visible() const { return visible_; }
  bool dragging() const { return dragging_; }

  // Tip position on screen (physical pixels), for tests.
  QPoint tipPixel() const;
  // Value the arrow would take for a mouse at `px` (no grab offset).
  double valueAtPixel(const QPoint& px, bool* ok = nullptr) const;

  bool handleHit(const QPoint& px) const override;
  void handlePress(const QPoint& px) override;
  void handleHover(bool over) override;
  void handleDrag(const QPoint& px, Qt::KeyboardModifiers mods) override;
  void handleRelease() override;

signals:
  void dragged(double value);
  void released(double value);

private:
  void rebuild();
  void erase();

  OcctViewWidget* view_;
  gp_Pnt base_;
  gp_Dir dir_{0, 0, 1};
  double value_ = 0, min_ = -1e9, max_ = 1e9;
  double grab_ = 0;
  bool visible_ = false, hover_ = false, dragging_ = false;
  Handle(AIS_Shape) arrow_;
  Handle(AIS_TextLabel) label_;
};

} // namespace hcad::app
