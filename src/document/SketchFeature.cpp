// Sketch feature: entities, constraints, constraint solving and profiles.
#include "document/Features.h"
#include "core/ConstraintSolver.h"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRep_Builder.hxx>
#include <ElSLib.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Circ.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>

namespace hcad::doc {

namespace {

constexpr double kDeg = M_PI / 180.0;
constexpr double kJoinTol = 1e-5; // mm: line / arc ends closer than this meet

using X = std::vector<double>;

// A parameter as seen by the solver: a variable (index into x) or a constant.
struct Slot {
  int idx = -1;
  double c = 0;
  double operator()(const X& x) const { return idx >= 0 ? x[static_cast<size_t>(idx)] : c; }
};

using PointFn = std::function<gp_Pnt2d(const X&)>;
using ScalarFn = std::function<double(const X&)>;

struct CurveFn {
  SketchCurve2D::Type type = SketchCurve2D::Type::Line;
  PointFn a, b; // line
  PointFn c;    // circle / arc centre
  ScalarFn r;
  ScalarFn a1, a2; // arc angles, degrees
};

struct Vec {
  double x, y;
};
Vec sub(const gp_Pnt2d& a, const gp_Pnt2d& b) { return {a.X() - b.X(), a.Y() - b.Y()}; }
double len(Vec v) { return std::hypot(v.x, v.y); }
double cross(Vec a, Vec b) { return a.x * b.y - a.y * b.x; }
double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y; }
Vec unit(Vec v) {
  const double l = len(v);
  return l > 1e-12 ? Vec{v.x / l, v.y / l} : Vec{0, 0};
}
// Signed distance of p from the line a->b (positive on the left).
double signedDist(const gp_Pnt2d& p, const gp_Pnt2d& a, const gp_Pnt2d& b) {
  const Vec u = unit(sub(b, a));
  return cross(u, sub(p, a));
}

std::string splitEntity(const std::string& ref, std::string& part) {
  const auto dot = ref.find('.');
  if (dot == std::string::npos) {
    part.clear();
    return ref;
  }
  part = ref.substr(dot + 1);
  return ref.substr(0, dot);
}

// Index from "P3" / "S12" (prefix letter + number); 0 if not matching.
int partIndex(const std::string& part, char prefix) {
  if (part.size() < 2 || part[0] != prefix) return 0;
  for (size_t i = 1; i < part.size(); ++i)
    if (!std::isdigit(static_cast<unsigned char>(part[i]))) return 0;
  return std::atoi(part.c_str() + 1);
}

// Compiles point and curve references of a sketch into functions of the
// solver variables.
class Model {
public:
  Model(const SketchFeature& s, std::function<Slot(const std::string&)> slot) : s_(s), slot_(std::move(slot)) {}

  bool point(const std::string& ref, PointFn& out) const {
    if (ref == "O") {
      out = [](const X&) { return gp_Pnt2d(0, 0); };
      return true;
    }
    std::string part;
    const std::string name = splitEntity(ref, part);
    const SketchEntity* e = s_.entity(name);
    if (!e || part.empty()) return false;
    const std::string& n = e->name;
    using K = SketchEntity::Kind;
    switch (e->kind) {
    case K::Rectangle: {
      const Slot x = slot_(n + ".X"), y = slot_(n + ".Y"), w = slot_(n + ".W"), h = slot_(n + ".H");
      if (part == "M") { out = [=](const X& v) { return gp_Pnt2d(x(v) + w(v) / 2, y(v) + h(v) / 2); }; return true; }
      const int i = partIndex(part, 'P');
      if (i < 1 || i > 4) return false;
      const double fx = (i == 2 || i == 3) ? 1 : 0, fy = (i >= 3) ? 1 : 0;
      out = [=](const X& v) { return gp_Pnt2d(x(v) + fx * w(v), y(v) + fy * h(v)); };
      return true;
    }
    case K::Circle: {
      if (part != "C") return false;
      const Slot x = slot_(n + ".X"), y = slot_(n + ".Y");
      out = [=](const X& v) { return gp_Pnt2d(x(v), y(v)); };
      return true;
    }
    case K::Polygon: {
      const int i = partIndex(part, 'P');
      if (i < 1 || i > e->corners) return false;
      const Slot x = slot_(n + ".X" + std::to_string(i)), y = slot_(n + ".Y" + std::to_string(i));
      out = [=](const X& v) { return gp_Pnt2d(x(v), y(v)); };
      return true;
    }
    case K::Line: {
      const int i = partIndex(part, 'P');
      if (i < 1 || i > 2) return false;
      const Slot x = slot_(n + ".X" + std::to_string(i)), y = slot_(n + ".Y" + std::to_string(i));
      out = [=](const X& v) { return gp_Pnt2d(x(v), y(v)); };
      return true;
    }
    case K::Arc: {
      const Slot x = slot_(n + ".X"), y = slot_(n + ".Y");
      if (part == "C") { out = [=](const X& v) { return gp_Pnt2d(x(v), y(v)); }; return true; }
      const int i = partIndex(part, 'P');
      if (i < 1 || i > 2) return false;
      const Slot r = slot_(n + ".R"), a = slot_(n + (i == 1 ? ".A1" : ".A2"));
      out = [=](const X& v) {
        const double t = a(v) * kDeg;
        return gp_Pnt2d(x(v) + r(v) * std::cos(t), y(v) + r(v) * std::sin(t));
      };
      return true;
    }
    }
    return false;
  }

  bool curve(const std::string& ref, CurveFn& out) const {
    std::string part;
    const std::string name = splitEntity(ref, part);
    const SketchEntity* e = s_.entity(name);
    if (!e) return false;
    using K = SketchEntity::Kind;
    using T = SketchCurve2D::Type;
    const std::string& n = e->name;
    if (e->kind == K::Rectangle || e->kind == K::Polygon) {
      const int count = e->kind == K::Rectangle ? 4 : e->corners;
      const int i = partIndex(part, 'S');
      if (i < 1 || i > count) return false;
      out.type = T::Line;
      return point(n + ".P" + std::to_string(i), out.a) && point(n + ".P" + std::to_string(i % count + 1), out.b);
    }
    if (!part.empty()) return false;
    if (e->kind == K::Line) {
      out.type = T::Line;
      return point(n + ".P1", out.a) && point(n + ".P2", out.b);
    }
    if (e->kind == K::Circle) {
      out.type = T::Circle;
      const Slot d = slot_(n + ".D");
      out.r = [=](const X& v) { return d(v) / 2; };
      return point(n + ".C", out.c);
    }
    if (e->kind == K::Arc) {
      out.type = T::Arc;
      const Slot r = slot_(n + ".R"), a1 = slot_(n + ".A1"), a2 = slot_(n + ".A2");
      out.r = [=](const X& v) { return r(v); };
      out.a1 = [=](const X& v) { return a1(v); };
      out.a2 = [=](const X& v) { return a2(v); };
      if (!point(n + ".C", out.c) || !point(n + ".P1", out.a) || !point(n + ".P2", out.b)) return false;
      return true;
    }
    return false;
  }

  // Equations of one constraint. `d` is the dimension value (constant).
  // Returns error text.
  std::string equations(const SketchConstraint& k, double d, std::vector<ScalarFn>& out) const {
    using T = SketchConstraint::Type;
    using CT = SketchCurve2D::Type;
    const auto& r = k.refs;
    auto need = [&](size_t n) { return r.size() == n; };
    auto bad = [&] { return "Constraint " + k.name + " refers to geometry that no longer exists or does not fit"; };
    PointFn p, q;
    CurveFn c1, c2;
    const double s = k.sign;
    auto isLine = [](const CurveFn& c) { return c.type == CT::Line; };
    switch (k.type) {
    case T::Coincident:
    case T::Concentric: {
      if (!need(2)) return bad();
      if (k.type == T::Concentric) {
        if (!curve(r[0], c1) || !curve(r[1], c2) || isLine(c1) || isLine(c2)) return bad();
        p = c1.c;
        q = c2.c;
      } else if (!point(r[0], p) || !point(r[1], q)) {
        return bad();
      }
      out.push_back([=](const X& x) { return p(x).X() - q(x).X(); });
      out.push_back([=](const X& x) { return p(x).Y() - q(x).Y(); });
      return {};
    }
    case T::Horizontal:
    case T::Vertical: {
      const bool hor = k.type == T::Horizontal;
      if (need(1)) {
        if (!curve(r[0], c1) || !isLine(c1)) return bad();
        p = c1.a;
        q = c1.b;
      } else if (!need(2) || !point(r[0], p) || !point(r[1], q)) {
        return bad();
      }
      out.push_back([=](const X& x) { return hor ? p(x).Y() - q(x).Y() : p(x).X() - q(x).X(); });
      return {};
    }
    case T::Parallel:
    case T::Perpendicular: {
      if (!need(2) || !curve(r[0], c1) || !curve(r[1], c2) || !isLine(c1) || !isLine(c2)) return bad();
      const bool par = k.type == T::Parallel;
      out.push_back([=](const X& x) {
        const Vec u1 = unit(sub(c1.b(x), c1.a(x))), u2 = unit(sub(c2.b(x), c2.a(x)));
        return par ? cross(u1, u2) : dot(u1, u2);
      });
      return {};
    }
    case T::Equal: {
      if (!need(2) || !curve(r[0], c1) || !curve(r[1], c2)) return bad();
      if (isLine(c1) != isLine(c2)) return "Equal needs two lines or two circles / arcs";
      if (isLine(c1))
        out.push_back([=](const X& x) { return len(sub(c1.b(x), c1.a(x))) - len(sub(c2.b(x), c2.a(x))); });
      else
        out.push_back([=](const X& x) { return c1.r(x) - c2.r(x); });
      return {};
    }
    case T::Tangent: {
      if ((!need(2) && !need(3)) || !curve(r[0], c1) || !curve(r[1], c2)) return bad();
      if (isLine(c1) && isLine(c2)) return "Tangent needs a circle or an arc";
      if (need(3)) {
        // Tangent where the two pieces meet (refs[2] = that end of the
        // second piece): the directions agree at the joint. This stays well
        // defined together with the Coincident constraint of the joint.
        if (!point(r[2], p) || isLine(c2)) return bad();
        if (isLine(c1)) {
          out.push_back([=](const X& x) { return dot(unit(sub(c1.b(x), c1.a(x))), unit(sub(p(x), c2.c(x)))); });
        } else {
          out.push_back([=](const X& x) { return cross(unit(sub(p(x), c1.c(x))), unit(sub(p(x), c2.c(x)))); });
        }
        return {};
      }
      if (isLine(c2)) std::swap(c1, c2);
      if (isLine(c1)) {
        out.push_back([=](const X& x) { return s * signedDist(c2.c(x), c1.a(x), c1.b(x)) - c2.r(x); });
      } else {
        out.push_back([=](const X& x) {
          const double dc = len(sub(c1.c(x), c2.c(x)));
          return s > 0 ? dc - (c1.r(x) + c2.r(x)) : dc - std::abs(c1.r(x) - c2.r(x));
        });
      }
      return {};
    }
    case T::PointOnCurve: {
      if (!need(2) || !point(r[0], p) || !curve(r[1], c1)) return bad();
      if (isLine(c1)) out.push_back([=](const X& x) { return signedDist(p(x), c1.a(x), c1.b(x)); });
      else out.push_back([=](const X& x) { return len(sub(p(x), c1.c(x))) - c1.r(x); });
      return {};
    }
    case T::Midpoint: {
      if (!need(2) || !point(r[0], p) || !curve(r[1], c1) || !isLine(c1)) return bad();
      out.push_back([=](const X& x) { return p(x).X() - (c1.a(x).X() + c1.b(x).X()) / 2; });
      out.push_back([=](const X& x) { return p(x).Y() - (c1.a(x).Y() + c1.b(x).Y()) / 2; });
      return {};
    }
    case T::Fix: {
      if (!need(1) || !point(r[0], p)) return bad();
      const double u = k.fixU, v = k.fixV;
      out.push_back([=](const X& x) { return p(x).X() - u; });
      out.push_back([=](const X& x) { return p(x).Y() - v; });
      return {};
    }
    case T::Distance: {
      if (need(1)) {
        if (!curve(r[0], c1) || !isLine(c1)) return bad();
        out.push_back([=](const X& x) { return len(sub(c1.b(x), c1.a(x))) - d; });
        return {};
      }
      if (!need(2)) return bad();
      if (point(r[0], p) && point(r[1], q)) {
        out.push_back([=](const X& x) { return len(sub(p(x), q(x))) - d; });
        return {};
      }
      if (point(r[0], p) && curve(r[1], c1) && isLine(c1)) {
        out.push_back([=](const X& x) { return s * signedDist(p(x), c1.a(x), c1.b(x)) - d; });
        return {};
      }
      if (curve(r[0], c1) && curve(r[1], c2) && isLine(c1) && isLine(c2)) {
        out.push_back([=](const X& x) { return s * signedDist(c1.a(x), c2.a(x), c2.b(x)) - d; });
        return {};
      }
      return bad();
    }
    case T::HDistance:
    case T::VDistance: {
      const bool hor = k.type == T::HDistance;
      if (need(1)) {
        if (!curve(r[0], c1) || !isLine(c1)) return bad();
        p = c1.a;
        q = c1.b;
      } else if (!need(2) || !point(r[0], p) || !point(r[1], q)) {
        return bad();
      }
      out.push_back([=](const X& x) { return s * (hor ? q(x).X() - p(x).X() : q(x).Y() - p(x).Y()) - d; });
      return {};
    }
    case T::Radius:
    case T::Diameter: {
      if (!need(1) || !curve(r[0], c1) || isLine(c1)) return bad();
      const double f = k.type == T::Diameter ? 2 : 1;
      out.push_back([=](const X& x) { return f * c1.r(x) - d; });
      return {};
    }
    case T::Angle: {
      if (!need(2) || !curve(r[0], c1) || !curve(r[1], c2) || !isLine(c1) || !isLine(c2)) return bad();
      const double a = s * d * kDeg, ca = std::cos(a), sa = std::sin(a);
      out.push_back([=](const X& x) {
        const Vec u1 = unit(sub(c1.b(x), c1.a(x))), u2 = unit(sub(c2.b(x), c2.a(x)));
        return cross(u1, u2) * ca - dot(u1, u2) * sa;
      });
      return {};
    }
    }
    return bad();
  }

private:
  const SketchFeature& s_;
  std::function<Slot(const std::string&)> slot_;
};

Model currentModel(const SketchFeature& s) {
  return Model(s, [&s](const std::string& key) { return Slot{-1, s.value(key)}; });
}

// Measured value and orientation of a dimension (or sign for tangents).
bool measureConstraint(const Model& m, const SketchConstraint& k, double& value, double& sign) {
  using T = SketchConstraint::Type;
  using CT = SketchCurve2D::Type;
  const X none;
  const auto& r = k.refs;
  PointFn p, q;
  CurveFn c1, c2;
  sign = 1;
  switch (k.type) {
  case T::Distance:
    if (r.size() == 1 && m.curve(r[0], c1) && c1.type == CT::Line) { value = len(sub(c1.b(none), c1.a(none))); return true; }
    if (r.size() != 2) return false;
    if (m.point(r[0], p) && m.point(r[1], q)) { value = len(sub(p(none), q(none))); return true; }
    if (m.point(r[0], p) && m.curve(r[1], c1) && c1.type == CT::Line) {
      const double sd = signedDist(p(none), c1.a(none), c1.b(none));
      sign = sd < 0 ? -1 : 1;
      value = std::abs(sd);
      return true;
    }
    if (m.curve(r[0], c1) && m.curve(r[1], c2) && c1.type == CT::Line && c2.type == CT::Line) {
      const double sd = signedDist(c1.a(none), c2.a(none), c2.b(none));
      sign = sd < 0 ? -1 : 1;
      value = std::abs(sd);
      return true;
    }
    return false;
  case T::HDistance:
  case T::VDistance: {
    const bool hor = k.type == T::HDistance;
    if (r.size() == 1 && m.curve(r[0], c1) && c1.type == CT::Line) { p = c1.a; q = c1.b; }
    else if (!(r.size() == 2 && m.point(r[0], p) && m.point(r[1], q))) return false;
    const double dv = hor ? q(none).X() - p(none).X() : q(none).Y() - p(none).Y();
    sign = dv < 0 ? -1 : 1;
    value = std::abs(dv);
    return true;
  }
  case T::Radius:
  case T::Diameter:
    if (r.size() != 1 || !m.curve(r[0], c1) || c1.type == CT::Line) return false;
    value = c1.r(none) * (k.type == T::Diameter ? 2 : 1);
    return true;
  case T::Angle: {
    if (r.size() != 2 || !m.curve(r[0], c1) || !m.curve(r[1], c2) || c1.type != CT::Line || c2.type != CT::Line) return false;
    const Vec u1 = unit(sub(c1.b(none), c1.a(none))), u2 = unit(sub(c2.b(none), c2.a(none)));
    const double th = std::atan2(cross(u1, u2), dot(u1, u2));
    sign = th < 0 ? -1 : 1;
    value = std::abs(th) / kDeg;
    return true;
  }
  case T::Tangent: {
    if ((r.size() != 2 && r.size() != 3) || !m.curve(r[0], c1) || !m.curve(r[1], c2)) return false;
    if (r.size() == 3) {
      value = 0;
      return m.point(r[2], p);
    }
    if (c2.type == CT::Line) std::swap(c1, c2);
    if (c1.type == CT::Line) {
      if (c2.type == CT::Line) return false;
      sign = signedDist(c2.c(none), c1.a(none), c1.b(none)) < 0 ? -1 : 1;
    } else {
      const double dc = len(sub(c1.c(none), c2.c(none)));
      const double ext = std::abs(dc - (c1.r(none) + c2.r(none))), in = std::abs(dc - std::abs(c1.r(none) - c2.r(none)));
      sign = ext <= in ? 1 : -1;
    }
    value = 0;
    return true;
  }
  default:
    value = 0;
    return true;
  }
}

ParamKind dimensionKind(SketchConstraint::Type t) {
  return t == SketchConstraint::Type::Angle ? ParamKind::Angle : ParamKind::Length;
}

std::string dimensionLabel(const SketchConstraint& c) {
  std::string what;
  for (size_t i = 0; i < c.refs.size(); ++i) what += (i ? ", " : "") + c.refs[i];
  return std::string(toString(c.type)) + " " + what;
}

} // namespace

// ---------------------------------------------------------------- names
const char* toString(SketchEntity::Kind k) {
  switch (k) {
  case SketchEntity::Kind::Rectangle: return "Rectangle";
  case SketchEntity::Kind::Circle: return "Circle";
  case SketchEntity::Kind::Polygon: return "Polygon";
  case SketchEntity::Kind::Line: return "Line";
  case SketchEntity::Kind::Arc: return "Arc";
  }
  return "Rectangle";
}

const char* toString(SketchConstraint::Type t) {
  using T = SketchConstraint::Type;
  switch (t) {
  case T::Coincident: return "Coincident";
  case T::Horizontal: return "Horizontal";
  case T::Vertical: return "Vertical";
  case T::Parallel: return "Parallel";
  case T::Perpendicular: return "Perpendicular";
  case T::Equal: return "Equal";
  case T::Tangent: return "Tangent";
  case T::PointOnCurve: return "Point On Curve";
  case T::Midpoint: return "Midpoint";
  case T::Concentric: return "Concentric";
  case T::Fix: return "Fix";
  case T::Distance: return "Distance";
  case T::HDistance: return "Horizontal Distance";
  case T::VDistance: return "Vertical Distance";
  case T::Radius: return "Radius";
  case T::Diameter: return "Diameter";
  case T::Angle: return "Angle";
  }
  return "Coincident";
}

bool sketchConstraintTypeFromString(const std::string& s, SketchConstraint::Type& out) {
  for (int i = 0; i <= static_cast<int>(SketchConstraint::Type::Angle); ++i) {
    const auto t = static_cast<SketchConstraint::Type>(i);
    if (s == toString(t)) {
      out = t;
      return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------- basics
SketchFeature::SketchFeature(std::string id, kernel::SketchPlane p, std::string offset)
  : Feature(std::move(id), "Sketch"), plane(p) {
  addParam("Offset", "Plane offset", ParamKind::Length, std::move(offset));
}

std::string SketchFeature::summary() const {
  const std::string where = onFace() ? "a face of " + faceFeature
                            : onPlaneFeature() ? planeFeature
                                               : std::string(kernel::toString(plane));
  std::string s = "Sketch on " + where + ", " + std::to_string(entities_.size()) + " element(s)";
  if (!constraints_.empty()) {
    s += ", " + std::to_string(constraints_.size()) + " constraint(s), ";
    if (solveInfo_.state == SketchSolveInfo::State::Full) s += "fully constrained";
    else if (solveInfo_.state == SketchSolveInfo::State::Over) s += "over-constrained";
    else s += std::to_string(solveInfo_.dof) + " DOF";
  }
  return s;
}

std::vector<std::string> SketchFeature::dependencies() const {
  if (onFace()) return {faceFeature};
  if (onPlaneFeature()) return {planeFeature};
  return {};
}

gp_Ax3 SketchFeature::frame() const {
  if (!onFace() && !onPlaneFeature()) return kernel::sketchFrame(plane, value("Offset"));
  gp_Ax3 f = faceFrame_;
  f.Translate(gp_Vec(f.Direction()) * value("Offset"));
  return f;
}

std::string SketchFeature::freeName(char prefix) const {
  for (int i = 1;; ++i) {
    std::string n = std::string(1, prefix) + std::to_string(i);
    bool used = false;
    for (const auto& e : entities_) used = used || e.name == n;
    if (!used) return n;
  }
}

std::string SketchFeature::freeConstraintName(char prefix) const {
  for (int i = 1;; ++i) {
    std::string n = std::string(1, prefix) + std::to_string(i);
    bool used = param(n) != nullptr;
    for (const auto& c : constraints_) used = used || c.name == n;
    if (!used) return n;
  }
}

SketchEntity* SketchFeature::entity(const std::string& name) {
  for (auto& e : entities_)
    if (e.name == name) return &e;
  return nullptr;
}
const SketchEntity* SketchFeature::entity(const std::string& name) const {
  for (const auto& e : entities_)
    if (e.name == name) return &e;
  return nullptr;
}

void SketchFeature::addEntityRaw(SketchEntity e) {
  const std::string& n = e.name;
  switch (e.kind) {
  case SketchEntity::Kind::Rectangle:
    addParam(n + ".X", n + " corner X", ParamKind::Length, "0 mm");
    addParam(n + ".Y", n + " corner Y", ParamKind::Length, "0 mm");
    addParam(n + ".W", n + " width", ParamKind::Length, "10 mm");
    addParam(n + ".H", n + " height", ParamKind::Length, "10 mm");
    break;
  case SketchEntity::Kind::Circle:
    addParam(n + ".X", n + " centre X", ParamKind::Length, "0 mm");
    addParam(n + ".Y", n + " centre Y", ParamKind::Length, "0 mm");
    addParam(n + ".D", n + " diameter", ParamKind::Length, "10 mm");
    break;
  case SketchEntity::Kind::Polygon:
    for (int i = 1; i <= e.corners; ++i) {
      addParam(n + ".X" + std::to_string(i), n + " corner " + std::to_string(i) + " X", ParamKind::Length, "0 mm");
      addParam(n + ".Y" + std::to_string(i), n + " corner " + std::to_string(i) + " Y", ParamKind::Length, "0 mm");
    }
    break;
  case SketchEntity::Kind::Line:
    addParam(n + ".X1", n + " start X", ParamKind::Length, "0 mm");
    addParam(n + ".Y1", n + " start Y", ParamKind::Length, "0 mm");
    addParam(n + ".X2", n + " end X", ParamKind::Length, "10 mm");
    addParam(n + ".Y2", n + " end Y", ParamKind::Length, "0 mm");
    break;
  case SketchEntity::Kind::Arc:
    addParam(n + ".X", n + " centre X", ParamKind::Length, "0 mm");
    addParam(n + ".Y", n + " centre Y", ParamKind::Length, "0 mm");
    addParam(n + ".R", n + " radius", ParamKind::Length, "10 mm");
    addParam(n + ".A1", n + " start angle", ParamKind::Angle, "0 deg");
    addParam(n + ".A2", n + " end angle", ParamKind::Angle, "90 deg");
    break;
  }
  entities_.push_back(std::move(e));
}

std::string SketchFeature::addRectangle(std::string x, std::string y, std::string w, std::string h) {
  const std::string n = freeName('R');
  addEntityRaw({SketchEntity::Kind::Rectangle, n, 0, false});
  param(n + ".X")->expression = std::move(x);
  param(n + ".Y")->expression = std::move(y);
  param(n + ".W")->expression = std::move(w);
  param(n + ".H")->expression = std::move(h);
  return n;
}

std::string SketchFeature::addCircle(std::string cx, std::string cy, std::string d) {
  const std::string n = freeName('C');
  addEntityRaw({SketchEntity::Kind::Circle, n, 0, false});
  param(n + ".X")->expression = std::move(cx);
  param(n + ".Y")->expression = std::move(cy);
  param(n + ".D")->expression = std::move(d);
  return n;
}

std::string SketchFeature::addPolygon(const std::vector<std::pair<std::string, std::string>>& corners) {
  const std::string n = freeName('P');
  addEntityRaw({SketchEntity::Kind::Polygon, n, static_cast<int>(corners.size()), false});
  for (size_t i = 0; i < corners.size(); ++i) {
    param(n + ".X" + std::to_string(i + 1))->expression = corners[i].first;
    param(n + ".Y" + std::to_string(i + 1))->expression = corners[i].second;
  }
  return n;
}

std::string SketchFeature::addLine(std::string x1, std::string y1, std::string x2, std::string y2, bool construction) {
  const std::string n = freeName('L');
  addEntityRaw({SketchEntity::Kind::Line, n, 0, construction});
  param(n + ".X1")->expression = std::move(x1);
  param(n + ".Y1")->expression = std::move(y1);
  param(n + ".X2")->expression = std::move(x2);
  param(n + ".Y2")->expression = std::move(y2);
  return n;
}

std::string SketchFeature::addArc(std::string cx, std::string cy, std::string r, std::string a1, std::string a2, bool construction) {
  const std::string n = freeName('A');
  addEntityRaw({SketchEntity::Kind::Arc, n, 0, construction});
  param(n + ".X")->expression = std::move(cx);
  param(n + ".Y")->expression = std::move(cy);
  param(n + ".R")->expression = std::move(r);
  param(n + ".A1")->expression = std::move(a1);
  param(n + ".A2")->expression = std::move(a2);
  return n;
}

bool SketchFeature::setConstruction(const std::string& name, bool on) {
  auto* e = entity(name);
  if (!e) return false;
  e->construction = on;
  return true;
}

std::string SketchFeature::entityOf(const std::string& ref) {
  if (ref == "O") return {};
  std::string part;
  return splitEntity(ref, part);
}

bool SketchFeature::removeEntity(const std::string& name) {
  auto it = std::find_if(entities_.begin(), entities_.end(), [&](const SketchEntity& e) { return e.name == name; });
  if (it == entities_.end()) return false;
  entities_.erase(it);
  const std::string prefix = name + ".";
  params_.erase(std::remove_if(params_.begin(), params_.end(),
                               [&](const FeatureParam& p) { return p.key.rfind(prefix, 0) == 0; }),
                params_.end());
  for (auto k = locked.begin(); k != locked.end();) k = k->rfind(prefix, 0) == 0 ? locked.erase(k) : std::next(k);
  std::vector<std::string> drop;
  for (const auto& c : constraints_)
    for (const auto& r : c.refs)
      if (entityOf(r) == name) {
        drop.push_back(c.name);
        break;
      }
  for (const auto& d : drop) removeConstraint(d);
  return true;
}

std::vector<std::string> SketchFeature::keysOfEntity(const std::string& name) const {
  const SketchEntity* e = entity(name);
  if (!e) return {};
  const std::string& n = e->name;
  switch (e->kind) {
  case SketchEntity::Kind::Rectangle: return {n + ".X", n + ".Y", n + ".W", n + ".H"};
  case SketchEntity::Kind::Circle: return {n + ".X", n + ".Y", n + ".D"};
  case SketchEntity::Kind::Polygon: {
    std::vector<std::string> k;
    for (int i = 1; i <= e->corners; ++i) {
      k.push_back(n + ".X" + std::to_string(i));
      k.push_back(n + ".Y" + std::to_string(i));
    }
    return k;
  }
  case SketchEntity::Kind::Line: return {n + ".X1", n + ".Y1", n + ".X2", n + ".Y2"};
  case SketchEntity::Kind::Arc: return {n + ".X", n + ".Y", n + ".R", n + ".A1", n + ".A2"};
  }
  return {};
}

std::vector<std::string> SketchFeature::keysOfPoint(const std::string& ref) const {
  std::string part;
  const std::string name = splitEntity(ref, part);
  const SketchEntity* e = entity(name);
  if (!e) return {};
  const std::string& n = e->name;
  using K = SketchEntity::Kind;
  switch (e->kind) {
  case K::Rectangle: return {n + ".X", n + ".Y", n + ".W", n + ".H"};
  case K::Circle: return part == "C" ? std::vector<std::string>{n + ".X", n + ".Y"} : std::vector<std::string>{};
  case K::Polygon:
  case K::Line: {
    const int i = partIndex(part, 'P');
    if (i < 1) return {};
    return {n + ".X" + std::to_string(i), n + ".Y" + std::to_string(i)};
  }
  case K::Arc:
    if (part == "C") return {n + ".X", n + ".Y"};
    if (part == "P1") return {n + ".R", n + ".A1"};
    if (part == "P2") return {n + ".R", n + ".A2"};
    return {};
  }
  return {};
}

std::vector<std::string> SketchFeature::pointRefs() const {
  std::vector<std::string> out{"O"};
  for (const auto& e : entities_) {
    const std::string& n = e.name;
    switch (e.kind) {
    case SketchEntity::Kind::Rectangle:
      for (int i = 1; i <= 4; ++i) out.push_back(n + ".P" + std::to_string(i));
      out.push_back(n + ".M");
      break;
    case SketchEntity::Kind::Circle: out.push_back(n + ".C"); break;
    case SketchEntity::Kind::Polygon:
      for (int i = 1; i <= e.corners; ++i) out.push_back(n + ".P" + std::to_string(i));
      break;
    case SketchEntity::Kind::Line:
      out.push_back(n + ".P1");
      out.push_back(n + ".P2");
      break;
    case SketchEntity::Kind::Arc:
      out.push_back(n + ".C");
      out.push_back(n + ".P1");
      out.push_back(n + ".P2");
      break;
    }
  }
  return out;
}

std::vector<std::string> SketchFeature::curveRefs() const {
  std::vector<std::string> out;
  for (const auto& e : entities_) {
    if (e.kind == SketchEntity::Kind::Rectangle || e.kind == SketchEntity::Kind::Polygon) {
      const int n = e.kind == SketchEntity::Kind::Rectangle ? 4 : e.corners;
      for (int i = 1; i <= n; ++i) out.push_back(e.name + ".S" + std::to_string(i));
    } else {
      out.push_back(e.name);
    }
  }
  return out;
}

bool SketchFeature::isPointRef(const std::string& ref) const {
  PointFn p;
  return currentModel(*this).point(ref, p);
}

bool SketchFeature::isCurveRef(const std::string& ref) const {
  CurveFn c;
  return currentModel(*this).curve(ref, c);
}

bool SketchFeature::pointAt(const std::string& ref, gp_Pnt2d& out) const {
  PointFn p;
  if (!currentModel(*this).point(ref, p)) return false;
  out = p(X{});
  return true;
}

bool SketchFeature::curveAt(const std::string& ref, SketchCurve2D& out) const {
  CurveFn c;
  if (!currentModel(*this).curve(ref, c)) return false;
  const X none;
  out.type = c.type;
  if (c.a) out.a = c.a(none);
  if (c.b) out.b = c.b(none);
  if (c.c) out.c = c.c(none);
  if (c.r) out.r = c.r(none);
  if (c.a1) out.a1 = c.a1(none);
  if (c.a2) out.a2 = c.a2(none);
  return true;
}

// ---------------------------------------------------------------- constraints
const SketchConstraint* SketchFeature::constraint(const std::string& name) const {
  for (const auto& c : constraints_)
    if (c.name == name) return &c;
  return nullptr;
}

void SketchFeature::addConstraintRaw(SketchConstraint c) {
  if (c.isDimension() && !param(c.name)) addParam(c.name, dimensionLabel(c), dimensionKind(c.type), "0 mm");
  constraints_.push_back(std::move(c));
}

bool SketchFeature::removeConstraint(const std::string& name) {
  auto it = std::find_if(constraints_.begin(), constraints_.end(), [&](const SketchConstraint& c) { return c.name == name; });
  if (it == constraints_.end()) return false;
  const bool dim = it->isDimension();
  constraints_.erase(it);
  if (dim)
    params_.erase(std::remove_if(params_.begin(), params_.end(), [&](const FeatureParam& p) { return p.key == name; }), params_.end());
  return true;
}

bool SketchFeature::measure(const SketchConstraint& c, double& out) const {
  double sign = 1;
  return measureConstraint(currentModel(*this), c, out, sign);
}

std::string SketchFeature::addConstraint(SketchConstraint c, const std::string& value, std::string* error) {
  auto fail = [&](const std::string& e) {
    if (error) *error = e;
    return std::string();
  };
  const Model now = currentModel(*this);
  if (c.type == SketchConstraint::Type::Tangent && c.refs.size() == 2) {
    // Pieces that meet at an end: tangent at that joint.
    SketchCurve2D a, b;
    if (curveAt(c.refs[0], a) && curveAt(c.refs[1], b)) {
      std::string first = c.refs[0], second = c.refs[1];
      if (b.type == SketchCurve2D::Type::Line) std::swap(first, second);
      SketchCurve2D cf, cs;
      curveAt(first, cf);
      curveAt(second, cs);
      if (cs.type == SketchCurve2D::Type::Arc) {
        const std::string ent = entityOf(second);
        for (const char* end : {"P1", "P2"}) {
          gp_Pnt2d pe;
          if (!pointAt(ent + "." + end, pe)) continue;
          const bool meets = cf.type == SketchCurve2D::Type::Line
                               ? (pe.Distance(cf.a) < kJoinTol || pe.Distance(cf.b) < kJoinTol)
                               : cf.type == SketchCurve2D::Type::Arc && (pe.Distance(cf.a) < kJoinTol || pe.Distance(cf.b) < kJoinTol);
          if (meets) {
            c.refs = {first, second, ent + "." + end};
            break;
          }
        }
      }
    }
  }
  double measured = 0, sign = 1;
  if (!measureConstraint(now, c, measured, sign)) return fail(std::string(toString(c.type)) + " does not fit the selected geometry");
  c.sign = sign;
  if (c.type == SketchConstraint::Type::Fix) {
    gp_Pnt2d p;
    if (c.refs.size() != 1 || !pointAt(c.refs[0], p)) return fail("Fix needs one point");
    c.fixU = p.X();
    c.fixV = p.Y();
  }
  c.name = freeConstraintName(c.isDimension() ? 'D' : 'K');
  {
    std::vector<ScalarFn> probe;
    if (auto err = now.equations(c, measured, probe); !err.empty()) return fail(err);
  }
  for (const auto& r : c.refs)
    if (!isPointRef(r) && !isCurveRef(r)) return fail("Unknown sketch reference " + r);
  if (c.isDimension()) {
    FeatureParam& p = addParam(c.name, dimensionLabel(c), dimensionKind(c.type), plainValue(measured, dimensionKind(c.type)));
    p.value = measured;
  }
  constraints_.push_back(c);
  // Refuse constraints that cannot be met or that are already implied.
  const std::string err = solve();
  const bool redundant = solveInfo_.state == SketchSolveInfo::State::Over;
  if (!err.empty() || redundant) {
    const std::string name = c.name;
    removeConstraint(name);
    solve();
    if (!err.empty()) return fail(std::string(toString(c.type)) + " conflicts with the existing constraints");
    return fail(std::string(toString(c.type)) + " is already given by the other constraints (it would over-constrain the sketch)");
  }
  if (c.isDimension() && !value.empty()) param(c.name)->expression = value;
  return c.name;
}

std::string SketchFeature::solve() {
  // Variables: plain values of the geometry that are not locked or held.
  std::vector<std::string> varKeys;
  std::map<std::string, int> index;
  for (const auto& e : entities_)
    for (const auto& k : keysOfEntity(e.name)) {
      const FeatureParam* p = param(k);
      if (!p || !isPlainValue(p->expression) || locked.count(k) || hold.count(k)) continue;
      index[k] = static_cast<int>(varKeys.size());
      varKeys.push_back(k);
    }
  X x(varKeys.size());
  for (size_t i = 0; i < varKeys.size(); ++i) x[i] = value(varKeys[i]);
  const Model model(*this, [this, &index](const std::string& key) {
    auto it = index.find(key);
    return it != index.end() ? Slot{it->second, 0} : Slot{-1, value(key)};
  });

  std::vector<core::SolverEquation> eqs;
  for (size_t ci = 0; ci < constraints_.size(); ++ci) {
    const auto& c = constraints_[ci];
    std::vector<ScalarFn> fs;
    const double d = c.isDimension() ? value(c.name) : 0;
    if (auto err = model.equations(c, d, fs); !err.empty()) return err;
    for (auto& f : fs) eqs.push_back({std::move(f), static_cast<int>(ci)});
  }

  solveInfo_ = SketchSolveInfo();
  core::SolverResult res;
  if (!eqs.empty()) {
    X trial = x;
    res = core::solveEquations(trial, eqs);
    if (!res.converged) {
      // Name the constraints that are not met.
      std::set<std::string> bad;
      for (const auto& e : eqs)
        if (std::abs(e.f(trial)) > 1e-6) bad.insert(constraints_[static_cast<size_t>(e.owner)].name);
      std::string list;
      for (const auto& b : bad) list += (list.empty() ? "" : ", ") + b;
      solveInfo_.state = SketchSolveInfo::State::Over;
      solveInfo_.message = "The sketch constraints cannot all be met" + (list.empty() ? std::string() : " (" + list + ")");
      return solveInfo_.message;
    }
    x = trial;
  } else {
    res = core::analyseEquations(x, eqs);
  }

  // Write the solved values back as plain values.
  for (size_t i = 0; i < varKeys.size(); ++i) {
    FeatureParam* p = param(varKeys[i]);
    if (std::abs(p->value - x[i]) <= 1e-9) continue;
    p->value = x[i];
    p->expression = plainValue(x[i], p->kind);
  }

  solveInfo_.dof = res.dof;
  if (!res.redundant.empty()) {
    std::set<std::string> names;
    for (int e : res.redundant) names.insert(constraints_[static_cast<size_t>(eqs[static_cast<size_t>(e)].owner)].name);
    std::string list;
    for (const auto& n : names) list += (list.empty() ? "" : ", ") + n;
    solveInfo_.state = SketchSolveInfo::State::Over;
    solveInfo_.message = "Over-constrained: " + list + " repeat what other constraints already say";
  } else {
    solveInfo_.state = res.dof == 0 ? SketchSolveInfo::State::Full : SketchSolveInfo::State::Under;
  }
  for (const auto& e : entities_)
    for (const auto& k : keysOfEntity(e.name))
      if (!index.count(k)) solveInfo_.determined.insert(k);
  for (size_t i = 0; i < varKeys.size(); ++i)
    if (i < res.determined.size() && res.determined[i]) solveInfo_.determined.insert(varKeys[i]);
  return {};
}

// ---------------------------------------------------------------- profiles
namespace {

struct ChainPiece {
  std::string name; // line / arc entity
  bool reversed = false;
};
struct Chains {
  std::vector<std::vector<ChainPiece>> loops, open;
  std::vector<std::string> branched; // entities in components with a branch
};

Chains findChains(const SketchFeature& s) {
  Chains out;
  struct Edge {
    std::string name;
    gp_Pnt2d a, b;
    int na = -1, nb = -1;
  };
  std::vector<Edge> edges;
  for (const auto& e : s.entities()) {
    if (e.construction) continue;
    if (e.kind != SketchEntity::Kind::Line && e.kind != SketchEntity::Kind::Arc) continue;
    Edge ed;
    ed.name = e.name;
    if (!s.pointAt(e.name + ".P1", ed.a) || !s.pointAt(e.name + ".P2", ed.b)) continue;
    edges.push_back(ed);
  }
  std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.name < b.name; });
  std::vector<gp_Pnt2d> nodes;
  auto node = [&](const gp_Pnt2d& p) {
    for (size_t i = 0; i < nodes.size(); ++i)
      if (nodes[i].Distance(p) <= kJoinTol) return static_cast<int>(i);
    nodes.push_back(p);
    return static_cast<int>(nodes.size() - 1);
  };
  for (auto& e : edges) {
    e.na = node(e.a);
    e.nb = node(e.b);
  }
  std::vector<std::vector<int>> at(nodes.size());
  for (size_t i = 0; i < edges.size(); ++i) {
    at[static_cast<size_t>(edges[i].na)].push_back(static_cast<int>(i));
    at[static_cast<size_t>(edges[i].nb)].push_back(static_cast<int>(i));
  }
  std::vector<bool> used(edges.size(), false);
  for (size_t start = 0; start < edges.size(); ++start) {
    if (used[start]) continue;
    // Component of this edge.
    std::vector<int> comp;
    std::vector<int> stack{static_cast<int>(start)};
    std::vector<bool> inComp(edges.size(), false);
    inComp[start] = true;
    while (!stack.empty()) {
      const int e = stack.back();
      stack.pop_back();
      comp.push_back(e);
      for (int n : {edges[static_cast<size_t>(e)].na, edges[static_cast<size_t>(e)].nb})
        for (int o : at[static_cast<size_t>(n)])
          if (!inComp[static_cast<size_t>(o)]) {
            inComp[static_cast<size_t>(o)] = true;
            stack.push_back(o);
          }
    }
    for (int e : comp) used[static_cast<size_t>(e)] = true;
    std::set<int> compNodes;
    for (int e : comp) {
      compNodes.insert(edges[static_cast<size_t>(e)].na);
      compNodes.insert(edges[static_cast<size_t>(e)].nb);
    }
    int maxDeg = 0, ends = 0;
    for (int n : compNodes) {
      const int d = static_cast<int>(at[static_cast<size_t>(n)].size());
      maxDeg = std::max(maxDeg, d);
      if (d == 1) ++ends;
    }
    if (maxDeg > 2) {
      for (int e : comp) out.branched.push_back(edges[static_cast<size_t>(e)].name);
      continue;
    }
    // Walk the chain: from an end node for an open chain, from the first
    // (smallest-named) edge for a loop.
    std::sort(comp.begin(), comp.end());
    int cur = comp.front();
    int from = edges[static_cast<size_t>(cur)].na;
    if (ends > 0) {
      for (int n : compNodes)
        if (at[static_cast<size_t>(n)].size() == 1) {
          from = n;
          cur = at[static_cast<size_t>(n)].front();
          break;
        }
    }
    std::vector<ChainPiece> chain;
    std::set<int> walked;
    while (cur >= 0 && !walked.count(cur)) {
      walked.insert(cur);
      const Edge& e = edges[static_cast<size_t>(cur)];
      const bool rev = e.na != from;
      chain.push_back({e.name, rev});
      const int to = rev ? e.na : e.nb;
      int next = -1;
      for (int o : at[static_cast<size_t>(to)])
        if (!walked.count(o)) next = o;
      from = to;
      cur = next;
    }
    if (ends == 0 && chain.size() >= 2) out.loops.push_back(chain);
    else if (ends > 0) out.open.push_back(chain);
    // (a single piece closing on itself is ignored)
  }
  return out;
}

// Points along a line / arc piece for inside tests (no end point).
void appendPolyline(const SketchFeature& s, const ChainPiece& pc, std::vector<gp_Pnt2d>& pts, kernel::Segment2D& seg) {
  SketchCurve2D c;
  s.curveAt(pc.name, c);
  seg.name = pc.name;
  if (c.type == SketchCurve2D::Type::Line) {
    seg.arc = false;
    seg.a = pc.reversed ? c.b : c.a;
    seg.b = pc.reversed ? c.a : c.b;
    pts.push_back(seg.a);
    return;
  }
  seg.arc = true;
  double a1 = c.a1, a2 = c.a2;
  while (a2 <= a1) a2 += 360;
  while (a2 - a1 > 360) a2 -= 360;
  auto at = [&](double deg) { return gp_Pnt2d(c.c.X() + c.r * std::cos(deg * kDeg), c.c.Y() + c.r * std::sin(deg * kDeg)); };
  seg.a = pc.reversed ? c.b : c.a;
  seg.b = pc.reversed ? c.a : c.b;
  seg.mid = at((a1 + a2) / 2);
  const int n = std::max(4, static_cast<int>((a2 - a1) / 10));
  for (int i = 0; i < n; ++i) {
    const double t = pc.reversed ? a2 - (a2 - a1) * i / n : a1 + (a2 - a1) * i / n;
    pts.push_back(at(t));
  }
}

TopoDS_Edge edge3d(const SketchFeature& s, const std::string& name, const gp_Pln& pln) {
  SketchCurve2D c;
  if (!s.curveAt(name, c)) return {};
  auto P = [&](const gp_Pnt2d& p) { return ElSLib::Value(p.X(), p.Y(), pln); };
  try {
    if (c.type == SketchCurve2D::Type::Line) {
      if (c.a.Distance(c.b) < 1e-9) return {};
      return BRepBuilderAPI_MakeEdge(P(c.a), P(c.b)).Edge();
    }
    if (!(c.r > 1e-9)) return {};
    gp_Ax3 fr = pln.Position();
    fr.SetLocation(P(c.c));
    const gp_Circ circ(fr.Ax2(), c.r);
    if (c.type == SketchCurve2D::Type::Circle) return BRepBuilderAPI_MakeEdge(circ).Edge();
    double a1 = c.a1 * kDeg, a2 = c.a2 * kDeg;
    while (a2 <= a1) a2 += 2 * M_PI;
    return BRepBuilderAPI_MakeEdge(circ, a1, a2).Edge();
  } catch (const Standard_Failure&) {
    return {};
  }
}

} // namespace

std::vector<kernel::Profile2D> SketchFeature::profiles() const {
  std::vector<kernel::Profile2D> out;
  for (const auto& e : entities_) {
    if (e.construction) continue;
    kernel::Profile2D p;
    p.name = e.name;
    const std::string& n = e.name;
    switch (e.kind) {
    case SketchEntity::Kind::Rectangle: {
      const double x = value(n + ".X"), y = value(n + ".Y"), w = value(n + ".W"), h = value(n + ".H");
      p.points = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
      break;
    }
    case SketchEntity::Kind::Circle:
      p.kind = kernel::Profile2D::Kind::Circle;
      p.center = gp_Pnt2d(value(n + ".X"), value(n + ".Y"));
      p.radius = value(n + ".D") / 2;
      break;
    case SketchEntity::Kind::Polygon:
      for (int i = 1; i <= e.corners; ++i)
        p.points.emplace_back(value(n + ".X" + std::to_string(i)), value(n + ".Y" + std::to_string(i)));
      break;
    case SketchEntity::Kind::Line:
    case SketchEntity::Kind::Arc:
      continue; // see loops below
    }
    out.push_back(std::move(p));
  }
  const Chains ch = findChains(*this);
  for (const auto& loop : ch.loops) {
    kernel::Profile2D p;
    p.kind = kernel::Profile2D::Kind::Loop;
    std::string name = loop.front().name;
    for (const auto& pc : loop) name = std::min(name, pc.name);
    p.name = name;
    for (const auto& pc : loop) {
      kernel::Segment2D seg;
      appendPolyline(*this, pc, p.points, seg);
      p.segments.push_back(seg);
    }
    out.push_back(std::move(p));
  }
  return out;
}

TopoDS_Shape SketchFeature::openCurves() const {
  const Chains ch = findChains(*this);
  const gp_Pln pln(frame());
  BRep_Builder bb;
  TopoDS_Compound comp;
  bb.MakeCompound(comp);
  int n = 0;
  auto add = [&](const std::string& name) {
    TopoDS_Edge e = edge3d(*this, name, pln);
    if (!e.IsNull()) {
      bb.Add(comp, e);
      ++n;
    }
  };
  for (const auto& chain : ch.open)
    for (const auto& pc : chain) add(pc.name);
  for (const auto& b : ch.branched) add(b);
  return n ? TopoDS_Shape(comp) : TopoDS_Shape();
}

TopoDS_Shape SketchFeature::constructionCurves() const {
  const gp_Pln pln(frame());
  BRep_Builder bb;
  TopoDS_Compound comp;
  bb.MakeCompound(comp);
  int n = 0;
  for (const auto& e : entities_) {
    if (!e.construction) continue;
    if (e.kind == SketchEntity::Kind::Line || e.kind == SketchEntity::Kind::Arc || e.kind == SketchEntity::Kind::Circle) {
      TopoDS_Edge ed = edge3d(*this, e.name, pln);
      if (!ed.IsNull()) {
        bb.Add(comp, ed);
        ++n;
      }
      continue;
    }
    const int count = e.kind == SketchEntity::Kind::Rectangle ? 4 : e.corners;
    for (int i = 1; i <= count; ++i) {
      TopoDS_Edge ed = edge3d(*this, e.name + ".S" + std::to_string(i), pln);
      if (!ed.IsNull()) {
        bb.Add(comp, ed);
        ++n;
      }
    }
  }
  return n ? TopoDS_Shape(comp) : TopoDS_Shape();
}

std::string SketchFeature::pathWire(TopoDS_Wire& out) const {
  const Chains ch = findChains(*this);
  if (!ch.branched.empty()) return "The path lines of " + id() + " branch; a path must be one chain";
  std::vector<ChainPiece> chain;
  if (ch.open.size() == 1) chain = ch.open.front();
  else if (ch.open.empty() && ch.loops.size() == 1) chain = ch.loops.front();
  else if (ch.open.empty() && ch.loops.empty()) return "Sketch " + id() + " has no lines or arcs to use as a path";
  else return "Sketch " + id() + " has " + std::to_string(ch.open.size() + ch.loops.size()) +
              " separate chains of lines; a path must be one connected chain";
  const gp_Pln pln(frame());
  try {
    BRepBuilderAPI_MakeWire mw;
    for (const auto& pc : chain) {
      TopoDS_Edge e = edge3d(*this, pc.name, pln);
      if (e.IsNull()) return "Path piece " + pc.name + " has no length";
      mw.Add(e);
      if (!mw.IsDone()) return "The path pieces of " + id() + " do not join";
    }
    out = mw.Wire();
  } catch (const Standard_Failure&) {
    return "The path pieces of " + id() + " do not join";
  }
  return {};
}

std::string SketchFeature::execute(const FeatureContext& ctx) {
  if (onFace()) {
    const Feature* body = ctx.findFeature(faceFeature);
    if (!body || body->result.body.isNull()) return "Body '" + faceFeature + "' is not available";
    auto sub = body->result.body.resolve(faceRef);
    if (!sub || sub->ShapeType() != TopAbs_FACE) return "The face this sketch is on (" + faceRef + ") no longer exists";
    if (auto err = kernel::planarFaceFrame(body->result.body.shape(), TopoDS::Face(*sub), faceFrame_); !err.empty()) return err;
  } else if (onPlaneFeature()) {
    const Feature* pl = ctx.findFeature(planeFeature);
    if (!pl || !pl->result.plane) return "Plane '" + planeFeature + "' is not available";
    faceFrame_ = *pl->result.plane;
  }
  if (auto err = solve(); !err.empty()) return err;
  if (entities_.empty()) return {}; // an empty sketch is fine, it just has no faces yet
  for (const auto& e : entities_) {
    if (e.construction) continue;
    if (e.kind == SketchEntity::Kind::Rectangle && (std::abs(value(e.name + ".W")) < 1e-6 || std::abs(value(e.name + ".H")) < 1e-6))
      return "Rectangle " + e.name + " needs a non-zero width and height";
    if (e.kind == SketchEntity::Kind::Arc && !(value(e.name + ".R") > 1e-6)) return "Arc " + e.name + " needs a positive radius";
  }
  const Chains ch = findChains(*this);
  if (!ch.branched.empty()) {
    std::string list;
    for (const auto& b : ch.branched) list += (list.empty() ? "" : ", ") + b;
    solveInfo_.message = "Lines " + list + " meet three or more at one point; they are not used as a profile";
  } else if (!ch.open.empty()) {
    solveInfo_.message = "Open lines (not a closed profile): ";
    bool first = true;
    for (const auto& c : ch.open)
      for (const auto& pc : c) {
        solveInfo_.message += (first ? "" : ", ") + pc.name;
        first = false;
      }
  }
  const auto profs = profiles();
  if (profs.empty()) return {}; // only open or construction geometry
  auto r = kernel::makeSketchFaces(frame(), profs, id());
  if (!r.ok()) return r.error;
  result.body = r.shape;
  return {};
}

} // namespace hcad::doc
