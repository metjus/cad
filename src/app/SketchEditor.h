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

// Editing of a sketch in the viewport, active while no drawing tool is
// chosen (Select tool, or Esc after drawing):
//   - hover highlights, click selects (Shift / Ctrl adds), click on empty
//     space clears. What is picked, nearest first: a dimension or constraint
//     label, a point (line ends, corners, centres), a line / arc / side, the
//     inside of a closed shape.
//   - drag a shape, line or arc to move it; drag a point to move it. With
//     constraints the rest of the sketch follows (the solver keeps them).
//   - Delete / Backspace removes the selected shapes and constraints
//   - the selected shape shows its own dimensions (width, height, diameter,
//     radius); constraint dimensions are always shown. Click one to type a
//     value or an expression.
// Moves snap to the sketch snap step (Ctrl = free). Values that are driven
// by an expression (e.g. "width / 2") or fixed by a typed dimension are never
// overwritten by dragging.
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

  // The shape (entity) of the last picked item, or the constraint name.
  std::string selected() const;
  // Everything selected: entity names ("R1"), points ("L1.P2"), curves
  // ("L3", "R1.S2") and constraints ("K1", "D2").
  const std::vector<std::string>& selection() const { return selection_; }
  bool select(const std::string& ref); // empty clears
  bool toggle(const std::string& ref); // adds or removes
  bool deleteSelected();
  bool key(int key); // Delete/Backspace/Escape; true if handled

  // A grip is a point that can be dragged: rectangle corners 0..3, circle
  // centre 0 and rim 1, polygon corners 0..n-1, line ends 0..1, arc centre
  // 0, start 1, end 2. -1 means the whole shape.
  std::vector<gp_Pnt2d> grips(const std::string& entity) const;
  // Drag in sketch coordinates (already snapped). Returns an error text if
  // the shape cannot be dragged (expression-driven, fixed or fully
  // constrained values).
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
  // Labels of the sketch constraints (dimensions show their value, rules a
  // short symbol). Coincident constraints have no label.
  struct ConstraintLabel {
    std::string name; // constraint name; for dimensions also the parameter key
    QString text;
    gp_Pnt2d anchor;
    gp_Pnt2d offsetDir;
    bool dimension = false;
  };
  std::vector<ConstraintLabel> constraintLabels() const;
  QPoint constraintPixel(const std::string& name) const;
  // Sets a dimension from typed text ("25", "25 mm", "width * 2"). Returns
  // an error text and keeps the old value if the sketch would fail. A shape
  // dimension typed here becomes fixed (locked) for the solver.
  QString editDimension(const std::string& key, const QString& text);
  // Opens the value field of a dimension (constraint name or shape key).
  void openDimensionEditor(const std::string& key);

  // Hit testing in sketch coordinates; `tol` in mm.
  std::string entityAt(const gp_Pnt2d& p, double tol) const;
  int gripAt(const std::string& entity, const gp_Pnt2d& p, double tol) const;
  // Point reference near p ("L1.P2", "R1.P3", "C1.C", "O"), or empty.
  std::string pointAt(const gp_Pnt2d& p, double tol) const;
  // Curve reference near p ("L1", "A2", "C1", "R1.S2"), or empty.
  std::string curveAt(const gp_Pnt2d& p, double tol) const;
  // What a click at p picks (point, curve, inside of a shape), or empty.
  std::string itemAt(const gp_Pnt2d& p, double tol) const;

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
  // Grip of an entity that a point reference stands for (-1 if none).
  int gripOfPoint(const std::string& pointRef) const;
  bool toSketch(const QPoint& px, gp_Pnt2d& out) const;
  double pixelsToMm(double px) const;
  // Label under the pixel: ("dim", index) / ("con", name) or empty.
  bool labelAt(const QPoint& px, int& dimIndex, std::string& constraint) const;
  gp_Pnt labelPoint(const gp_Pnt2d& anchor, const gp_Pnt2d& offsetDir, const QString& text) const;
  void openEditor(const std::string& key, const QPoint& px);
  void setValue(const std::string& key, double v);
  bool validRef(const std::string& ref) const;
  void rebuildGraphics();
  void eraseGraphics();
  // Outline of an entity, curve or point; empty shape if unknown.
  TopoDS_Shape outlineOf(const std::string& ref) const;
  Handle(AIS_Shape) showShape(const TopoDS_Shape& s, const Quantity_Color& c, double width, bool points = false,
                              Aspect_TypeOfLine line = Aspect_TOL_SOLID);
  Handle(AIS_TextLabel) showLabel(const gp_Pnt& at, const QString& text, const Quantity_Color& c, double height);

  OcctViewWidget* view_;
  SketchMode* mode_;
  std::function<doc::SketchFeature*()> sketch_;
  std::function<QString(double)> fmt_;
  bool enabled_ = false;
  std::vector<std::string> selection_;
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
  int pressDim_ = -1;
  std::string pressConstraint_;
  QPoint pressPx_;
  Qt::KeyboardModifiers pressMods_;

  std::vector<Handle(AIS_InteractiveObject)> graphics_;
  QPointer<QLineEdit> editor_;
};

} // namespace hcad::app
