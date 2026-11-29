#include "app/SketchMode.h"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRep_Builder.hxx>
#include <ElSLib.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Circ.hxx>

#include <cmath>

namespace hcad::app {

namespace {
Quantity_Color amber() { return Quantity_Color(1.0, 0.71, 0.24, Quantity_TOC_sRGB); }
} // namespace

SketchMode::SketchMode(OcctViewWidget* view) : QObject(view), view_(view) {}

void SketchMode::begin(const gp_Ax3& frame) {
  frame_ = frame;
  active_ = true;
  points_.clear();
  view_->setTool(this);
  view_->setGridPlane(frame);
  setTool(Tool::Rectangle);
}

void SketchMode::end() {
  clearPreview();
  active_ = false;
  tool_ = Tool::None;
  points_.clear();
  view_->setTool(nullptr);
  view_->setGridPlane(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()));
}

void SketchMode::setTool(Tool t) {
  tool_ = t;
  points_.clear();
  updatePreview();
  emit statusText(hint());
}

QString SketchMode::hint() const {
  switch (tool_) {
  case Tool::Rectangle: return points_.empty() ? "Rectangle: click the first corner" : "Rectangle: click the opposite corner (Esc cancels)";
  case Tool::Circle: return points_.empty() ? "Circle: click the centre" : "Circle: click a point on the circle (Esc cancels)";
  case Tool::Polygon:
    return points_.size() < 3 ? "Polygon: click the corners" : "Polygon: click the first corner or press Enter to close it";
  case Tool::None: break;
  }
  return "Sketch: choose Rectangle (R), Circle (C) or Polygon (L). Ctrl+Enter finishes the sketch.";
}

bool SketchMode::toSketch(const QPoint& px, Qt::KeyboardModifiers mods, gp_Pnt2d& out) const {
  gp_Pnt p;
  if (!view_->planePoint(px, gp_Pln(frame_), p)) return false;
  double u, v;
  ElSLib::Parameters(gp_Pln(frame_), p, u, v);
  if (!(mods & Qt::ControlModifier) && snapStep > 0) {
    u = std::round(u / snapStep) * snapStep;
    v = std::round(v / snapStep) * snapStep;
  }
  out.SetCoord(u, v);
  return true;
}

void SketchMode::toolHover(const QPoint& px, Qt::KeyboardModifiers mods) {
  gp_Pnt2d p;
  if (!active_ || !toSketch(px, mods, p)) return;
  cursor_ = p;
  hasCursor_ = true;
  emit cursorMoved(p.X(), p.Y());
  if (!points_.empty()) updatePreview();
}

void SketchMode::toolClick(const QPoint& px, Qt::KeyboardModifiers mods) {
  gp_Pnt2d p;
  if (!active_ || tool_ == Tool::None || !toSketch(px, mods, p)) return;
  bool nearFirst = false;
  if (tool_ == Tool::Polygon && points_.size() >= 3) {
    const gp_Pln pln(frame_);
    const gp_Pnt a = ElSLib::Value(points_.front().X(), points_.front().Y(), pln);
    const QPoint first = view_->project(a.X(), a.Y(), a.Z());
    nearFirst = (first - px).manhattanLength() <= static_cast<int>(10 * view_->pixelRatio());
  }
  addPoint(p, nearFirst);
}

void SketchMode::clickAt(double u, double v) { addPoint(gp_Pnt2d(u, v), false); }

void SketchMode::addPoint(const gp_Pnt2d& p, bool nearFirst) {
  cursor_ = p;
  hasCursor_ = true;
  switch (tool_) {
  case Tool::Rectangle:
    if (points_.empty()) { points_.push_back(p); break; }
    if (std::abs(p.X() - points_[0].X()) < 1e-9 || std::abs(p.Y() - points_[0].Y()) < 1e-9) {
      emit statusText("Rectangle: the corners must differ in both directions");
      return;
    }
    emit rectangleDrawn(std::min(p.X(), points_[0].X()), std::min(p.Y(), points_[0].Y()), std::abs(p.X() - points_[0].X()),
                        std::abs(p.Y() - points_[0].Y()));
    points_.clear();
    break;
  case Tool::Circle:
    if (points_.empty()) { points_.push_back(p); break; }
    if (p.Distance(points_[0]) < 1e-9) return;
    emit circleDrawn(points_[0].X(), points_[0].Y(), 2 * p.Distance(points_[0]));
    points_.clear();
    break;
  case Tool::Polygon:
    if (nearFirst || (points_.size() >= 3 && p.Distance(points_.front()) < 1e-9)) {
      closePolygon();
      return;
    }
    if (!points_.empty() && p.Distance(points_.back()) < 1e-9) return;
    points_.push_back(p);
    break;
  case Tool::None:
    return;
  }
  updatePreview();
  emit statusText(hint());
}

bool SketchMode::closePolygon() {
  if (tool_ != Tool::Polygon || points_.size() < 3) return false;
  const auto pts = points_;
  points_.clear();
  updatePreview();
  emit polygonDrawn(pts);
  emit statusText(hint());
  return true;
}

bool SketchMode::cancelCurrent() {
  if (points_.empty()) return false;
  points_.clear();
  updatePreview();
  emit statusText(hint());
  return true;
}

bool SketchMode::toolKey(int key) {
  if (!active_) return false;
  if (key == Qt::Key_Escape) {
    if (!cancelCurrent()) emit finishRequested();
    return true;
  }
  if (key == Qt::Key_Return || key == Qt::Key_Enter) {
    if (!closePolygon()) emit finishRequested();
    return true;
  }
  return false;
}

void SketchMode::clearPreview() {
  if (!view_->isReady()) return;
  if (!preview_.IsNull() && view_->context()->IsDisplayed(preview_)) view_->context()->Remove(preview_, false);
  preview_.Nullify();
  view_->redraw();
}

void SketchMode::redisplay() { updatePreview(); }

void SketchMode::updatePreview() {
  clearPreview();
  if (!view_->isReady() || !active_ || points_.empty() || !hasCursor_) return;
  const gp_Pln pln(frame_);
  auto P = [&](double u, double v) { return ElSLib::Value(u, v, pln); };
  TopoDS_Shape shape;
  try {
    const gp_Pnt2d& a = points_.front();
    const gp_Pnt2d& c = cursor_;
    if (tool_ == Tool::Rectangle) {
      if (std::abs(c.X() - a.X()) < 1e-9 || std::abs(c.Y() - a.Y()) < 1e-9) return;
      BRepBuilderAPI_MakePolygon mp(P(a.X(), a.Y()), P(c.X(), a.Y()), P(c.X(), c.Y()), P(a.X(), c.Y()), true);
      shape = mp.Shape();
    } else if (tool_ == Tool::Circle) {
      const double r = a.Distance(c);
      if (r < 1e-9) return;
      shape = BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(P(a.X(), a.Y()), frame_.Direction(), frame_.XDirection()), r)).Edge();
    } else if (tool_ == Tool::Polygon) {
      BRepBuilderAPI_MakePolygon mp;
      for (const auto& p : points_) mp.Add(P(p.X(), p.Y()));
      if (c.Distance(points_.back()) > 1e-9) mp.Add(P(c.X(), c.Y()));
      if (!mp.IsDone()) return;
      shape = mp.Shape();
    }
  } catch (...) {
    return;
  }
  if (shape.IsNull()) return;
  preview_ = new AIS_Shape(shape);
  preview_->SetColor(amber());
  preview_->Attributes()->SetWireAspect(new Prs3d_LineAspect(amber(), Aspect_TOL_DASH, 2.0));
  preview_->Attributes()->SetLineAspect(new Prs3d_LineAspect(amber(), Aspect_TOL_DASH, 2.0));
  view_->markHelper(preview_);
  view_->context()->Display(preview_, AIS_WireFrame, -1, false);
  view_->context()->Deactivate(preview_);
  view_->redraw();
}

} // namespace hcad::app
