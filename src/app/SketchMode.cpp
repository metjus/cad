#include "app/SketchMode.h"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRep_Builder.hxx>
#include <ElSLib.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Circ.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <Geom_TrimmedCurve.hxx>

#include <algorithm>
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
  hasCursor_ = false;
  view_->setTool(this);
  view_->setGridPlane(frame, snapStep_ >= 1 ? snapStep_ : 1.0);
  setTool(Tool::Rectangle);
}

void SketchMode::setSnapStep(double mm) {
  snapStep_ = mm > 0 ? mm : 0;
  if (active_) view_->setGridPlane(frame_, snapStep_ > 0 ? snapStep_ : 1.0);
}

void SketchMode::end() {
  clearPreview();
  clearCross();
  active_ = false;
  tool_ = Tool::None;
  points_.clear();
  view_->setTool(nullptr);
  view_->setGridPlane(gp_Ax3(gp::Origin(), gp::DZ(), gp::DX()), 10.0);
}

void SketchMode::setTool(Tool t) {
  const bool changedTool = t != tool_;
  tool_ = t;
  points_.clear();
  refs_.clear();
  chainLines_ = 0;
  updatePreview();
  emit statusText(hint());
  if (changedTool) emit toolChanged(t);
}

QString SketchMode::hint() const {
  switch (tool_) {
  case Tool::Rectangle: return points_.empty() ? "Rectangle: click the first corner" : "Rectangle: click the opposite corner (Esc cancels)";
  case Tool::Circle: return points_.empty() ? "Circle: click the centre" : "Circle: click a point on the circle (Esc cancels)";
  case Tool::Polygon:
    return points_.size() < 3 ? "Polygon: click the corners" : "Polygon: click the first corner or press Enter to close it";
  case Tool::Line:
    return points_.empty() ? "Line: click the start point (clicks near an existing point join it)"
                           : "Line: click the next point; click the first point to close, Esc to stop";
  case Tool::Arc:
    return points_.empty() ? "Arc: click the start point" : points_.size() == 1 ? "Arc: click the end point" : "Arc: click a point on the arc";
  case Tool::None: break;
  }
  return "Select: click shapes, points or lines (Shift adds), drag to move, click a dimension to type it, Delete removes. "
         "L / A / R / C draw, D dimensions, H / V / T / = constrain, Ctrl+Enter finishes.";
}

bool SketchMode::toSketch(const QPoint& px, Qt::KeyboardModifiers mods, gp_Pnt2d& out, std::string* ref) const {
  gp_Pnt p;
  if (!view_->planePoint(px, gp_Pln(frame_), p)) return false;
  double u, v;
  ElSLib::Parameters(gp_Pln(frame_), p, u, v);
  if (ref) ref->clear();
  if (pointSnap_ && view_->isReady()) {
    const double tol = std::max(view_->view()->Convert(static_cast<int>(8 * view_->pixelRatio())), 1e-6);
    gp_Pnt2d snapped;
    std::string r;
    if (pointSnap_(gp_Pnt2d(u, v), tol, snapped, r)) {
      out = snapped;
      if (ref) *ref = r;
      return true;
    }
  }
  if (!(mods & Qt::ControlModifier) && snapStep_ > 0) {
    u = std::round(u / snapStep_) * snapStep_;
    v = std::round(v / snapStep_) * snapStep_;
  }
  out.SetCoord(u, v);
  return true;
}

void SketchMode::toolHover(const QPoint& px, Qt::KeyboardModifiers mods) {
  gp_Pnt2d p;
  if (!active_ || !toSketch(px, mods, p, &cursorRef_)) return;
  cursor_ = p;
  hasCursor_ = true;
  emit cursorMoved(p.X(), p.Y());
  if (!points_.empty()) updatePreview();
  else updateCross();
}

void SketchMode::toolClick(const QPoint& px, Qt::KeyboardModifiers mods) {
  gp_Pnt2d p;
  if (active_ && tool_ == Tool::None) {
    emit emptyClick();
    return;
  }
  std::string ref;
  if (!active_ || !toSketch(px, mods, p, &ref)) return;
  bool nearFirst = false;
  if ((tool_ == Tool::Polygon && points_.size() >= 3) || (tool_ == Tool::Line && chainLines_ >= 2 && !points_.empty())) {
    const gp_Pln pln(frame_);
    const gp_Pnt a = ElSLib::Value(points_.front().X(), points_.front().Y(), pln);
    const QPoint first = view_->project(a.X(), a.Y(), a.Z());
    nearFirst = (first - px).manhattanLength() <= static_cast<int>(10 * view_->pixelRatio());
  }
  addPoint(p, nearFirst, ref);
}

void SketchMode::clickAt(double u, double v) { addPoint(gp_Pnt2d(u, v), false); }

void SketchMode::clickAtRef(double u, double v, const std::string& ref) { addPoint(gp_Pnt2d(u, v), false, ref); }

void SketchMode::addPoint(const gp_Pnt2d& p, bool nearFirst, const std::string& ref) {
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
  case Tool::Line: {
    if (points_.empty()) {
      points_.push_back(p);
      refs_ = {ref};
      chainLines_ = 0;
      break;
    }
    // points_ = {chain start, previous point}
    const gp_Pnt2d a = points_.back();
    if (p.Distance(a) < 1e-9) return;
    const bool closes = chainLines_ >= 2 && (nearFirst || p.Distance(points_.front()) < 1e-9 ||
                                             (!ref.empty() && !refs_.empty() && ref == refs_.front()));
    const bool continues = chainLines_ > 0;
    const QString startRef = continues ? QString() : QString::fromStdString(refs_.front());
    emit lineDrawn(a, closes ? points_.front() : p, startRef, closes ? QString() : QString::fromStdString(ref), continues, closes);
    ++chainLines_;
    if (closes || (!ref.empty() && continues)) {
      // Closed, or joined an existing point: the chain is done.
      points_.clear();
      refs_.clear();
      chainLines_ = 0;
    } else {
      if (points_.size() == 1) points_.push_back(p);
      else points_.back() = p;
    }
    break;
  }
  case Tool::Arc: {
    if (points_.size() < 2) {
      if (!points_.empty() && p.Distance(points_.back()) < 1e-9) return;
      points_.push_back(p);
      refs_.push_back(ref);
      break;
    }
    // Circle through start, end and the third point.
    const gp_Pnt2d &s = points_[0], &e = points_[1];
    const double ax = s.X(), ay = s.Y(), bx = e.X(), by = e.Y(), cx = p.X(), cy = p.Y();
    const double d = 2 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by));
    if (std::abs(d) < 1e-9) {
      emit statusText("Arc: the three points lie on a line; click a point off the line");
      return;
    }
    const double ux = ((ax * ax + ay * ay) * (by - cy) + (bx * bx + by * by) * (cy - ay) + (cx * cx + cy * cy) * (ay - by)) / d;
    const double uy = ((ax * ax + ay * ay) * (cx - bx) + (bx * bx + by * by) * (ax - cx) + (cx * cx + cy * cy) * (bx - ax)) / d;
    const gp_Pnt2d c(ux, uy);
    const double r = c.Distance(s);
    auto ang = [&](const gp_Pnt2d& q) { return std::atan2(q.Y() - c.Y(), q.X() - c.X()) * 180 / M_PI; };
    double a1 = ang(s), a2 = ang(e), am = ang(p);
    auto ccwBetween = [](double from, double to, double x) {
      auto norm = [](double v) { while (v < 0) v += 360; while (v >= 360) v -= 360; return v; };
      return norm(x - from) < norm(to - from);
    };
    QString r1 = QString::fromStdString(refs_[0]), r2 = QString::fromStdString(refs_[1]);
    if (!ccwBetween(a1, a2, am)) {
      std::swap(a1, a2);
      std::swap(r1, r2);
    }
    while (a2 <= a1) a2 += 360;
    points_.clear();
    refs_.clear();
    emit arcDrawn(c, r, a1, a2, r1, r2);
    break;
  }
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
  refs_.clear();
  chainLines_ = 0;
  updatePreview();
  emit statusText(hint());
  return true;
}

bool SketchMode::toolKey(int key) {
  if (!active_) return false;
  if (tool_ == Tool::None && selectKeys_ && selectKeys_(key)) return true;
  if (key == Qt::Key_Escape) {
    // Esc drops the shape in progress, then the drawing tool, then finishes.
    if (cancelCurrent()) return true;
    if (tool_ != Tool::None) setTool(Tool::None);
    else emit finishRequested();
    return true;
  }
  if (key == Qt::Key_Return || key == Qt::Key_Enter) {
    if (tool_ == Tool::Line && cancelCurrent()) return true; // ends the line chain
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

void SketchMode::clearCross() {
  if (!view_->isReady()) return;
  if (!cross_.IsNull() && view_->context()->IsDisplayed(cross_)) view_->context()->Remove(cross_, false);
  cross_.Nullify();
}

void SketchMode::updateCross() {
  if (!view_->isReady()) return;
  if (!active_ || !hasCursor_) {
    clearCross();
    view_->redraw();
    return;
  }
  // Two short lines through the snapped point, about 20 px long on screen.
  const double half = std::max(view_->view()->Convert(static_cast<int>(10 * view_->pixelRatio())), 1e-3);
  const gp_Pln pln(frame_);
  const double u = cursor_.X(), v = cursor_.Y();
  TopoDS_Compound comp;
  BRep_Builder bb;
  bb.MakeCompound(comp);
  try {
    bb.Add(comp, BRepBuilderAPI_MakeEdge(ElSLib::Value(u - half, v, pln), ElSLib::Value(u + half, v, pln)).Edge());
    bb.Add(comp, BRepBuilderAPI_MakeEdge(ElSLib::Value(u, v - half, pln), ElSLib::Value(u, v + half, pln)).Edge());
  } catch (...) {
    return;
  }
  clearCross();
  Handle(AIS_Shape) cross = new AIS_Shape(comp);
  cross->SetColor(amber());
  cross->Attributes()->SetWireAspect(new Prs3d_LineAspect(amber(), Aspect_TOL_SOLID, 2.0));
  cross->Attributes()->SetLineAspect(new Prs3d_LineAspect(amber(), Aspect_TOL_SOLID, 2.0));
  view_->markHelper(cross);
  view_->context()->Display(cross, AIS_WireFrame, -1, false);
  view_->context()->Deactivate(cross);
  view_->context()->SetZLayer(cross, Graphic3d_ZLayerId_Topmost);
  cross_ = cross;
  view_->redraw();
}

void SketchMode::updatePreview() {
  clearPreview();
  if (!view_->isReady()) return;
  if (!active_ || points_.empty() || !hasCursor_) {
    updateCross();
    return;
  }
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
    } else if (tool_ == Tool::Line) {
      const gp_Pnt2d& b = points_.back();
      if (c.Distance(b) < 1e-9) return;
      shape = BRepBuilderAPI_MakeEdge(P(b.X(), b.Y()), P(c.X(), c.Y())).Edge();
    } else if (tool_ == Tool::Arc) {
      if (points_.size() == 1) {
        if (c.Distance(a) < 1e-9) return;
        shape = BRepBuilderAPI_MakeEdge(P(a.X(), a.Y()), P(c.X(), c.Y())).Edge();
      } else {
        const gp_Pnt2d& e = points_[1];
        Handle(Geom_TrimmedCurve) arc;
        try {
          arc = GC_MakeArcOfCircle(P(a.X(), a.Y()), P(c.X(), c.Y()), P(e.X(), e.Y())).Value();
        } catch (...) {
        }
        if (arc.IsNull()) shape = BRepBuilderAPI_MakeEdge(P(a.X(), a.Y()), P(e.X(), e.Y())).Edge();
        else shape = BRepBuilderAPI_MakeEdge(arc).Edge();
      }
    } else if (tool_ == Tool::Polygon) {
      BRepBuilderAPI_MakePolygon mp;
      for (const auto& p : points_) mp.Add(P(p.X(), p.Y()));
      if (c.Distance(points_.back()) > 1e-9) mp.Add(P(c.X(), c.Y()));
      if (!mp.IsDone()) return;
      shape = mp.Shape();
    }
  } catch (...) {
    shape.Nullify();
  }
  if (shape.IsNull()) {
    updateCross();
    return;
  }
  preview_ = new AIS_Shape(shape);
  preview_->SetColor(amber());
  preview_->Attributes()->SetWireAspect(new Prs3d_LineAspect(amber(), Aspect_TOL_DASH, 2.0));
  preview_->Attributes()->SetLineAspect(new Prs3d_LineAspect(amber(), Aspect_TOL_DASH, 2.0));
  view_->markHelper(preview_);
  view_->context()->Display(preview_, AIS_WireFrame, -1, false);
  view_->context()->Deactivate(preview_);
  view_->context()->SetZLayer(preview_, Graphic3d_ZLayerId_Topmost);
  updateCross();
}

} // namespace hcad::app
