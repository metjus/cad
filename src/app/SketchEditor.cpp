#include "app/SketchEditor.h"
#include "app/SketchMode.h"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRep_Builder.hxx>
#include <ElSLib.hxx>
#include <Graphic3d_ZLayerId.hxx>
#include <Prs3d_LineAspect.hxx>
#include <Prs3d_PointAspect.hxx>
#include <Standard_Failure.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TopoDS_Compound.hxx>
#include <V3d_View.hxx>
#include <gp_Circ.hxx>
#include <gp_Pln.hxx>

#include <QApplication>
#include <QLineEdit>
#include <QRegularExpression>
#include <QShortcut>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace hcad::app {

namespace {
using K = doc::SketchEntity::Kind;
using CT = doc::SketchConstraint::Type;

Quantity_Color amber() { return Quantity_Color(1.0, 0.71, 0.24, Quantity_TOC_sRGB); }
Quantity_Color hoverBlue() { return Quantity_Color(0.45, 0.75, 1.0, Quantity_TOC_sRGB); }
Quantity_Color sketchBlue() { return Quantity_Color(0.47, 0.71, 1.0, Quantity_TOC_sRGB); }
Quantity_Color definedColor() { return Quantity_Color(0.93, 0.95, 0.97, Quantity_TOC_sRGB); }
Quantity_Color constructionColor() { return Quantity_Color(0.62, 0.66, 0.72, Quantity_TOC_sRGB); }
Quantity_Color ruleColor() { return Quantity_Color(0.62, 0.80, 0.62, Quantity_TOC_sRGB); }
Quantity_Color dimColor() { return Quantity_Color(0.92, 0.92, 0.92, Quantity_TOC_sRGB); }

bool isPlainNumber(const QString& s) {
  static const QRegularExpression re(R"(^\s*[-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?\s*$)");
  return re.match(s).hasMatch();
}

double segDistance(const gp_Pnt2d& p, const gp_Pnt2d& a, const gp_Pnt2d& b) {
  const double abx = b.X() - a.X(), aby = b.Y() - a.Y();
  const double len2 = abx * abx + aby * aby;
  double t = len2 > 0 ? ((p.X() - a.X()) * abx + (p.Y() - a.Y()) * aby) / len2 : 0;
  t = std::clamp(t, 0.0, 1.0);
  return p.Distance(gp_Pnt2d(a.X() + t * abx, a.Y() + t * aby));
}

double normDeg(double a) {
  while (a < 0) a += 360;
  while (a >= 360) a -= 360;
  return a;
}

// Distance from p to a sketch curve.
double curveDistance(const gp_Pnt2d& p, const doc::SketchCurve2D& c) {
  using T = doc::SketchCurve2D::Type;
  if (c.type == T::Line) return segDistance(p, c.a, c.b);
  const double d = std::abs(p.Distance(c.c) - c.r);
  if (c.type == T::Circle) return d;
  const double a = std::atan2(p.Y() - c.c.Y(), p.X() - c.c.X()) * 180 / M_PI;
  if (normDeg(a - c.a1) <= normDeg(c.a2 - c.a1)) return d;
  return std::min(p.Distance(c.a), p.Distance(c.b));
}

bool insidePolygon(const gp_Pnt2d& p, const std::vector<gp_Pnt2d>& pts) {
  bool in = false;
  for (size_t i = 0, j = pts.size() - 1; i < pts.size(); j = i++) {
    const gp_Pnt2d& a = pts[i];
    const gp_Pnt2d& b = pts[j];
    if ((a.Y() > p.Y()) != (b.Y() > p.Y()) && p.X() < (b.X() - a.X()) * (p.Y() - a.Y()) / (b.Y() - a.Y()) + a.X()) in = !in;
  }
  return in;
}

double polygonArea(const std::vector<gp_Pnt2d>& pts) {
  double a = 0;
  for (size_t i = 0, j = pts.size() - 1; i < pts.size(); j = i++) a += (pts[j].X() + pts[i].X()) * (pts[j].Y() - pts[i].Y());
  return std::abs(a) / 2;
}

gp_Pnt2d mid(const gp_Pnt2d& a, const gp_Pnt2d& b) { return gp_Pnt2d((a.X() + b.X()) / 2, (a.Y() + b.Y()) / 2); }

// Unit normal to the left of a -> b (or (0,1) for a zero-length segment).
gp_Pnt2d leftNormal(const gp_Pnt2d& a, const gp_Pnt2d& b) {
  const double dx = b.X() - a.X(), dy = b.Y() - a.Y(), l = std::hypot(dx, dy);
  return l > 1e-12 ? gp_Pnt2d(-dy / l, dx / l) : gp_Pnt2d(0, 1);
}

const char* ruleSymbol(CT t) {
  switch (t) {
  case CT::Horizontal: return "H";
  case CT::Vertical: return "V";
  case CT::Parallel: return "//";
  case CT::Perpendicular: return "90°";
  case CT::Equal: return "=";
  case CT::Tangent: return "T";
  case CT::PointOnCurve: return "On";
  case CT::Midpoint: return "Mid";
  case CT::Concentric: return "Conc";
  case CT::Fix: return "Fix";
  default: return "";
  }
}

QString valueText(const doc::SketchFeature* s, const std::string& key, const QString& prefix, const std::function<QString(double)>& fmt,
                  bool angle) {
  const auto* p = s->param(key);
  const double v = s->value(key);
  const QString val = angle ? QString::number(v, 'g', 6) + QString::fromUtf8("°") : fmt(v);
  if (p && !doc::isPlainValue(p->expression)) return prefix + QString::fromStdString(p->expression) + " = " + val;
  return prefix + val;
}
} // namespace

SketchEditor::SketchEditor(OcctViewWidget* view, SketchMode* mode) : QObject(view), view_(view), mode_(mode) {
  fmt_ = [](double v) { return QString::number(v, 'g', 6) + " mm"; };
}

SketchEditor::~SketchEditor() {
  if (view_->handle() == this) view_->setHandle(nullptr);
}

const doc::SketchEntity* SketchEditor::entity(const std::string& name) const {
  const auto* s = sketch();
  if (!s || name.empty()) return nullptr;
  return s->entity(name);
}

bool SketchEditor::validRef(const std::string& ref) const {
  const auto* s = sketch();
  if (!s || ref.empty()) return false;
  return s->entity(ref) || s->constraint(ref) || s->isPointRef(ref) || s->isCurveRef(ref);
}

std::string SketchEditor::selected() const {
  if (selection_.empty()) return {};
  const std::string& r = selection_.back();
  const auto* s = sketch();
  if (s && s->constraint(r)) return r;
  return doc::SketchFeature::entityOf(r);
}

void SketchEditor::setEnabled(bool on) {
  if (on == enabled_) return;
  enabled_ = on;
  if (on) {
    view_->setHandle(this);
  } else {
    if (view_->handle() == this) view_->setHandle(nullptr);
    if (editor_) editor_->close();
    pressed_ = dragging_ = false;
    hover_.clear();
    if (!selection_.empty()) {
      selection_.clear();
      emit selectionChanged({});
    }
  }
  rebuildGraphics();
}

void SketchEditor::clear() {
  setEnabled(false);
  eraseGraphics();
}

void SketchEditor::redisplay() {
  const size_t before = selection_.size();
  selection_.erase(std::remove_if(selection_.begin(), selection_.end(), [this](const std::string& r) { return !validRef(r); }),
                   selection_.end());
  if (selection_.size() != before) emit selectionChanged(QString::fromStdString(selected()));
  if (!validRef(hover_)) hover_.clear();
  rebuildGraphics();
}

bool SketchEditor::select(const std::string& ref) {
  if (!ref.empty() && !validRef(ref)) return false;
  if ((ref.empty() && selection_.empty()) || (selection_.size() == 1 && selection_.front() == ref)) return true;
  selection_.clear();
  if (!ref.empty()) selection_.push_back(ref);
  rebuildGraphics();
  emit selectionChanged(QString::fromStdString(selected()));
  if (!ref.empty())
    emit statusText(QString("%1 selected: drag to move, Shift+click adds, D dimensions, H / V / T / = constrain, Delete removes")
                        .arg(QString::fromStdString(ref)));
  return true;
}

bool SketchEditor::toggle(const std::string& ref) {
  if (!validRef(ref)) return false;
  auto it = std::find(selection_.begin(), selection_.end(), ref);
  if (it != selection_.end()) selection_.erase(it);
  else selection_.push_back(ref);
  rebuildGraphics();
  emit selectionChanged(QString::fromStdString(selected()));
  QStringList names;
  for (const auto& r : selection_) names << QString::fromStdString(r);
  emit statusText(QString("Selected: %1").arg(names.join(", ")));
  return true;
}

bool SketchEditor::deleteSelected() {
  auto* s = sketch();
  if (!s || selection_.empty()) return false;
  std::set<std::string> entities, constraints;
  for (const auto& r : selection_) {
    if (s->constraint(r)) constraints.insert(r);
    else if (const std::string e = doc::SketchFeature::entityOf(r); s->entity(e)) entities.insert(e);
  }
  if (entities.empty() && constraints.empty()) return false;
  QStringList names;
  for (const auto& e : entities) names << QString::fromStdString(e);
  for (const auto& c : constraints) names << QString::fromStdString(c);
  emit aboutToChange(QString("Delete %1").arg(names.join(", ")));
  s = sketch();
  for (const auto& c : constraints) s->removeConstraint(c);
  for (const auto& e : entities) s->removeEntity(e);
  selection_.clear();
  hover_.clear();
  emit selectionChanged({});
  emit changed();
  emit statusText(QString("Deleted %1").arg(names.join(", ")));
  return true;
}

bool SketchEditor::key(int k) {
  if (!enabled_) return false;
  if (k == Qt::Key_Delete || k == Qt::Key_Backspace) return deleteSelected();
  if (k == Qt::Key_Escape && !selection_.empty()) {
    select({});
    return true;
  }
  return false;
}

// ---------------------------------------------------------------- geometry

std::vector<gp_Pnt2d> SketchEditor::grips(const std::string& name) const {
  const auto* e = entity(name);
  const auto* s = sketch();
  if (!e) return {};
  const std::string& n = e->name;
  switch (e->kind) {
  case K::Rectangle: {
    const double x = s->value(n + ".X"), y = s->value(n + ".Y"), w = s->value(n + ".W"), h = s->value(n + ".H");
    return {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
  }
  case K::Circle: {
    const double cx = s->value(n + ".X"), cy = s->value(n + ".Y"), r = s->value(n + ".D") / 2;
    return {{cx, cy}, {cx + r, cy}};
  }
  case K::Polygon: {
    std::vector<gp_Pnt2d> out;
    for (int i = 1; i <= e->corners; ++i) out.emplace_back(s->value(n + ".X" + std::to_string(i)), s->value(n + ".Y" + std::to_string(i)));
    return out;
  }
  case K::Line: {
    gp_Pnt2d a, b;
    s->pointAt(n + ".P1", a);
    s->pointAt(n + ".P2", b);
    return {a, b};
  }
  case K::Arc: {
    gp_Pnt2d c, a, b;
    s->pointAt(n + ".C", c);
    s->pointAt(n + ".P1", a);
    s->pointAt(n + ".P2", b);
    return {c, a, b};
  }
  }
  return {};
}

int SketchEditor::gripOfPoint(const std::string& ref) const {
  const std::string name = doc::SketchFeature::entityOf(ref);
  const auto* e = entity(name);
  if (!e || ref.size() <= name.size() + 1) return -1;
  const std::string part = ref.substr(name.size() + 1);
  if (part == "C") return 0; // circle / arc centre
  if (part.size() >= 2 && part[0] == 'P') {
    const int i = std::atoi(part.c_str() + 1);
    if (e->kind == K::Arc) return i; // start 1, end 2
    return i - 1;
  }
  return -1;
}

std::vector<std::string> SketchEditor::keysFor(const std::string& name, int grip) const {
  const auto* e = entity(name);
  if (!e) return {};
  const std::string& n = e->name;
  switch (e->kind) {
  case K::Rectangle:
    if (grip < 0) return {n + ".X", n + ".Y"};
    return {n + ".X", n + ".Y", n + ".W", n + ".H"};
  case K::Circle:
    if (grip == 1) return {n + ".D"};
    return {n + ".X", n + ".Y"};
  case K::Polygon: {
    std::vector<std::string> keys;
    for (int i = 1; i <= e->corners; ++i) {
      if (grip >= 0 && grip != i - 1) continue;
      keys.push_back(n + ".X" + std::to_string(i));
      keys.push_back(n + ".Y" + std::to_string(i));
    }
    return keys;
  }
  case K::Line:
    if (grip == 0) return {n + ".X1", n + ".Y1"};
    if (grip == 1) return {n + ".X2", n + ".Y2"};
    return {n + ".X1", n + ".Y1", n + ".X2", n + ".Y2"};
  case K::Arc:
    if (grip == 1) return {n + ".R", n + ".A1"};
    if (grip == 2) return {n + ".R", n + ".A2"};
    return {n + ".X", n + ".Y"};
  }
  return {};
}

std::string SketchEditor::pointAt(const gp_Pnt2d& p, double tol) const {
  const auto* s = sketch();
  if (!s) return {};
  std::string best;
  double bestD = tol;
  for (const auto& r : s->pointRefs()) {
    if (r.size() > 2 && r.compare(r.size() - 2, 2, ".M") == 0) continue; // rectangle centres are not picked
    gp_Pnt2d q;
    if (!s->pointAt(r, q)) continue;
    const double d = p.Distance(q);
    // Prefer line and arc ends over the origin when they coincide.
    if (d < bestD || (d <= bestD + 1e-9 && best == "O")) {
      best = r;
      bestD = d;
    }
  }
  return best;
}

std::string SketchEditor::curveAt(const gp_Pnt2d& p, double tol) const {
  const auto* s = sketch();
  if (!s) return {};
  std::string best;
  double bestD = tol;
  for (const auto& r : s->curveRefs()) {
    doc::SketchCurve2D c;
    if (!s->curveAt(r, c)) continue;
    const double d = curveDistance(p, c);
    if (d <= bestD) {
      best = r;
      bestD = d;
    }
  }
  return best;
}

std::string SketchEditor::entityAt(const gp_Pnt2d& p, double tol) const {
  const auto* s = sketch();
  if (!s) return {};
  std::string best;
  int bestClass = 2;  // 0 = on the outline, 1 = inside
  double bestScore = std::numeric_limits<double>::max();
  for (const auto& e : s->entities()) {
    double edgeDist = 0, area = 0;
    bool inside = false;
    if (e.kind == K::Circle) {
      const gp_Pnt2d c(s->value(e.name + ".X"), s->value(e.name + ".Y"));
      const double r = std::abs(s->value(e.name + ".D")) / 2;
      edgeDist = std::abs(p.Distance(c) - r);
      inside = p.Distance(c) < r;
      area = M_PI * r * r;
    } else if (e.kind == K::Line || e.kind == K::Arc) {
      doc::SketchCurve2D c;
      if (!s->curveAt(e.name, c)) continue;
      edgeDist = curveDistance(p, c);
    } else {
      const auto pts = grips(e.name);
      if (pts.size() < 3) continue;
      edgeDist = std::numeric_limits<double>::max();
      for (size_t i = 0; i < pts.size(); ++i) edgeDist = std::min(edgeDist, segDistance(p, pts[i], pts[(i + 1) % pts.size()]));
      inside = insidePolygon(p, pts);
      area = polygonArea(pts);
    }
    int cls = edgeDist <= tol ? 0 : inside ? 1 : 2;
    const double score = cls == 0 ? edgeDist : area; // the smallest enclosing shape wins
    if (cls < bestClass || (cls == bestClass && cls < 2 && score < bestScore)) {
      best = e.name;
      bestClass = cls;
      bestScore = score;
    }
  }
  return bestClass < 2 ? best : std::string();
}

std::string SketchEditor::itemAt(const gp_Pnt2d& p, double tol) const {
  if (auto r = pointAt(p, tol * 1.2); !r.empty()) return r;
  if (auto r = curveAt(p, tol); !r.empty()) return r;
  return entityAt(p, tol);
}

int SketchEditor::gripAt(const std::string& name, const gp_Pnt2d& p, double tol) const {
  const auto g = grips(name);
  int best = -1;
  double bestD = tol;
  for (size_t i = 0; i < g.size(); ++i) {
    const double d = p.Distance(g[i]);
    if (d <= bestD) {
      best = static_cast<int>(i);
      bestD = d;
    }
  }
  return best;
}

// ---------------------------------------------------------------- dragging

QString SketchEditor::beginDrag(const std::string& name, int grip, const gp_Pnt2d& start) {
  auto* s = sketch();
  if (!s || !entity(name)) return "Nothing to drag";
  const auto keys = keysFor(name, grip);
  const bool constrained = !s->constraints().empty();
  int determined = 0;
  for (const auto& k : keys) {
    const auto* p = s->param(k);
    if (!p) return "Nothing to drag";
    if (!doc::isPlainValue(p->expression))
      return QString("%1 is set by the expression \"%2\". Change it in the Properties panel.")
          .arg(QString::fromStdString(k), QString::fromStdString(p->expression));
    if (s->locked.count(k))
      return QString("%1 is a fixed dimension (%2). Click its value to change it, or delete the dimension.")
          .arg(QString::fromStdString(k), QString::fromStdString(p->expression));
    if (constrained && s->solveInfo().determined.count(k)) ++determined;
  }
  if (constrained && determined == static_cast<int>(keys.size()))
    return QString("%1 is fully constrained and cannot be dragged").arg(QString::fromStdString(name));
  startValues_.clear();
  for (const auto& k : keys) startValues_[k] = s->value(k);
  dragEntity_ = name;
  dragGrip_ = grip;
  dragStart_ = start;
  dragging_ = true;
  recorded_ = false;
  if (entity(name)->kind == K::Rectangle && grip >= 0) fixedCorner_ = grips(name)[(grip + 2) % 4];
  return {};
}

void SketchEditor::setValue(const std::string& key, double v) {
  if (auto* p = sketch()->param(key)) p->expression = doc::plainValue(v, p->kind);
}

void SketchEditor::dragTo(const gp_Pnt2d& p) {
  auto* s = sketch();
  const auto* e = entity(dragEntity_);
  if (!dragging_ || !s || !e) return;
  std::map<std::string, double> v; // new values
  const double du = p.X() - dragStart_.X(), dv = p.Y() - dragStart_.Y();
  const std::string& n = e->name;
  const bool whole = dragGrip_ < 0 || ((e->kind == K::Circle || e->kind == K::Arc) && dragGrip_ == 0);
  if (whole) {
    for (const auto& [k, start] : startValues_) {
      const std::string part = k.substr(k.find('.') + 1);
      v[k] = start + (part[0] == 'X' ? du : dv);
    }
  } else if (e->kind == K::Rectangle) {
    const double w = std::abs(p.X() - fixedCorner_.X()), h = std::abs(p.Y() - fixedCorner_.Y());
    if (w < 1e-6 || h < 1e-6) return; // a flat rectangle is not allowed; wait for the next move
    v[n + ".X"] = std::min(p.X(), fixedCorner_.X());
    v[n + ".Y"] = std::min(p.Y(), fixedCorner_.Y());
    v[n + ".W"] = w;
    v[n + ".H"] = h;
  } else if (e->kind == K::Circle) {
    const gp_Pnt2d c(s->value(n + ".X"), s->value(n + ".Y"));
    const double d = 2 * p.Distance(c);
    if (d < 1e-6) return;
    v[n + ".D"] = d;
  } else if (e->kind == K::Arc) {
    const gp_Pnt2d c(s->value(n + ".X"), s->value(n + ".Y"));
    const double r = p.Distance(c);
    if (r < 1e-6) return;
    v[n + ".R"] = r;
    double a = std::atan2(p.Y() - c.Y(), p.X() - c.X()) * 180 / M_PI;
    // Keep the angle near its old value so the arc does not jump a turn.
    const std::string ak = n + (dragGrip_ == 1 ? ".A1" : ".A2");
    const double old = s->value(ak);
    while (a - old > 180) a -= 360;
    while (old - a > 180) a += 360;
    v[ak] = a;
  } else if (e->kind == K::Line) {
    const std::string i = std::to_string(dragGrip_ + 1);
    v[n + ".X" + i] = p.X();
    v[n + ".Y" + i] = p.Y();
  } else {
    const std::string i = std::to_string(dragGrip_ + 1);
    v[n + ".X" + i] = p.X();
    v[n + ".Y" + i] = p.Y();
  }
  bool differs = false;
  for (const auto& [k, val] : v)
    if (std::abs(s->value(k) - val) > 1e-9) differs = true;
  if (!differs) return;
  if (!recorded_) {
    emit aboutToChange(dragGrip_ < 0 ? QString("Move %1").arg(QString::fromStdString(n))
                                     : QString("Reshape %1").arg(QString::fromStdString(n)));
    recorded_ = true;
    s = sketch();
  }
  std::map<std::string, std::string> before;
  for (const auto& [k, val] : v) before[k] = s->param(k)->expression;
  for (const auto& [k, val] : v) setValue(k, val);
  const bool constrained = !s->constraints().empty();
  if (constrained)
    for (const auto& [k, val] : v) s->hold.insert(k);
  emit changed();
  s = sketch();
  if (constrained && s && s->status == doc::FeatureStatus::Error) {
    // The constraints do not allow this position: stay where we were.
    for (const auto& [k, expr] : before)
      if (auto* prm = s->param(k)) prm->expression = expr;
    emit changed();
    emit statusText("The constraints do not allow this position");
  }
  if ((s = sketch())) s->hold.clear();
}

void SketchEditor::endDrag() {
  dragging_ = false;
  recorded_ = false;
  startValues_.clear();
  auto* s = sketch();
  if (s) s->hold.clear();
  if (s && s->status == doc::FeatureStatus::Error) emit statusText(QString::fromStdString(s->error) + " (Ctrl+Z undoes the move)");
  rebuildGraphics();
}

// ---------------------------------------------------------------- dimensions

std::vector<SketchEditor::Dimension> SketchEditor::dimensions() const {
  const auto* e = entity(selected());
  const auto* s = sketch();
  if (!e) return {};
  const std::string& n = e->name;
  std::vector<Dimension> out;
  if (e->kind == K::Rectangle) {
    const double x = s->value(n + ".X"), y = s->value(n + ".Y"), w = s->value(n + ".W"), h = s->value(n + ".H");
    out.push_back({n + ".W", valueText(s, n + ".W", "", fmt_, false), gp_Pnt2d(x + w / 2, std::min(y, y + h)), gp_Pnt2d(0, -1)});
    out.push_back({n + ".H", valueText(s, n + ".H", "", fmt_, false), gp_Pnt2d(std::min(x, x + w), y + h / 2), gp_Pnt2d(-1, 0)});
  } else if (e->kind == K::Circle) {
    const double cx = s->value(n + ".X"), cy = s->value(n + ".Y"), r = std::abs(s->value(n + ".D")) / 2;
    const double k = std::sqrt(0.5);
    out.push_back({n + ".D", valueText(s, n + ".D", QString::fromUtf8("Ø "), fmt_, false), gp_Pnt2d(cx + r * k, cy + r * k), gp_Pnt2d(k, k)});
  } else if (e->kind == K::Arc) {
    doc::SketchCurve2D c;
    s->curveAt(n, c);
    double a2 = c.a2;
    while (a2 <= c.a1) a2 += 360;
    const double am = (c.a1 + a2) / 2 * M_PI / 180;
    const gp_Pnt2d dir(std::cos(am), std::sin(am));
    out.push_back({n + ".R", valueText(s, n + ".R", "R ", fmt_, false), gp_Pnt2d(c.c.X() + c.r * dir.X(), c.c.Y() + c.r * dir.Y()), dir});
  }
  return out;
}

std::vector<SketchEditor::ConstraintLabel> SketchEditor::constraintLabels() const {
  const auto* s = sketch();
  std::vector<ConstraintLabel> out;
  if (!s) return out;
  std::map<std::string, int> perAnchor; // stacks symbols on the same curve
  for (const auto& c : s->constraints()) {
    if (c.type == CT::Coincident) continue;
    ConstraintLabel l;
    l.name = c.name;
    l.dimension = c.isDimension();
    gp_Pnt2d p, q;
    doc::SketchCurve2D c1, c2;
    const auto& r = c.refs;
    const bool p0 = !r.empty() && s->pointAt(r[0], p);
    const bool cur0 = !r.empty() && s->curveAt(r[0], c1);
    if (l.dimension) {
      const bool angle = c.type == CT::Angle;
      QString prefix = c.type == CT::Radius ? "R " : c.type == CT::Diameter ? QString::fromUtf8("Ø ") : "";
      l.text = valueText(s, c.name, prefix, fmt_, angle);
      if (c.type == CT::Radius || c.type == CT::Diameter) {
        if (!cur0) continue;
        double am = M_PI / 4;
        if (c1.type == doc::SketchCurve2D::Type::Arc) {
          double a2 = c1.a2;
          while (a2 <= c1.a1) a2 += 360;
          am = (c1.a1 + a2) / 2 * M_PI / 180;
        }
        l.offsetDir = gp_Pnt2d(std::cos(am), std::sin(am));
        l.anchor = gp_Pnt2d(c1.c.X() + c1.r * l.offsetDir.X(), c1.c.Y() + c1.r * l.offsetDir.Y());
      } else if (angle) {
        if (!cur0 || r.size() < 2 || !s->curveAt(r[1], c2)) continue;
        // Near the meeting point of the two lines (or the first line's middle).
        const double d1x = c1.b.X() - c1.a.X(), d1y = c1.b.Y() - c1.a.Y(), d2x = c2.b.X() - c2.a.X(), d2y = c2.b.Y() - c2.a.Y();
        const double den = d1x * d2y - d1y * d2x;
        gp_Pnt2d at = mid(c1.a, c1.b);
        if (std::abs(den) > 1e-12) {
          const double t = ((c2.a.X() - c1.a.X()) * d2y - (c2.a.Y() - c1.a.Y()) * d2x) / den;
          at = gp_Pnt2d(c1.a.X() + t * d1x, c1.a.Y() + t * d1y);
        }
        const double l1 = std::hypot(d1x, d1y), l2 = std::hypot(d2x, d2y);
        gp_Pnt2d bis(d1x / std::max(l1, 1e-12) + d2x / std::max(l2, 1e-12), d1y / std::max(l1, 1e-12) + d2y / std::max(l2, 1e-12));
        const double bl = std::hypot(bis.X(), bis.Y());
        l.offsetDir = bl > 1e-9 ? gp_Pnt2d(bis.X() / bl, bis.Y() / bl) : leftNormal(c1.a, c1.b);
        const double reach = std::min(l1, l2) * 0.35;
        l.anchor = gp_Pnt2d(at.X() + l.offsetDir.X() * reach, at.Y() + l.offsetDir.Y() * reach);
      } else {
        // Between two points: two points, a line's ends, point and its
        // foot on a line, or two parallel lines.
        gp_Pnt2d a, b;
        if (r.size() == 1 && cur0) {
          a = c1.a;
          b = c1.b;
        } else if (r.size() == 2 && p0 && s->pointAt(r[1], q)) {
          a = p;
          b = q;
        } else if (r.size() == 2 && (p0 || cur0) && s->curveAt(r[1], c2) && c2.type == doc::SketchCurve2D::Type::Line) {
          a = p0 ? p : c1.a;
          const double dx = c2.b.X() - c2.a.X(), dy = c2.b.Y() - c2.a.Y(), l2 = dx * dx + dy * dy;
          const double t = l2 > 0 ? ((a.X() - c2.a.X()) * dx + (a.Y() - c2.a.Y()) * dy) / l2 : 0;
          b = gp_Pnt2d(c2.a.X() + t * dx, c2.a.Y() + t * dy);
        } else {
          continue;
        }
        if (c.type == CT::HDistance) {
          l.anchor = gp_Pnt2d((a.X() + b.X()) / 2, std::min(a.Y(), b.Y()));
          l.offsetDir = gp_Pnt2d(0, -1);
        } else if (c.type == CT::VDistance) {
          l.anchor = gp_Pnt2d(std::max(a.X(), b.X()), (a.Y() + b.Y()) / 2);
          l.offsetDir = gp_Pnt2d(1, 0);
        } else {
          l.anchor = mid(a, b);
          l.offsetDir = leftNormal(a, b);
        }
      }
    } else {
      l.text = ruleSymbol(c.type);
      std::string key;
      if (c.type == CT::PointOnCurve || c.type == CT::Midpoint) {
        if (!p0) continue;
        l.anchor = p;
        l.offsetDir = gp_Pnt2d(0.7071, 0.7071);
        key = r[0];
      } else if (c.type == CT::Fix) {
        if (!p0) continue;
        l.anchor = p;
        l.offsetDir = gp_Pnt2d(-0.7071, 0.7071);
        key = r[0];
      } else if (cur0) {
        if (c1.type == doc::SketchCurve2D::Type::Line) {
          l.anchor = mid(c1.a, c1.b);
          l.offsetDir = leftNormal(c1.a, c1.b);
        } else {
          l.anchor = gp_Pnt2d(c1.c.X(), c1.c.Y() + c1.r);
          l.offsetDir = gp_Pnt2d(0, 1);
        }
        key = r[0];
      } else if (p0) {
        // Horizontal / vertical between two points.
        gp_Pnt2d b = p;
        if (r.size() > 1) s->pointAt(r[1], b);
        l.anchor = mid(p, b);
        l.offsetDir = gp_Pnt2d(0, 1);
        key = r[0];
      } else {
        continue;
      }
      const int k = perAnchor[key]++;
      if (k > 0) {
        // Stack further symbols along the curve.
        const double step = pixelsToMm(18 * view_->pixelRatio()) * k;
        l.anchor = gp_Pnt2d(l.anchor.X() - l.offsetDir.Y() * step, l.anchor.Y() + l.offsetDir.X() * step);
      }
      // Rules on the second curve of a pair get a label there too (only one
      // is clickable: the first).
    }
    out.push_back(l);
  }
  return out;
}

QString SketchEditor::editDimension(const std::string& key, const QString& typed) {
  auto* s = sketch();
  if (!s || !s->param(key)) return "Unknown dimension";
  const doc::ParamKind kind = s->param(key)->kind;
  QString t = typed.trimmed();
  if (t.isEmpty()) return "Type a value";
  if (isPlainNumber(t)) t += kind == doc::ParamKind::Angle ? " deg" : " mm";
  const std::string old = s->param(key)->expression;
  const bool wasLocked = s->locked.count(key) > 0;
  const bool shapeKey = s->constraint(key) == nullptr;
  if (t.toStdString() == old && (wasLocked || !shapeKey)) return {};
  emit aboutToChange(QString("Set %1").arg(QString::fromStdString(key)));
  s = sketch();
  s->param(key)->expression = t.toStdString();
  if (shapeKey) s->locked.insert(key); // a typed shape dimension is fixed for the solver
  emit changed();
  s = sketch();
  QString err;
  if (s->status == doc::FeatureStatus::Error) err = QString::fromStdString(s->error);
  else if (kind == doc::ParamKind::Angle && !(s->value(key) > 0 && s->value(key) < 360))
    err = QString("%1 must be between 0 and 360 degrees").arg(QString::fromStdString(key));
  else if (kind != doc::ParamKind::Angle && s->value(key) <= 0)
    err = QString("%1 must be bigger than 0").arg(QString::fromStdString(key));
  if (!err.isEmpty()) {
    s->param(key)->expression = old;
    if (!wasLocked) s->locked.erase(key);
    emit changed();
    emit changeCancelled();
    emit statusText(err);
    return err;
  }
  emit statusText(QString("%1 = %2").arg(QString::fromStdString(key), t));
  return {};
}

// ---------------------------------------------------------------- viewport

bool SketchEditor::toSketch(const QPoint& px, gp_Pnt2d& out) const {
  gp_Pnt p;
  const gp_Pln pln(mode_->frame());
  if (!view_->planePoint(px, pln, p)) return false;
  double u, v;
  ElSLib::Parameters(pln, p, u, v);
  out.SetCoord(u, v);
  return true;
}

double SketchEditor::pixelsToMm(double px) const {
  if (!view_->isReady()) return px * 0.1;
  return std::max(view_->view()->Convert(static_cast<int>(std::lround(px))), 1e-6);
}

gp_Pnt SketchEditor::labelPoint(const gp_Pnt2d& anchor, const gp_Pnt2d& dir, const QString& text) const {
  // Far enough from the outline that the text never covers it.
  const double dpr = view_->pixelRatio();
  const double halfText = text.size() * 4.5 + 4;
  const double off = pixelsToMm((std::abs(dir.X()) * halfText + std::abs(dir.Y()) * 12 + 6) * dpr);
  return ElSLib::Value(anchor.X() + dir.X() * off, anchor.Y() + dir.Y() * off, gp_Pln(mode_->frame()));
}

QPoint SketchEditor::dimensionPixel(size_t i) const {
  const auto dims = dimensions();
  if (i >= dims.size()) return {};
  const gp_Pnt c = labelPoint(dims[i].anchor, dims[i].offsetDir, dims[i].text);
  return view_->project(c.X(), c.Y(), c.Z());
}

QPoint SketchEditor::constraintPixel(const std::string& name) const {
  for (const auto& l : constraintLabels())
    if (l.name == name) {
      const gp_Pnt c = labelPoint(l.anchor, l.offsetDir, l.text);
      return view_->project(c.X(), c.Y(), c.Z());
    }
  return {};
}

bool SketchEditor::labelAt(const QPoint& px, int& dimIndex, std::string& constraint) const {
  dimIndex = -1;
  constraint.clear();
  const double dpr = view_->pixelRatio();
  auto hit = [&](const gp_Pnt2d& anchor, const gp_Pnt2d& dir, const QString& text) {
    const gp_Pnt c = labelPoint(anchor, dir, text);
    const QPoint lp = view_->project(c.X(), c.Y(), c.Z());
    const double hw = text.size() * 4.5 * dpr + 6 * dpr, hh = 11 * dpr;
    return std::abs(px.x() - lp.x()) <= hw && std::abs(px.y() - lp.y()) <= hh;
  };
  const auto dims = dimensions();
  for (size_t i = 0; i < dims.size(); ++i)
    if (hit(dims[i].anchor, dims[i].offsetDir, dims[i].text)) {
      dimIndex = static_cast<int>(i);
      return true;
    }
  for (const auto& l : constraintLabels())
    if (hit(l.anchor, l.offsetDir, l.text)) {
      constraint = l.name;
      return true;
    }
  return false;
}

bool SketchEditor::handleHit(const QPoint& px) const {
  if (!enabled_ || !sketch() || !view_->isReady() || dragging_) return enabled_ && dragging_;
  int di;
  std::string cn;
  if (labelAt(px, di, cn)) {
    if (cn != hover_ && !cn.empty()) {
      hover_ = cn;
      const_cast<SketchEditor*>(this)->rebuildGraphics();
    }
    return true;
  }
  gp_Pnt2d p;
  if (!toSketch(px, p)) return false;
  const double tol = pixelsToMm(7 * view_->pixelRatio());
  const std::string sel = selected();
  if (!sel.empty() && entity(sel) && gripAt(sel, p, tol * 1.4) >= 0) return true;
  const std::string e = itemAt(p, tol);
  if (e != hover_) {
    hover_ = e;
    const_cast<SketchEditor*>(this)->rebuildGraphics();
  }
  return !e.empty();
}

void SketchEditor::handleHover(bool over) {
  if (!over && !hover_.empty()) {
    hover_.clear();
    rebuildGraphics();
  }
}

void SketchEditor::handlePress(const QPoint& px) {
  pressPx_ = px;
  pressed_ = true;
  pressMods_ = QApplication::keyboardModifiers();
  labelAt(px, pressDim_, pressConstraint_);
  if (pressDim_ >= 0 || !pressConstraint_.empty()) return;
  gp_Pnt2d p;
  if (!toSketch(px, p)) return;
  const double tol = pixelsToMm(7 * view_->pixelRatio());
  const bool add = pressMods_ & (Qt::ShiftModifier | Qt::ControlModifier);
  // A grip of the selected shape (e.g. the circle's rim) first.
  const std::string sel = selected();
  int grip = (!add && entity(sel)) ? gripAt(sel, p, tol * 1.4) : -1;
  std::string item, name;
  if (grip >= 0) {
    name = sel;
    const auto* e = entity(sel);
    if (e->kind == K::Circle && grip == 1) item = sel;
    else item = pointAt(p, tol * 1.4);
    if (item.empty()) item = sel;
  } else {
    item = itemAt(p, tol);
    name = doc::SketchFeature::entityOf(item);
    if (item != name && sketch() && sketch()->isPointRef(item)) grip = gripOfPoint(item);
  }
  if (add) {
    if (!item.empty()) toggle(item);
    dragEntity_.clear();
    return;
  }
  if (item.empty()) select({});
  else if (std::find(selection_.begin(), selection_.end(), item) == selection_.end()) select(item);
  dragEntity_ = item == "O" ? std::string() : name;
  dragGrip_ = grip;
  dragStart_ = p;
}

void SketchEditor::handleDrag(const QPoint& px, Qt::KeyboardModifiers mods) {
  if (!pressed_ || pressDim_ >= 0 || !pressConstraint_.empty() || dragEntity_.empty()) return;
  gp_Pnt2d p;
  if (!toSketch(px, p)) return;
  const double step = mode_->snapStep();
  const bool snap = step > 0 && !(mods & Qt::ControlModifier);
  auto snapped = [&](double x) { return snap ? std::round(x / step) * step : x; };
  if (!dragging_) {
    if ((px - pressPx_).manhattanLength() <= static_cast<int>(4 * view_->pixelRatio())) return;
    const gp_Pnt2d start = dragStart_;
    const QString err = beginDrag(dragEntity_, dragGrip_, start);
    if (!err.isEmpty()) {
      pressed_ = false;
      emit statusText(err);
      return;
    }
  }
  if (dragGrip_ < 0) {
    dragTo(gp_Pnt2d(dragStart_.X() + snapped(p.X() - dragStart_.X()), dragStart_.Y() + snapped(p.Y() - dragStart_.Y())));
  } else {
    dragTo(gp_Pnt2d(snapped(p.X()), snapped(p.Y())));
  }
}

void SketchEditor::handleRelease() {
  const bool wasDragging = dragging_;
  if (dragging_) endDrag();
  pressed_ = false;
  if (!wasDragging && pressDim_ >= 0) {
    const auto dims = dimensions();
    if (pressDim_ < static_cast<int>(dims.size())) openEditor(dims[static_cast<size_t>(pressDim_)].key, pressPx_);
  } else if (!wasDragging && !pressConstraint_.empty()) {
    const auto* s = sketch();
    const auto* c = s ? s->constraint(pressConstraint_) : nullptr;
    const bool add = pressMods_ & (Qt::ShiftModifier | Qt::ControlModifier);
    if (c && add) toggle(c->name);
    else if (c && c->isDimension() && std::find(selection_.begin(), selection_.end(), c->name) != selection_.end())
      openEditor(c->name, pressPx_); // second click on a selected dimension edits it
    else if (c && c->isDimension()) {
      select(c->name);
      openEditor(c->name, pressPx_);
    } else if (c) {
      select(c->name);
      emit statusText(QString("%1 %2 selected: Delete removes it").arg(doc::toString(c->type), QString::fromStdString(c->name)));
    }
  }
  pressDim_ = -1;
  pressConstraint_.clear();
}

void SketchEditor::openDimensionEditor(const std::string& key) {
  for (size_t i = 0; i < dimensions().size(); ++i)
    if (dimensions()[i].key == key) {
      openEditor(key, dimensionPixel(i));
      return;
    }
  openEditor(key, constraintPixel(key));
}

void SketchEditor::openEditor(const std::string& key, const QPoint& px) {
  if (editor_) editor_->close();
  const auto* s = sketch();
  if (!s || !s->param(key)) return;
  if (qApp->property("hcad.noPrompts").toBool() && !qApp->property("hcad.smokeTest").toBool()) return;
  auto* line = new QLineEdit(view_);
  line->setWindowFlags(Qt::Popup | Qt::FramelessWindowHint);
  line->setAttribute(Qt::WA_DeleteOnClose);
  line->setObjectName("dimensionEditor");
  line->setText(QString::fromStdString(s->param(key)->expression));
  line->selectAll();
  line->setMinimumWidth(120);
  line->setToolTip("Type a value or an expression; Enter applies, Esc cancels");
  const double dpr = view_->pixelRatio();
  const QPoint logical(static_cast<int>(px.x() / dpr), static_cast<int>(px.y() / dpr));
  line->adjustSize();
  line->move(view_->mapToGlobal(logical) - QPoint(line->width() / 2, line->height() / 2));
  connect(line, &QLineEdit::returnPressed, this, [this, line, key] {
    const QString text = line->text();
    line->close();
    editDimension(key, text);
  });
  auto* esc = new QShortcut(QKeySequence(Qt::Key_Escape), line);
  connect(esc, &QShortcut::activated, line, &QWidget::close);
  editor_ = line;
  line->show();
  line->setFocus();
}

// ---------------------------------------------------------------- graphics

void SketchEditor::eraseGraphics() {
  if (!view_->isReady()) return;
  auto ctx = view_->context();
  for (const auto& o : graphics_)
    if (!o.IsNull() && ctx->IsDisplayed(o)) ctx->Remove(o, false);
  graphics_.clear();
}

TopoDS_Shape SketchEditor::outlineOf(const std::string& ref) const {
  const auto* s = sketch();
  if (!s) return {};
  const gp_Pln pln(mode_->frame());
  auto P = [&](const gp_Pnt2d& p) { return ElSLib::Value(p.X(), p.Y(), pln); };
  auto curveShape = [&](const doc::SketchCurve2D& c) -> TopoDS_Shape {
    using T = doc::SketchCurve2D::Type;
    if (c.type == T::Line) {
      if (c.a.Distance(c.b) < 1e-9) return {};
      return BRepBuilderAPI_MakeEdge(P(c.a), P(c.b)).Edge();
    }
    if (!(c.r > 1e-9)) return {};
    gp_Ax3 fr = mode_->frame();
    fr.SetLocation(P(c.c));
    const gp_Circ circ(fr.Ax2(), c.r);
    if (c.type == T::Circle) return BRepBuilderAPI_MakeEdge(circ).Edge();
    double a1 = c.a1 * M_PI / 180, a2 = c.a2 * M_PI / 180;
    while (a2 <= a1) a2 += 2 * M_PI;
    return BRepBuilderAPI_MakeEdge(circ, a1, a2).Edge();
  };
  try {
    gp_Pnt2d p;
    if (s->pointAt(ref, p)) return BRepBuilderAPI_MakeVertex(P(p)).Vertex();
    doc::SketchCurve2D c;
    const auto* e = s->entity(ref);
    if (e && (e->kind == K::Rectangle || e->kind == K::Polygon)) {
      BRepBuilderAPI_MakePolygon mp;
      for (const auto& g : grips(ref)) mp.Add(P(g));
      mp.Close();
      return mp.IsDone() ? mp.Shape() : TopoDS_Shape();
    }
    if (s->curveAt(ref, c)) return curveShape(c);
  } catch (const Standard_Failure&) {
  }
  return {};
}

Handle(AIS_Shape) SketchEditor::showShape(const TopoDS_Shape& shape, const Quantity_Color& c, double width, bool points,
                                          Aspect_TypeOfLine line) {
  if (shape.IsNull()) return {};
  Handle(AIS_Shape) ais = new AIS_Shape(shape);
  ais->SetColor(c);
  ais->Attributes()->SetWireAspect(new Prs3d_LineAspect(c, line, width));
  ais->Attributes()->SetLineAspect(new Prs3d_LineAspect(c, line, width));
  ais->Attributes()->SetPointAspect(new Prs3d_PointAspect(points ? Aspect_TOM_BALL : Aspect_TOM_POINT, c, points ? 2.0 : 1.0));
  view_->markHelper(ais);
  view_->context()->Display(ais, AIS_WireFrame, -1, false);
  view_->context()->Deactivate(ais);
  view_->context()->SetZLayer(ais, Graphic3d_ZLayerId_Topmost);
  graphics_.push_back(ais);
  return ais;
}

Handle(AIS_TextLabel) SketchEditor::showLabel(const gp_Pnt& at, const QString& text, const Quantity_Color& c, double height) {
  Handle(AIS_TextLabel) l = new AIS_TextLabel();
  l->SetText(TCollection_ExtendedString(text.toUtf8().constData(), true));
  l->SetPosition(at);
  l->SetColor(c);
  l->SetHeight(height * view_->pixelRatio());
  l->SetFont("Arial");
  l->SetZoomable(false);
  l->SetHJustification(Graphic3d_HTA_CENTER);
  l->SetVJustification(Graphic3d_VTA_CENTER);
  view_->markHelper(l);
  view_->context()->Display(l, 0, -1, false);
  view_->context()->Deactivate(l);
  view_->context()->SetZLayer(l, Graphic3d_ZLayerId_Topmost);
  graphics_.push_back(l);
  return l;
}

void SketchEditor::rebuildGraphics() {
  if (!view_->isReady()) return;
  eraseGraphics();
  const auto* s = sketch();
  // Joints, defined geometry and constraint labels show while drawing too;
  // hover, selection and grips only in Select.
  if (s && mode_->active()) {
    const gp_Pln pln(mode_->frame());
    BRep_Builder bb;
    // Fully defined geometry is drawn in white (only when the sketch uses
    // constraints or fixed dimensions, otherwise everything is free).
    const bool showDefined = !s->constraints().empty() || !s->locked.empty();
    if (showDefined && s->status == doc::FeatureStatus::Ok) {
      TopoDS_Compound comp;
      bb.MakeCompound(comp);
      int n = 0;
      for (const auto& e : s->entities()) {
        if (e.construction) continue;
        bool all = true;
        for (const auto& k : s->keysOfEntity(e.name)) all = all && s->solveInfo().determined.count(k) > 0;
        if (!all) continue;
        TopoDS_Shape o = outlineOf(e.name);
        if (!o.IsNull()) {
          bb.Add(comp, o);
          ++n;
        }
      }
      if (n) showShape(comp, definedColor(), 2.0);
    }
    // Line and arc ends and centres: small dots so joints can be seen.
    {
      TopoDS_Compound comp;
      bb.MakeCompound(comp);
      int n = 0;
      for (const auto& e : s->entities()) {
        if (e.kind != K::Line && e.kind != K::Arc && e.kind != K::Circle) continue;
        const char* parts[] = {".P1", ".P2", ".C"};
        for (const char* part : parts) {
          gp_Pnt2d p;
          if (s->pointAt(e.name + part, p)) {
            bb.Add(comp, BRepBuilderAPI_MakeVertex(ElSLib::Value(p.X(), p.Y(), pln)).Vertex());
            ++n;
          }
        }
      }
      if (n) showShape(comp, sketchBlue(), 1.0, true);
    }
    if (enabled_ && !hover_.empty() && std::find(selection_.begin(), selection_.end(), hover_) == selection_.end() && !s->constraint(hover_))
      showShape(outlineOf(hover_), hoverBlue(), 3.0, true);
    for (const auto& r : selection_) {
      if (s->constraint(r)) continue;
      showShape(outlineOf(r), amber(), 3.0, true);
    }
    const std::string sel = selected();
    if (enabled_ && entity(sel)) {
      TopoDS_Compound comp;
      bb.MakeCompound(comp);
      for (const auto& g : grips(sel)) bb.Add(comp, BRepBuilderAPI_MakeVertex(ElSLib::Value(g.X(), g.Y(), pln)).Vertex());
      showShape(comp, amber(), 2.0, true);
      for (const auto& d : dimensions()) showLabel(labelPoint(d.anchor, d.offsetDir, d.text), d.text, amber(), 15);
    }
    for (const auto& l : constraintLabels()) {
      const bool isSel = std::find(selection_.begin(), selection_.end(), l.name) != selection_.end();
      const Quantity_Color c = isSel ? amber() : hover_ == l.name ? hoverBlue() : l.dimension ? dimColor() : ruleColor();
      showLabel(labelPoint(l.anchor, l.offsetDir, l.text), l.text, c, l.dimension ? 14 : 12);
    }
  }
  view_->redraw();
}

} // namespace hcad::app
