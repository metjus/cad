#include "kernel/Measure.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>

#include <cmath>
#include <cstdio>

namespace hcad::kernel {

namespace {
std::string fmt(double v, const char* unit) {
  char b[64];
  std::snprintf(b, sizeof b, "%.3f %s", std::abs(v) < 5e-4 ? 0.0 : v, unit);
  return b;
}
std::string fmtPnt(const gp_Pnt& p) {
  char b[96];
  auto z = [](double v) { return std::abs(v) < 5e-4 ? 0.0 : v; };
  std::snprintf(b, sizeof b, "%.3f, %.3f, %.3f mm", z(p.X()), z(p.Y()), z(p.Z()));
  return b;
}

// Direction of a straight edge or the normal of a flat face.
bool direction(const TopoDS_Shape& s, gp_Dir& out, bool& isPlane) {
  if (s.ShapeType() == TopAbs_EDGE) {
    BRepAdaptor_Curve c(TopoDS::Edge(s));
    if (c.GetType() != GeomAbs_Line) return false;
    out = c.Line().Direction();
    isPlane = false;
    return true;
  }
  if (s.ShapeType() == TopAbs_FACE) {
    BRepAdaptor_Surface f(TopoDS::Face(s));
    if (f.GetType() != GeomAbs_Plane) return false;
    out = f.Plane().Axis().Direction();
    if (s.Orientation() == TopAbs_REVERSED) out.Reverse();
    isPlane = true;
    return true;
  }
  return false;
}

void describeOne(const TopoDS_Shape& s, Measurement& m) {
  GProp_GProps g;
  switch (s.ShapeType()) {
  case TopAbs_VERTEX:
    m.rows.push_back({"Point", fmtPnt(BRep_Tool::Pnt(TopoDS::Vertex(s)))});
    break;
  case TopAbs_EDGE: {
    BRepGProp::LinearProperties(s, g);
    m.rows.push_back({"Length", fmt(g.Mass(), "mm")});
    BRepAdaptor_Curve c(TopoDS::Edge(s));
    if (c.GetType() == GeomAbs_Circle) {
      m.rows.push_back({"Radius", fmt(c.Circle().Radius(), "mm")});
      m.rows.push_back({"Diameter", fmt(2 * c.Circle().Radius(), "mm")});
      m.rows.push_back({"Centre", fmtPnt(c.Circle().Location())});
    }
    break;
  }
  case TopAbs_FACE: {
    BRepGProp::SurfaceProperties(s, g);
    m.rows.push_back({"Area", fmt(g.Mass(), "mm\xc2\xb2")});
    BRepAdaptor_Surface f(TopoDS::Face(s));
    if (f.GetType() == GeomAbs_Cylinder) {
      m.rows.push_back({"Radius", fmt(f.Cylinder().Radius(), "mm")});
      m.rows.push_back({"Diameter", fmt(2 * f.Cylinder().Radius(), "mm")});
    }
    gp_Dir n;
    bool plane = false;
    if (direction(s, n, plane)) {
      char b[96];
      auto z = [](double v) { return std::abs(v) < 5e-4 ? 0.0 : v; };
      std::snprintf(b, sizeof b, "%.3f, %.3f, %.3f", z(n.X()), z(n.Y()), z(n.Z()));
      m.rows.push_back({"Normal", b});
    }
    break;
  }
  default: {
    BRepGProp::VolumeProperties(s, g);
    if (g.Mass() > 1e-9) m.rows.push_back({"Volume", fmt(g.Mass(), "mm\xc2\xb3")});
    GProp_GProps a;
    BRepGProp::SurfaceProperties(s, a);
    m.rows.push_back({"Area", fmt(a.Mass(), "mm\xc2\xb2")});
    break;
  }
  }
}
} // namespace

Measurement measure(const std::vector<TopoDS_Shape>& shapes) {
  Measurement m;
  if (shapes.empty() || shapes.size() > 2) {
    m.error = "Select one or two items to measure";
    return m;
  }
  for (const auto& s : shapes)
    if (s.IsNull()) {
      m.error = "Nothing to measure";
      return m;
    }
  try {
    if (shapes.size() == 1) {
      describeOne(shapes[0], m);
      return m;
    }
    BRepExtrema_DistShapeShape d(shapes[0], shapes[1]);
    if (!d.IsDone() || d.NbSolution() < 1) {
      m.error = "The distance could not be computed";
      return m;
    }
    m.hasDistance = true;
    m.distance = d.Value();
    m.p1 = d.PointOnShape1(1);
    m.p2 = d.PointOnShape2(1);
    m.rows.push_back({"Distance", fmt(m.distance, "mm")});
    m.rows.push_back({"\xce\x94X", fmt(std::abs(m.p2.X() - m.p1.X()), "mm")});
    m.rows.push_back({"\xce\x94Y", fmt(std::abs(m.p2.Y() - m.p1.Y()), "mm")});
    m.rows.push_back({"\xce\x94Z", fmt(std::abs(m.p2.Z() - m.p1.Z()), "mm")});
    gp_Dir a, b;
    bool pa = false, pb = false;
    if (direction(shapes[0], a, pa) && direction(shapes[1], b, pb) && pa == pb) {
      double ang = a.Angle(b) * 180.0 / M_PI;
      if (!pa && ang > 90) ang = 180 - ang; // lines have no sense of direction
      m.hasAngle = true;
      m.angleDeg = ang;
      m.rows.push_back({"Angle", fmt(ang, "deg")});
    }
  } catch (const Standard_Failure& e) {
    m.error = std::string("Kernel exception: ") + e.GetMessageString();
  }
  return m;
}

} // namespace hcad::kernel
