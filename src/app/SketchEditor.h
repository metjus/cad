#pragma once
#include "app/OcctViewWidget.h"
#include "document/Features.h"

#include <AIS_Shape.hxx>
#include <AIS_TextLabel.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pnt2d.hxx>

#include <QObject>
#include <QPointer>
#include <functional>
#include <map>
#include <vector>

class QLineEdit;

namespace hcad::app {

class SketchMode;

// Editing of finished sketch shapes in the viewport, active while no drawing
// tool is chosen (Select tool, or Esc after drawing):
//   - hover highlights a shape, click selects it, click on empty space clears
//   - drag a shape to move it; drag a grip (corner, centre, rim) to reshape
//   - Delete / Backspace removes the selected shape
//   - the selected shape shows its dimensions; click one to type a value or
//     an expression
// Moves snap to the sketch snap step (Ctrl = free). Values that are driven
// by an expression (e.g. "width / 2") are never overwritten by dragging; the
// user is told to change them in the Properties panel instead.
class SketchEditor : public QObject, public ViewHandle {
  Q_OBJECT
public:
  SketchEditor(OcctViewWidget* view, SketchMode* mode);
  ~SketchEditor() override;

  // The sketch being edited (looked up each time: undo replaces features).
  void setSketchSource(std::function<doc::SketchFeature*()> f) { sketch_ = std::move(f); }
  void setFormatter(std::function<QString(double)> f) { fmt_ = std::move(f); }

  // On while no drawing tool is active.
  void setEnabled(bool on);
  bool enabled() const { return enabled_; }
  // Rebuilds the highlight after the scene was rebuilt.
  void redisplay();
  void clear(); // drops selection and all graphics

  const std::string& selected() const { return selected_; }
  bool select(const std::string& entity); // empty clears
  bool deleteSelected();
  bool key(int key); // Delete/Backspace/Escape; true if handled

  // A grip is a point that can be dragged: rectangle corners 0..3, circle
  // centre 0 and rim 1, polygon corners 0..n-1. -1 means the whole shape.
  std::vector<gp_Pnt2d> grips(const std::string& entity) const;
  // Drag in sketch coordinates (already snapped). Returns an error text if
  // the shape cannot be dragged (expression-driven values).
  QString beginDrag(const std::string& entity, int grip, const gp_Pnt2d& start);
  void dragTo(const gp_Pnt2d& p);
  void endDrag();
  bool dragging() const { return dragging_; }

  // Dimensions shown for the selected shape.
  struct Dimension {
    std::string key;  // parameter, e.g. "R1.W"
    QString text;     // shown text
    gp_Pnt2d anchor;  // label centre, sketch coordinates
    gp_Pnt2d offsetDir; // pushes the label away from the shape on screen
  };
  std::vector<Dimension> dimensions() const;
  // Viewport pixel of a dimension label (device pixels).
  QPoint dimensionPixel(size_t i) const;
  // Sets a dimension from typed text ("25", "25 mm", "width * 2"). Returns
  // an error text and keeps the old value if the sketch would fail.
  QString editDimension(const std::string& key, const QString& text);

  // Hit testing in sketch coordinates; `tol` in mm.
  std::string entityAt(const gp_Pnt2d& p, double tol) const;
  int gripAt(const std::string& entity, const gp_Pnt2d& p, double tol) const;

  // ViewHandle
  bool handleHit(const QPoint& px) const override;
  void handlePress(const QPoint& px) override;
  void handleHover(bool over) override;
  void handleDrag(const QPoint& px, Qt::KeyboardModifiers mods) override;
  void handleRelease() override;

signals:
  void aboutToChange(const QString& what); // record undo
  void changed();                          // recompute and refresh
  void changeCancelled();                  // drop the recorded undo step
  void selectionChanged(const QString& entity);
  void statusText(const QString& text);

private:
  doc::SketchFeature* sketch() const { return sketch_ ? sketch_() : nullptr; }
  const doc::SketchEntity* entity(const std::string& name) const;
  std::vector<std::string> keysFor(const std::string& entity, int grip) const;
  bool toSketch(const QPoint& px, gp_Pnt2d& out) const;
  double pixelsToMm(double px) const;
  int labelAt(const QPoint& px) const;
  gp_Pnt labelPoint(const Dimension& d) const; // label centre, model space
  void openEditor(const Dimension& d, const QPoint& px);
  void setValue(const std::string& key, double v);
  void rebuildGraphics();
  void eraseGraphics();
  void showOutline(Handle(AIS_Shape)& slot, const std::string& entity, const Quantity_Color& c, double width);

  OcctViewWidget* view_;
  SketchMode* mode_;
  std::function<doc::SketchFeature*()> sketch_;
  std::function<QString(double)> fmt_;
  bool enabled_ = false;
  std::string selected_;
  mutable std::string hover_;

  // Drag state.
  bool pressed_ = false;
  bool dragging_ = false;
  bool recorded_ = false;
  std::string dragEntity_;
  int dragGrip_ = -1;
  gp_Pnt2d dragStart_;
  std::map<std::string, double> startValues_;
  gp_Pnt2d fixedCorner_;
  int pressLabel_ = -1;
  QPoint pressPx_;

  Handle(AIS_Shape) hoverShape_;
  Handle(AIS_Shape) selShape_;
  Handle(AIS_Shape) gripShape_;
  std::vector<Handle(AIS_TextLabel)> labels_;
  QPointer<QLineEdit> editor_;
};

} // namespace hcad::app
