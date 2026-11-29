#include "app/DragHandle.h"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRep_Builder.hxx>
#include <Graphic3d_ZLayerId.hxx>
#include <Prs3d_LineAspect.hxx>
#include <Prs3d_ShadingAspect.hxx>
#include <Prs3d_TextAspect.hxx>
#include <Standard_Failure.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TopoDS_Compound.hxx>

#include <QString>

#include <algorithm>
#include <cmath>

namespace hcad::app {

namespace {
Quantity_Color amber() { return Quantity_Color(1.0, 0.71, 0.24, Quantity_TOC_sRGB); }
Quantity_Color bright() { return Quantity_Color(1.0, 0.86, 0.55, Quantity_TOC_sRGB); }

double segDistance(const QPointF& p, const QPointF& a, const QPointF& b) {
  const QPointF ab = b - a, ap = p - a;
  const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
  double t = len2 > 0 ? (ap.x() * ab.x() + ap.y() * ab.y()) / len2 : 0;
  t = std::clamp(t, 0.0, 1.0);
  const QPointF q = a + t * ab;
  return std::hypot(p.x() - q.x(), p.y() - q.y());
}
} // namespace

DragHandle::DragHandle(OcctViewWidget* view) : QObject(view), view_(view) {}

DragHandle::~DragHandle() {
  if (view_->handle() == this) view_->setHandle(nullptr);
  erase();
}

void DragHandle::setGeometry(const gp_Pnt& base, const gp_Dir& dir) {
  base_ = base;
  dir_ = dir;
  if (visible_) rebuild();
}

void DragHandle::setValue(double v) {
  value_ = std::clamp(v, min_, max_);
  if (visible_) rebuild();
}

void DragHandle::show() {
  visible_ = true;
  view_->setHandle(this);
  rebuild();
}

void DragHandle::hide() {
  visible_ = false;
  dragging_ = false;
  if (view_->handle() == this) view_->setHandle(nullptr);
  erase();
  if (view_->isReady()) view_->redraw();
}

void DragHandle::redisplay() {
  if (visible_) rebuild();
}

void DragHandle::erase() {
  if (!view_->isReady()) return;
  auto ctx = view_->context();
  if (!arrow_.IsNull() && ctx->IsDisplayed(arrow_)) ctx->Remove(arrow_, false);
  if (!label_.IsNull() && ctx->IsDisplayed(label_)) ctx->Remove(label_, false);
  arrow_.Nullify();
  label_.Nullify();
}

void DragHandle::rebuild() {
  erase();
  if (!view_->isReady() || !visible_) return;
  const double dpr = view_->pixelRatio();
  // Head size is constant on screen.
  const double headLen = std::max(view_->view()->Convert(static_cast<int>(26 * dpr)), 1e-3);
  const gp_Pnt tip = base_.Translated(gp_Vec(dir_) * value_);
  const gp_Dir pointing = value_ >= 0 ? dir_ : dir_.Reversed();
  // The shaft is at least ~70 px long so a small value still gives an arrow
  // that is easy to see and grab.
  const double minShaft = view_->view()->Convert(static_cast<int>(70 * dpr));
  const gp_Pnt tail = std::abs(value_) >= minShaft ? base_ : tip.Translated(gp_Vec(pointing) * -minShaft);
  TopoDS_Compound comp;
  BRep_Builder bb;
  bb.MakeCompound(comp);
  try {
    if (tail.Distance(tip) > 1e-6) bb.Add(comp, BRepBuilderAPI_MakeEdge(tail, tip).Edge());
    // Cone base behind the tip, apex at the tip.
    const gp_Pnt coneBase = tip.Translated(gp_Vec(pointing) * -headLen);
    bb.Add(comp, BRepPrimAPI_MakeCone(gp_Ax2(coneBase, pointing), headLen * 0.36, 0, headLen).Shape());
  } catch (const Standard_Failure&) {
    return;
  }
  const Quantity_Color c = hover_ || dragging_ ? bright() : amber();
  arrow_ = new AIS_Shape(comp);
  arrow_->SetColor(c);
  arrow_->Attributes()->SetWireAspect(new Prs3d_LineAspect(c, Aspect_TOL_SOLID, 2.5));
  arrow_->Attributes()->SetLineAspect(new Prs3d_LineAspect(c, Aspect_TOL_SOLID, 2.5));
  view_->markHelper(arrow_);
  auto ctx = view_->context();
  ctx->Display(arrow_, AIS_Shaded, -1, false);
  ctx->Deactivate(arrow_);
  ctx->SetZLayer(arrow_, Graphic3d_ZLayerId_Topmost);

  label_ = new AIS_TextLabel();
  label_->SetText(TCollection_ExtendedString(QString("%1 mm").arg(value_, 0, 'f', 2).toUtf8().constData(), true));
  label_->SetPosition(tip.Translated(gp_Vec(pointing) * headLen * 0.4));
  label_->SetColor(c);
  label_->SetHeight(15 * dpr);
  label_->SetFont("Arial");
  label_->SetZoomable(false);
  view_->markHelper(label_);
  ctx->Display(label_, 0, -1, false);
  ctx->Deactivate(label_);
  ctx->SetZLayer(label_, Graphic3d_ZLayerId_Topmost);
  view_->redraw();
}

QPoint DragHandle::tipPixel() const {
  const gp_Pnt tip = base_.Translated(gp_Vec(dir_) * value_);
  return view_->project(tip.X(), tip.Y(), tip.Z());
}

bool DragHandle::handleHit(const QPoint& px) const {
  if (!visible_ || !view_->isReady()) return false;
  const double dpr = view_->pixelRatio();
  const QPoint tip = tipPixel();
  if (std::hypot(double(px.x() - tip.x()), double(px.y() - tip.y())) <= 16 * dpr) return true;
  // Shaft: from the tip back along the arrow, at least ~70 px.
  const gp_Pnt tip3 = base_.Translated(gp_Vec(dir_) * value_);
  const gp_Dir pointing = value_ >= 0 ? dir_ : dir_.Reversed();
  const double minShaft = view_->view()->Convert(static_cast<int>(70 * dpr));
  const gp_Pnt tail = std::abs(value_) >= minShaft ? base_ : tip3.Translated(gp_Vec(pointing) * -minShaft);
  const QPoint b = view_->project(tail.X(), tail.Y(), tail.Z());
  return segDistance(QPointF(px), QPointF(b), QPointF(tip)) <= 7 * dpr;
}

double DragHandle::valueAtPixel(const QPoint& px, bool* ok) const {
  if (ok) *ok = false;
  gp_Pnt o;
  gp_Dir r;
  if (!view_->pixelRay(px, o, r)) return value_;
  // Closest point of the handle line base + t*dir to the view ray.
  const gp_Vec d(dir_), rv(r), w0(o, base_);
  const double b = d.Dot(rv), c = 1.0, e = rv.Dot(w0), dd = d.Dot(w0);
  const double denom = 1.0 * c - b * b;
  if (std::abs(denom) < 1e-6) return value_; // looking straight along the arrow
  if (ok) *ok = true;
  return (b * e - c * dd) / denom;
}

void DragHandle::handlePress(const QPoint& px) {
  bool ok = false;
  const double t = valueAtPixel(px, &ok);
  grab_ = ok ? value_ - t : 0;
  dragging_ = true;
  rebuild();
}

void DragHandle::handleHover(bool over) {
  hover_ = over;
  rebuild();
}

void DragHandle::handleDrag(const QPoint& px, Qt::KeyboardModifiers mods) {
  bool ok = false;
  const double t = valueAtPixel(px, &ok);
  if (!ok) return;
  double v = t + grab_;
  const double step = mods & Qt::ControlModifier ? 0.01 : 0.1; // Ctrl: finer
  v = std::round(v / step) * step;
  v = std::clamp(v, min_, max_);
  if (std::abs(v - value_) < 1e-9) return;
  value_ = v;
  emit dragged(v);
  rebuild();
}

void DragHandle::handleRelease() {
  dragging_ = false;
  rebuild();
  emit released(value_);
}

} // namespace hcad::app
