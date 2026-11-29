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

namespace hcad::app {

namespace {
Quantity_Color amber() { return Quantity_Color(1.0, 0.71, 0.24, Quantity_TOC_sRGB); }
Quantity_Color hoverBlue() { return Quantity_Color(0.45, 0.75, 1.0, Quantity_TOC_sRGB); }

// "12", "-3.5 mm", "1e-3mm": a plain length that dragging may overwrite.
bool isPlainLength(const std::string& expr) {
  static const QRegularExpression re(R"(^\s*[-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?\s*(mm)?\s*$)");
  return re.match(QString::fromStdString(expr)).hasMatch();
}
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

QString num(double v) {
  if (std::abs(v) < 1e-9) v = 0;
  return QString::number(v, 'g', 12) + " mm";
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
  for (const auto& e : s->entities())
    if (e.name == name) return &e;
  return nullptr;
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
    if (!selected_.empty()) {
      selected_.clear();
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
  if (!selected_.empty() && !entity(selected_)) {
    selected_.clear();
    emit selectionChanged({});
  }
  if (!entity(hover_)) hover_.clear();
  rebuildGraphics();
}

bool SketchEditor::select(const std::string& name) {
  if (!name.empty() && !entity(name)) return false;
  if (name == selected_) return true;
  selected_ = name;
  rebuildGraphics();
  emit selectionChanged(QString::fromStdString(name));
  if (!name.empty())
    emit statusText(QString("%1 selected: drag to move, drag a grip to reshape, click a dimension to type it, Delete removes it")
                        .arg(QString::fromStdString(name)));
  return true;
}

bool SketchEditor::deleteSelected() {
  auto* s = sketch();
  if (!s || selected_.empty() || !entity(selected_)) return false;
  const std::string name = selected_;
  emit aboutToChange(QString("Delete shape %1").arg(QString::fromStdString(name)));
  s = sketch();
  s->removeEntity(name);
  selected_.clear();
  hover_.clear();
  emit selectionChanged({});
  emit changed();
  emit statusText(QString("Deleted %1").arg(QString::fromStdString(name)));
  return true;
}

bool SketchEditor::key(int k) {
  if (!enabled_) return false;
  if (k == Qt::Key_Delete || k == Qt::Key_Backspace) return deleteSelected();
  if (k == Qt::Key_Escape && !selected_.empty()) {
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
  case doc::SketchEntity::Kind::Rectangle: {
    const double x = s->value(n + ".X"), y = s->value(n + ".Y"), w = s->value(n + ".W"), h = s->value(n + ".H");
    return {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
  }
  case doc::SketchEntity::Kind::Circle: {
    const double cx = s->value(n + ".X"), cy = s->value(n + ".Y"), r = s->value(n + ".D") / 2;
    return {{cx, cy}, {cx + r, cy}};
  }
  case doc::SketchEntity::Kind::Polygon: {
    std::vector<gp_Pnt2d> out;
    for (int i = 1; i <= e->corners; ++i) out.emplace_back(s->value(n + ".X" + std::to_string(i)), s->value(n + ".Y" + std::to_string(i)));
    return out;
  }
  }
  return {};
}

std::vector<std::string> SketchEditor::keysFor(const std::string& name, int grip) const {
  const auto* e = entity(name);
  if (!e) return {};
  const std::string& n = e->name;
  switch (e->kind) {
  case doc::SketchEntity::Kind::Rectangle:
    if (grip < 0) return {n + ".X", n + ".Y"};
    return {n + ".X", n + ".Y", n + ".W", n + ".H"};
  case doc::SketchEntity::Kind::Circle:
    if (grip == 1) return {n + ".D"};
    return {n + ".X", n + ".Y"};
  case doc::SketchEntity::Kind::Polygon: {
    std::vector<std::string> keys;
    for (int i = 1; i <= e->corners; ++i) {
      if (grip >= 0 && grip != i - 1) continue;
      keys.push_back(n + ".X" + std::to_string(i));
      keys.push_back(n + ".Y" + std::to_string(i));
    }
    return keys;
  }
  }
  return {};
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
    if (e.kind == doc::SketchEntity::Kind::Circle) {
      const gp_Pnt2d c(s->value(e.name + ".X"), s->value(e.name + ".Y"));
      const double r = std::abs(s->value(e.name + ".D")) / 2;
      edgeDist = std::abs(p.Distance(c) - r);
      inside = p.Distance(c) < r;
      area = M_PI * r * r;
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
  for (const auto& k : keys) {
    const auto* p = s->param(k);
    if (!p) return "Nothing to drag";
    if (!isPlainLength(p->expression))
      return QString("%1 is set by the expression \"%2\". Change it in the Properties panel.")
          .arg(QString::fromStdString(k), QString::fromStdString(p->expression));
  }
  startValues_.clear();
  for (const auto& k : keys) startValues_[k] = s->value(k);
  dragEntity_ = name;
  dragGrip_ = grip;
  dragStart_ = start;
  dragging_ = true;
  recorded_ = false;
  if (entity(name)->kind == doc::SketchEntity::Kind::Rectangle && grip >= 0) fixedCorner_ = grips(name)[(grip + 2) % 4];
  return {};
}

void SketchEditor::setValue(const std::string& key, double v) {
  if (auto* p = sketch()->param(key)) p->expression = num(v).toStdString();
}

void SketchEditor::dragTo(const gp_Pnt2d& p) {
  auto* s = sketch();
  const auto* e = entity(dragEntity_);
  if (!dragging_ || !s || !e) return;
  std::map<std::string, double> v; // new values
  const double du = p.X() - dragStart_.X(), dv = p.Y() - dragStart_.Y();
  const std::string& n = e->name;
  const bool whole = dragGrip_ < 0 || (e->kind == doc::SketchEntity::Kind::Circle && dragGrip_ == 0);
  if (whole) {
    for (const auto& [k, start] : startValues_) {
      const char axis = k[k.find('.') + 1];
      v[k] = start + (axis == 'X' ? du : dv);
    }
  } else if (e->kind == doc::SketchEntity::Kind::Rectangle) {
    const double w = std::abs(p.X() - fixedCorner_.X()), h = std::abs(p.Y() - fixedCorner_.Y());
    if (w < 1e-6 || h < 1e-6) return; // a flat rectangle is not allowed; wait for the next move
    v[n + ".X"] = std::min(p.X(), fixedCorner_.X());
    v[n + ".Y"] = std::min(p.Y(), fixedCorner_.Y());
    v[n + ".W"] = w;
    v[n + ".H"] = h;
  } else if (e->kind == doc::SketchEntity::Kind::Circle) {
    const gp_Pnt2d c(s->value(n + ".X"), s->value(n + ".Y"));
    const double d = 2 * p.Distance(c);
    if (d < 1e-6) return;
    v[n + ".D"] = d;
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
  }
  for (const auto& [k, val] : v) setValue(k, val);
  emit changed();
}

void SketchEditor::endDrag() {
  dragging_ = false;
  recorded_ = false;
  startValues_.clear();
  const auto* s = sketch();
  if (s && s->status == doc::FeatureStatus::Error) emit statusText(QString::fromStdString(s->error) + " (Ctrl+Z undoes the move)");
  rebuildGraphics();
}

// ---------------------------------------------------------------- dimensions

std::vector<SketchEditor::Dimension> SketchEditor::dimensions() const {
  const auto* e = entity(selected_);
  const auto* s = sketch();
  if (!e) return {};
  const std::string& n = e->name;
  auto text = [&](const std::string& key, const QString& prefix) {
    const auto* p = s->param(key);
    QString t = prefix + fmt_(s->value(key));
    if (p && !isPlainLength(p->expression)) t = prefix + QString::fromStdString(p->expression) + " = " + fmt_(s->value(key));
    return t;
  };
  std::vector<Dimension> out;
  if (e->kind == doc::SketchEntity::Kind::Rectangle) {
    const double x = s->value(n + ".X"), y = s->value(n + ".Y"), w = s->value(n + ".W"), h = s->value(n + ".H");
    out.push_back({n + ".W", text(n + ".W", ""), gp_Pnt2d(x + w / 2, std::min(y, y + h)), gp_Pnt2d(0, -1)});
    out.push_back({n + ".H", text(n + ".H", ""), gp_Pnt2d(std::min(x, x + w), y + h / 2), gp_Pnt2d(-1, 0)});
  } else if (e->kind == doc::SketchEntity::Kind::Circle) {
    const double cx = s->value(n + ".X"), cy = s->value(n + ".Y"), r = std::abs(s->value(n + ".D")) / 2;
    const double k = std::sqrt(0.5);
    out.push_back({n + ".D", text(n + ".D", QString::fromUtf8("Ø ")), gp_Pnt2d(cx + r * k, cy + r * k), gp_Pnt2d(k, k)});
  }
  return out;
}

QString SketchEditor::editDimension(const std::string& key, const QString& typed) {
  auto* s = sketch();
  if (!s || !s->param(key)) return "Unknown dimension";
  QString t = typed.trimmed();
  if (t.isEmpty()) return "Type a value";
  if (isPlainNumber(t)) t += " mm";
  const std::string old = s->param(key)->expression;
  if (t.toStdString() == old) return {};
  emit aboutToChange(QString("Set %1").arg(QString::fromStdString(key)));
  s = sketch();
  s->param(key)->expression = t.toStdString();
  emit changed();
  s = sketch();
  QString err;
  if (s->status == doc::FeatureStatus::Error) err = QString::fromStdString(s->error);
  else if (s->value(key) <= 0) err = QString("%1 must be bigger than 0").arg(QString::fromStdString(key));
  if (!err.isEmpty()) {
    s->param(key)->expression = old;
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

gp_Pnt SketchEditor::labelPoint(const Dimension& d) const {
  // Far enough from the outline that the text never covers it.
  const double dpr = view_->pixelRatio();
  const double halfText = d.text.size() * 4.5 + 4;
  const double off = pixelsToMm((std::abs(d.offsetDir.X()) * halfText + std::abs(d.offsetDir.Y()) * 12 + 6) * dpr);
  return ElSLib::Value(d.anchor.X() + d.offsetDir.X() * off, d.anchor.Y() + d.offsetDir.Y() * off, gp_Pln(mode_->frame()));
}

QPoint SketchEditor::dimensionPixel(size_t i) const {
  const auto dims = dimensions();
  if (i >= dims.size()) return {};
  const gp_Pnt c = labelPoint(dims[i]);
  return view_->project(c.X(), c.Y(), c.Z());
}

int SketchEditor::labelAt(const QPoint& px) const {
  const auto dims = dimensions();
  const double dpr = view_->pixelRatio();
  for (size_t i = 0; i < dims.size(); ++i) {
    const gp_Pnt c = labelPoint(dims[i]);
    const QPoint lp = view_->project(c.X(), c.Y(), c.Z());
    const double hw = dims[i].text.size() * 4.5 * dpr + 6 * dpr, hh = 11 * dpr;
    if (std::abs(px.x() - lp.x()) <= hw && std::abs(px.y() - lp.y()) <= hh) return static_cast<int>(i);
  }
  return -1;
}

bool SketchEditor::handleHit(const QPoint& px) const {
  if (!enabled_ || !sketch() || !view_->isReady() || dragging_) return enabled_ && dragging_;
  if (labelAt(px) >= 0) return true;
  gp_Pnt2d p;
  if (!toSketch(px, p)) return false;
  const double tol = pixelsToMm(7 * view_->pixelRatio());
  if (!selected_.empty() && gripAt(selected_, p, tol * 1.4) >= 0) return true;
  const std::string e = entityAt(p, tol);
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
  pressLabel_ = labelAt(px);
  if (pressLabel_ >= 0) return;
  gp_Pnt2d p;
  if (!toSketch(px, p)) return;
  const double tol = pixelsToMm(7 * view_->pixelRatio());
  int grip = selected_.empty() ? -1 : gripAt(selected_, p, tol * 1.4);
  std::string name = grip >= 0 ? selected_ : entityAt(p, tol);
  select(name);
  dragEntity_ = name;
  dragGrip_ = grip;
  dragStart_ = p;
}

void SketchEditor::handleDrag(const QPoint& px, Qt::KeyboardModifiers mods) {
  if (!pressed_ || pressLabel_ >= 0 || dragEntity_.empty()) return;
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
  if (!wasDragging && pressLabel_ >= 0) {
    const auto dims = dimensions();
    if (pressLabel_ < static_cast<int>(dims.size())) openEditor(dims[pressLabel_], pressPx_);
  }
  pressLabel_ = -1;
}

void SketchEditor::openEditor(const Dimension& d, const QPoint& px) {
  if (editor_) editor_->close();
  const auto* s = sketch();
  if (!s || !s->param(d.key)) return;
  auto* line = new QLineEdit(view_);
  line->setWindowFlags(Qt::Popup | Qt::FramelessWindowHint);
  line->setAttribute(Qt::WA_DeleteOnClose);
  line->setObjectName("dimensionEditor");
  line->setText(QString::fromStdString(s->param(d.key)->expression));
  line->selectAll();
  line->setMinimumWidth(120);
  line->setToolTip("Type a value or an expression; Enter applies, Esc cancels");
  const double dpr = view_->pixelRatio();
  const QPoint logical(static_cast<int>(px.x() / dpr), static_cast<int>(px.y() / dpr));
  line->adjustSize();
  line->move(view_->mapToGlobal(logical) - QPoint(line->width() / 2, line->height() / 2));
  const std::string key = d.key;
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
  auto drop = [&](const Handle(AIS_InteractiveObject)& o) {
    if (!o.IsNull() && ctx->IsDisplayed(o)) ctx->Remove(o, false);
  };
  drop(hoverShape_);
  drop(selShape_);
  drop(gripShape_);
  for (const auto& l : labels_) drop(l);
  hoverShape_.Nullify();
  selShape_.Nullify();
  gripShape_.Nullify();
  labels_.clear();
}

void SketchEditor::showOutline(Handle(AIS_Shape)& slot, const std::string& name, const Quantity_Color& c, double width) {
  const auto* e = entity(name);
  if (!e) return;
  const gp_Pln pln(mode_->frame());
  auto P = [&](const gp_Pnt2d& p) { return ElSLib::Value(p.X(), p.Y(), pln); };
  TopoDS_Shape shape;
  try {
    if (e->kind == doc::SketchEntity::Kind::Circle) {
      const auto g = grips(name);
      const double r = g[0].Distance(g[1]);
      if (r < 1e-9) return;
      gp_Ax3 fr = mode_->frame();
      fr.SetLocation(P(g[0]));
      shape = BRepBuilderAPI_MakeEdge(gp_Circ(fr.Ax2(), r)).Edge();
    } else {
      BRepBuilderAPI_MakePolygon mp;
      for (const auto& p : grips(name)) mp.Add(P(p));
      mp.Close();
      if (!mp.IsDone()) return;
      shape = mp.Shape();
    }
  } catch (const Standard_Failure&) {
    return;
  }
  slot = new AIS_Shape(shape);
  slot->SetColor(c);
  slot->Attributes()->SetWireAspect(new Prs3d_LineAspect(c, Aspect_TOL_SOLID, width));
  slot->Attributes()->SetLineAspect(new Prs3d_LineAspect(c, Aspect_TOL_SOLID, width));
  view_->markHelper(slot);
  view_->context()->Display(slot, AIS_WireFrame, -1, false);
  view_->context()->Deactivate(slot);
  view_->context()->SetZLayer(slot, Graphic3d_ZLayerId_Topmost);
}

void SketchEditor::rebuildGraphics() {
  if (!view_->isReady()) return;
  eraseGraphics();
  if (enabled_ && sketch()) {
    if (!hover_.empty() && hover_ != selected_) showOutline(hoverShape_, hover_, hoverBlue(), 3.0);
    if (!selected_.empty()) {
      showOutline(selShape_, selected_, amber(), 3.0);
      const gp_Pln pln(mode_->frame());
      TopoDS_Compound comp;
      BRep_Builder bb;
      bb.MakeCompound(comp);
      for (const auto& g : grips(selected_)) bb.Add(comp, BRepBuilderAPI_MakeVertex(ElSLib::Value(g.X(), g.Y(), pln)).Vertex());
      gripShape_ = new AIS_Shape(comp);
      gripShape_->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_BALL, amber(), 2.0));
      view_->markHelper(gripShape_);
      view_->context()->Display(gripShape_, AIS_WireFrame, -1, false);
      view_->context()->Deactivate(gripShape_);
      view_->context()->SetZLayer(gripShape_, Graphic3d_ZLayerId_Topmost);

      const double dpr = view_->pixelRatio();
      for (const auto& d : dimensions()) {
        Handle(AIS_TextLabel) l = new AIS_TextLabel();
        l->SetText(TCollection_ExtendedString(d.text.toUtf8().constData(), true));
        l->SetPosition(labelPoint(d));
        l->SetColor(amber());
        l->SetHeight(15 * dpr);
        l->SetFont("Arial");
        l->SetZoomable(false);
        l->SetHJustification(Graphic3d_HTA_CENTER);
        l->SetVJustification(Graphic3d_VTA_CENTER);
        view_->markHelper(l);
        view_->context()->Display(l, 0, -1, false);
        view_->context()->Deactivate(l);
        view_->context()->SetZLayer(l, Graphic3d_ZLayerId_Topmost);
        labels_.push_back(l);
      }
    }
  }
  view_->redraw();
}

} // namespace hcad::app
