// Sketch drawing (lines, arcs), constraints and the solver status of the
// open sketch.
#include "app/CommandRegistry.h"
#include "app/Icons.h"
#include "app/MainWindow.h"
#include "app/SketchEditor.h"
#include "app/SketchMode.h"
#include "document/Features.h"

#include <QLabel>
#include <QStatusBar>
#include <QToolBar>

#include <cmath>

namespace hcad::app {

namespace {

using CType = doc::SketchConstraint::Type;

std::string mm(double v) { return doc::plainValue(v, doc::ParamKind::Length); }
std::string deg(double v) { return doc::plainValue(v, doc::ParamKind::Angle); }

enum class RefKind { None, Point, Line, Round };

RefKind kindOf(const doc::SketchFeature& s, const std::string& ref) {
  if (s.isPointRef(ref)) return RefKind::Point;
  doc::SketchCurve2D c;
  if (s.isCurveRef(ref) && s.curveAt(ref, c)) return c.type == doc::SketchCurve2D::Type::Line ? RefKind::Line : RefKind::Round;
  return RefKind::None;
}

} // namespace

QString MainWindow::sketchStatusText(const doc::SketchFeature& s) const {
  const auto& info = s.solveInfo();
  QString t;
  switch (info.state) {
  case doc::SketchSolveInfo::State::NoConstraints: t = "No constraints"; break;
  case doc::SketchSolveInfo::State::Under:
    t = QString("Under-constrained: %1 degree%2 of freedom left").arg(info.dof).arg(info.dof == 1 ? "" : "s");
    break;
  case doc::SketchSolveInfo::State::Full: t = "Fully constrained"; break;
  case doc::SketchSolveInfo::State::Over: t = "Over-constrained: remove a constraint"; break;
  }
  if (!info.message.empty()) t += " - " + QString::fromStdString(info.message);
  return t;
}

void MainWindow::refreshSketchStatus() {
  if (!dofLabel_) return;
  const auto* s = dynamic_cast<const doc::SketchFeature*>(doc_.feature(sketchId_));
  if (!inSketch() || !s) {
    dofLabel_->clear();
    return;
  }
  const auto st = s->solveInfo().state;
  const char* color = st == doc::SketchSolveInfo::State::Full   ? "#7fd18b"
                      : st == doc::SketchSolveInfo::State::Over ? "#ff7a6a"
                                                                : "#c8ccd4";
  QString text = sketchStatusText(*s);
  dofLabel_->setToolTip(text);
  if (text.size() > 70) text = text.left(67) + "...";
  dofLabel_->setText(QString("  <span style='color:%1'>%2</span>  ").arg(color, text.toHtmlEscaped()));
}

void MainWindow::setupSketchDrawing() {
  sketch_->setPointSnap([this](const gp_Pnt2d& p, double tol, gp_Pnt2d& out, std::string& ref) {
    const auto* s = dynamic_cast<const doc::SketchFeature*>(doc_.feature(sketchId_));
    if (!s) return false;
    const std::string r = sketchEdit_->pointAt(p, tol);
    if (r.empty() || !s->pointAt(r, out)) return false;
    ref = r;
    return true;
  });
  connect(sketch_, &SketchMode::lineDrawn, this,
          [this](const gp_Pnt2d& a, const gp_Pnt2d& b, const QString& startRef, const QString& endRef, bool continues, bool closes) {
            auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
            if (!s) return;
            beginChange("Draw line");
            const std::string name = s->addLine(mm(a.X()), mm(a.Y()), mm(b.X()), mm(b.Y()));
            doc_.recompute();
            s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
            int refused = 0;
            auto add = [&](CType t, std::vector<std::string> refs) {
              doc::SketchConstraint c;
              c.type = t;
              c.refs = std::move(refs);
              std::string err;
              if (s->addConstraint(c, {}, &err).empty()) ++refused;
            };
            if (continues && !chainLast_.empty() && s->entity(chainLast_)) add(CType::Coincident, {chainLast_ + ".P2", name + ".P1"});
            else if (!startRef.isEmpty()) add(CType::Coincident, {startRef.toStdString(), name + ".P1"});
            if (!continues) chainFirst_ = name;
            if (closes && !chainFirst_.empty() && s->entity(chainFirst_)) add(CType::Coincident, {name + ".P2", chainFirst_ + ".P1"});
            else if (!endRef.isEmpty()) add(CType::Coincident, {name + ".P2", endRef.toStdString()});
            // Exactly horizontal or vertical lines keep that direction.
            const double dx = b.X() - a.X(), dy = b.Y() - a.Y();
            if (std::abs(dy) < 1e-9 && std::abs(dx) > 1e-9) add(CType::Horizontal, {name});
            else if (std::abs(dx) < 1e-9 && std::abs(dy) > 1e-9) add(CType::Vertical, {name});
            chainLast_ = name;
            if (closes || (continues && !endRef.isEmpty())) chainFirst_.clear(), chainLast_.clear();
            recomputeAndRefresh();
            if (refused > 0)
              statusBar()->showMessage(QString("Line %1 drawn; %2 automatic constraint(s) were not added because the sketch "
                                               "already fixes that")
                                         .arg(QString::fromStdString(name))
                                         .arg(refused),
                                       6000);
          });
  connect(sketch_, &SketchMode::arcDrawn, this,
          [this](const gp_Pnt2d& c, double r, double a1, double a2, const QString& startRef, const QString& endRef) {
            auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
            if (!s) return;
            beginChange("Draw arc");
            const std::string name = s->addArc(mm(c.X()), mm(c.Y()), mm(r), deg(a1), deg(a2));
            doc_.recompute();
            s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
            auto add = [&](const std::string& a, const std::string& b) {
              doc::SketchConstraint k;
              k.type = CType::Coincident;
              k.refs = {a, b};
              std::string err;
              s->addConstraint(k, {}, &err);
            };
            if (!startRef.isEmpty()) add(name + ".P1", startRef.toStdString());
            if (!endRef.isEmpty()) add(name + ".P2", endRef.toStdString());
            chainFirst_.clear();
            chainLast_.clear();
            recomputeAndRefresh();
          });
  connect(sketch_, &SketchMode::toolChanged, this, [this](SketchMode::Tool) {
    chainFirst_.clear();
    chainLast_.clear();
  });
}

std::string MainWindow::applySketchConstraint(doc::SketchConstraint::Type type, std::string* error) {
  auto fail = [&](const QString& why) {
    if (error) *error = why.toStdString();
    statusBar()->showMessage(why, 8000);
    return std::string();
  };
  auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
  if (!inSketch() || !s) return fail("Open a sketch first");
  std::vector<std::string> sel;
  for (const auto& r : sketchEdit_->selection())
    if (kindOf(*s, r) != RefKind::None) sel.push_back(r);
  std::vector<std::string> pts, lines, rounds;
  for (const auto& r : sel) {
    switch (kindOf(*s, r)) {
    case RefKind::Point: pts.push_back(r); break;
    case RefKind::Line: lines.push_back(r); break;
    case RefKind::Round: rounds.push_back(r); break;
    case RefKind::None: break;
    }
  }
  // The constraints to add (several for e.g. "horizontal" on three lines).
  std::vector<doc::SketchConstraint> list;
  auto make = [&](CType t, std::vector<std::string> refs) {
    doc::SketchConstraint c;
    c.type = t;
    c.refs = std::move(refs);
    list.push_back(std::move(c));
  };
  const size_t n = sel.size();
  QString need;
  switch (type) {
  case CType::Coincident:
  case CType::PointOnCurve:
    if (pts.size() == 2 && n == 2) make(CType::Coincident, pts);
    else if (pts.size() == 1 && n == 2) make(CType::PointOnCurve, {pts[0], lines.empty() ? rounds[0] : lines[0]});
    else need = "Select two points, or a point and a line / arc / circle";
    break;
  case CType::Horizontal:
  case CType::Vertical:
    if (!lines.empty() && pts.empty() && rounds.empty())
      for (const auto& l : lines) make(type, {l});
    else if (pts.size() == 2 && n == 2) make(type, pts);
    else need = "Select one or more lines, or two points";
    break;
  case CType::Parallel:
  case CType::Perpendicular:
    if (lines.size() == 2 && n == 2) make(type, lines);
    else need = "Select two lines";
    break;
  case CType::Equal:
    if (lines.size() >= 2 && n == lines.size())
      for (size_t i = 1; i < lines.size(); ++i) make(type, {lines[0], lines[i]});
    else if (rounds.size() >= 2 && n == rounds.size())
      for (size_t i = 1; i < rounds.size(); ++i) make(type, {rounds[0], rounds[i]});
    else need = "Select two or more lines, or two or more circles / arcs";
    break;
  case CType::Tangent:
    if (n == 2 && lines.size() == 1 && rounds.size() == 1) make(type, {lines[0], rounds[0]});
    else if (n == 2 && rounds.size() == 2) make(type, rounds);
    else need = "Select a line and an arc / circle, or two arcs / circles";
    break;
  case CType::Midpoint:
    if (n == 2 && pts.size() == 1 && lines.size() == 1) make(type, {pts[0], lines[0]});
    else need = "Select a point and a line";
    break;
  case CType::Concentric:
    if (n == 2 && rounds.size() == 2) make(type, rounds);
    else need = "Select two circles / arcs";
    break;
  case CType::Fix:
    if (!pts.empty() && n == pts.size())
      for (const auto& p : pts) make(type, {p});
    else need = "Select one or more points";
    break;
  case CType::HDistance:
  case CType::VDistance:
    if (n == 2 && pts.size() == 2) make(type, pts);
    else if (n == 1 && lines.size() == 1) make(type, lines);
    else need = "Select two points or a line";
    break;
  case CType::Distance:
  case CType::Radius:
  case CType::Diameter:
  case CType::Angle:
    // "Dimension": the type follows from the selection.
    if (n == 1 && lines.size() == 1) make(CType::Distance, lines);
    else if (n == 1 && rounds.size() == 1) {
      doc::SketchCurve2D c;
      s->curveAt(rounds[0], c);
      make(c.type == doc::SketchCurve2D::Type::Circle ? CType::Diameter : CType::Radius, rounds);
    } else if (n == 2 && pts.size() == 2) make(CType::Distance, pts);
    else if (n == 2 && pts.size() == 1 && lines.size() == 1) make(CType::Distance, {pts[0], lines[0]});
    else if (n == 2 && lines.size() == 2) {
      doc::SketchCurve2D c1, c2;
      s->curveAt(lines[0], c1);
      s->curveAt(lines[1], c2);
      const gp_Vec2d u(c1.a, c1.b), v(c2.a, c2.b);
      const bool parallel = u.Magnitude() > 1e-9 && v.Magnitude() > 1e-9 && std::abs(u.Crossed(v)) < 1e-6 * u.Magnitude() * v.Magnitude();
      make(parallel ? CType::Distance : CType::Angle, lines);
    } else need = "Select a line, a circle / arc, two points, a point and a line, or two lines";
    break;
  }
  if (list.empty()) return fail(need);

  beginChange(QString("Add %1").arg(doc::toString(list.front().type)));
  std::string last, err;
  int added = 0;
  for (auto& c : list) {
    s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
    const std::string name = s->addConstraint(c, {}, &err);
    if (name.empty()) continue;
    last = name;
    ++added;
  }
  if (added == 0) {
    undo_.dropLast();
    updateTitle();
    commands_->refreshStates();
    return fail(QString::fromStdString(err.empty() ? "The constraint could not be added" : err));
  }
  recomputeAndRefresh();
  sketchEdit_->select(last);
  if (!err.empty())
    statusBar()->showMessage(QString("%1 of %2 constraints added: %3").arg(added).arg(list.size()).arg(QString::fromStdString(err)), 8000);
  else statusBar()->showMessage(QString("Added %1").arg(QString::fromStdString(last)), 4000);
  if (s->constraint(last) && s->constraint(last)->isDimension()) sketchEdit_->openDimensionEditor(last);
  return last;
}

bool MainWindow::toggleConstruction() {
  auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
  if (!inSketch() || !s) return false;
  std::vector<std::string> names;
  for (const auto& r : sketchEdit_->selection()) {
    const std::string e = doc::SketchFeature::entityOf(r);
    if (s->entity(e) && std::find(names.begin(), names.end(), e) == names.end()) names.push_back(e);
  }
  if (names.empty()) {
    statusBar()->showMessage("Select the shapes to turn into construction geometry (or back)", 6000);
    return false;
  }
  const bool on = !s->entity(names.front())->construction;
  beginChange(on ? "Make construction" : "Make normal geometry");
  for (const auto& e : names) static_cast<doc::SketchFeature*>(doc_.feature(sketchId_))->setConstruction(e, on);
  recomputeAndRefresh();
  return true;
}

void MainWindow::registerSketchCommands() {
  auto& c = *commands_;
  auto addCmd = [&](const char* id, const char* text, const char* desc, const char* key, const char* icon, std::function<void()> run) {
    CommandDef d{id, text, desc, "Sketch", QKeySequence(QString(key)), icon, false, std::move(run)};
    d.enabled = [this] { return inSketch(); };
    c.add(std::move(d));
  };
  addCmd("sketch.construction", "Construction", "Turn the selected shapes into construction geometry (dashed, never a profile) or back",
         "X", "sketch-construction", [this] { toggleConstruction(); });
  addCmd("sketch.dimension", "Dimension",
         "Add a driving dimension for the selection: line length, circle diameter, arc radius, distance between points, "
         "point to line, two lines (distance or angle). Type the value or an expression.",
         "D", "constraint-dimension", [this] { applySketchConstraint(CType::Distance); });
  const struct { const char* id; const char* text; const char* key; const char* icon; CType t; const char* desc; } rules[] = {
    {"sketch.coincident", "Coincident", "", "constraint-coincident", CType::Coincident,
     "Join two points, or put a point on a line / arc / circle"},
    {"sketch.horizontal", "Horizontal", "H", "constraint-horizontal", CType::Horizontal, "Make the selected lines (or two points) horizontal"},
    {"sketch.vertical", "Vertical", "V", "constraint-vertical", CType::Vertical, "Make the selected lines (or two points) vertical"},
    {"sketch.parallel", "Parallel", "", "constraint-parallel", CType::Parallel, "Make two lines parallel"},
    {"sketch.perpendicular", "Perpendicular", "", "constraint-perpendicular", CType::Perpendicular, "Make two lines perpendicular"},
    {"sketch.equal", "Equal", "=", "constraint-equal", CType::Equal, "Give lines the same length, or circles / arcs the same radius"},
    {"sketch.tangent", "Tangent", "T", "constraint-tangent", CType::Tangent, "Make a line and an arc (or two arcs) touch smoothly"},
    {"sketch.midpoint", "Midpoint", "", "constraint-midpoint", CType::Midpoint, "Put a point in the middle of a line"},
    {"sketch.concentric", "Concentric", "", "constraint-concentric", CType::Concentric, "Give two circles / arcs the same centre"},
    {"sketch.fix", "Fix", "", "constraint-fix", CType::Fix, "Pin the selected points where they are"},
    {"sketch.hdistance", "Horizontal Distance", "", "constraint-dimension", CType::HDistance,
     "Dimension the horizontal distance between two points (or of a line)"},
    {"sketch.vdistance", "Vertical Distance", "", "constraint-dimension", CType::VDistance,
     "Dimension the vertical distance between two points (or of a line)"},
  };
  for (const auto& r : rules) {
    const CType t = r.t;
    addCmd(r.id, r.text, r.desc, r.key, r.icon, [this, t] { applySketchConstraint(t); });
  }
}

void MainWindow::buildSketchConstraintBar(QToolBar* bar) {
  for (const char* id : {"sketch.dimension", "sketch.coincident", "sketch.horizontal", "sketch.vertical", "sketch.parallel",
                         "sketch.perpendicular", "sketch.equal", "sketch.tangent", "sketch.midpoint", "sketch.concentric",
                         "sketch.fix", "sketch.construction"}) {
    QAction* a = commands_->action(id);
    bar->addAction(a);
  }
  dofLabel_ = new QLabel;
  dofLabel_->setObjectName("sketchDof");
  dofLabel_->setTextFormat(Qt::RichText);
  bar->addWidget(dofLabel_);
}

} // namespace hcad::app
