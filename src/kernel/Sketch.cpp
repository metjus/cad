#include "kernel/Sketch.h"
#include "kernel/ShapeInfo.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <gp_Lin.hxx>
#include <BRep_Builder.hxx>
#include <ElSLib.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Circ.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <gp_Pln.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_BuilderAlgo.hxx>
#include <BRepTools_History.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <TopoDS_Shell.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Face.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <map>

#include <algorithm>
#include <cmath>
#include <memory>

namespace hcad::kernel {

const char* toString(SketchPlane p) {
  switch (p) {
  case SketchPlane::XY: return "XY";
  case SketchPlane::XZ: return "XZ";
  case SketchPlane::YZ: return "YZ";
  }
  return "XY";
}

bool sketchPlaneFromString(const std::string& s, SketchPlane& out) {
  if (s == "XY") { out = SketchPlane::XY; return true; }
  if (s == "XZ") { out = SketchPlane::XZ; return true; }
  if (s == "YZ") { out = SketchPlane::YZ; return true; }
  return false;
}

gp_Ax3 sketchFrame(SketchPlane plane, double offset) {
  switch (plane) {
  case SketchPlane::XZ:
    return gp_Ax3(gp_Pnt(0, -offset, 0), gp_Dir(0, -1, 0), gp_Dir(1, 0, 0)); // v = +Z
  case SketchPlane::YZ:
    return gp_Ax3(gp_Pnt(offset, 0, 0), gp_Dir(1, 0, 0), gp_Dir(0, 1, 0)); // v = +Z
  case SketchPlane::XY:
  default:
    return gp_Ax3(gp_Pnt(0, 0, offset), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
  }
}

namespace {

constexpr double kTol = 1e-6;

double signedArea(const std::vector<gp_Pnt2d>& p) {
  double a = 0;
  for (size_t i = 0; i < p.size(); ++i) {
    const gp_Pnt2d& q = p[i];
    const gp_Pnt2d& r = p[(i + 1) % p.size()];
    a += q.X() * r.Y() - r.X() * q.Y();
  }
  return a / 2;
}

double cross(const gp_Pnt2d& o, const gp_Pnt2d& a, const gp_Pnt2d& b) {
  return (a.X() - o.X()) * (b.Y() - o.Y()) - (a.Y() - o.Y()) * (b.X() - o.X());
}

bool segmentsTouch(const gp_Pnt2d& a, const gp_Pnt2d& b, const gp_Pnt2d& c, const gp_Pnt2d& d) {
  const double d1 = cross(c, d, a), d2 = cross(c, d, b), d3 = cross(a, b, c), d4 = cross(a, b, d);
  if (((d1 > kTol && d2 < -kTol) || (d1 < -kTol && d2 > kTol)) &&
      ((d3 > kTol && d4 < -kTol) || (d3 < -kTol && d4 > kTol)))
    return true;
  auto onSeg = [](const gp_Pnt2d& p, const gp_Pnt2d& q, const gp_Pnt2d& x, double c) {
    return std::abs(c) <= kTol && x.X() >= std::min(p.X(), q.X()) - kTol && x.X() <= std::max(p.X(), q.X()) + kTol &&
           x.Y() >= std::min(p.Y(), q.Y()) - kTol && x.Y() <= std::max(p.Y(), q.Y()) + kTol;
  };
  return onSeg(c, d, a, d1) || onSeg(c, d, b, d2) || onSeg(a, b, c, d3) || onSeg(a, b, d, d4);
}

double segmentDistance(const gp_Pnt2d& p, const gp_Pnt2d& a, const gp_Pnt2d& b) {
  const gp_Vec2d ab(a, b), ap(a, p);
  const double len2 = ab.SquareMagnitude();
  double t = len2 > 0 ? ap.Dot(ab) / len2 : 0;
  t = std::clamp(t, 0.0, 1.0);
  const gp_Pnt2d q(a.X() + t * ab.X(), a.Y() + t * ab.Y());
  return p.Distance(q);
}

// Is point p strictly inside profile `pr`?
bool inside(const Profile2D& pr, const gp_Pnt2d& p) {
  if (pr.kind == Profile2D::Kind::Circle) return p.Distance(pr.center) < pr.radius - kTol;
  bool in = false;
  const auto& v = pr.points;
  for (size_t i = 0, j = v.size() - 1; i < v.size(); j = i++) {
    if ((v[i].Y() > p.Y()) != (v[j].Y() > p.Y()) &&
        p.X() < (v[j].X() - v[i].X()) * (p.Y() - v[i].Y()) / (v[j].Y() - v[i].Y()) + v[i].X())
      in = !in;
  }
  return in;
}

gp_Pnt2d samplePoint(const Profile2D& pr) {
  if (pr.kind == Profile2D::Kind::Circle) return gp_Pnt2d(pr.center.X() + pr.radius, pr.center.Y());
  return pr.points.front();
}

// Do the boundaries of two profiles cross or touch?
bool boundariesTouch(const Profile2D& a, const Profile2D& b) {
  using K = Profile2D::Kind;
  if (a.kind == K::Circle && b.kind == K::Circle) {
    const double d = a.center.Distance(b.center);
    return d <= a.radius + b.radius + kTol && d >= std::abs(a.radius - b.radius) - kTol;
  }
  if (a.kind == K::Circle || b.kind == K::Circle) {
    const Profile2D& c = a.kind == K::Circle ? a : b;
    const Profile2D& p = a.kind == K::Circle ? b : a;
    // The circle boundary meets the polygon iff some side passes within r of
    // the centre while not lying completely inside the circle.
    for (size_t i = 0; i < p.points.size(); ++i) {
      const gp_Pnt2d& s = p.points[i];
      const gp_Pnt2d& e = p.points[(i + 1) % p.points.size()];
      const double dmin = segmentDistance(c.center, s, e);
      const double dmax = std::max(c.center.Distance(s), c.center.Distance(e));
      if (dmin <= c.radius + kTol && dmax >= c.radius - kTol) return true;
    }
    return false;
  }
  for (size_t i = 0; i < a.points.size(); ++i)
    for (size_t j = 0; j < b.points.size(); ++j)
      if (segmentsTouch(a.points[i], a.points[(i + 1) % a.points.size()], b.points[j],
                        b.points[(j + 1) % b.points.size()]))
        return true;
  return false;
}

std::string checkProfile(const Profile2D& pr) {
  if (pr.name.empty()) return "Sketch profile without a name";
  if (pr.kind == Profile2D::Kind::Circle) {
    if (!(pr.radius > kTol)) return "Circle " + pr.name + " needs a positive diameter";
    return {};
  }
  const auto& p = pr.points;
  if (pr.kind == Profile2D::Kind::Loop && pr.segments.size() < 2) return "Profile " + pr.name + " needs at least two pieces";
  if (p.size() < 3) return "Profile " + pr.name + " needs at least three corners";
  for (size_t i = 0; i < p.size(); ++i)
    if (p[i].Distance(p[(i + 1) % p.size()]) <= kTol) return "Profile " + pr.name + " has a side of zero length";
  if (std::abs(signedArea(p)) <= kTol) return "Profile " + pr.name + " has no area";
  // Non-adjacent sides must not touch (self-intersection).
  const size_t n = p.size();
  for (size_t i = 0; i < n; ++i)
    for (size_t j = i + 2; j < n; ++j) {
      if (i == 0 && j == n - 1) continue; // adjacent through the closing side
      if (segmentsTouch(p[i], p[(i + 1) % n], p[j], p[(j + 1) % n]))
        return "Profile " + pr.name + " crosses itself";
    }
  return {};
}

struct BuiltWire {
  TopoDS_Wire wire;
  bool ccw = true; // orientation of the wire in sketch coordinates
};

BuiltWire buildWire(const Profile2D& pr, const gp_Ax3& frame, NamedShape& names) {
  BuiltWire out;
  const gp_Pln pln(frame);
  if (pr.kind == Profile2D::Kind::Circle) {
    const gp_Pnt c = ElSLib::Value(pr.center.X(), pr.center.Y(), pln);
    const gp_Circ circ(gp_Ax2(c, frame.Direction(), frame.XDirection()), pr.radius);
    TopoDS_Edge e = BRepBuilderAPI_MakeEdge(circ);
    names.nameEdge(pr.name + ".1", e);
    out.wire = BRepBuilderAPI_MakeWire(e);
    out.ccw = true;
    return out;
  }
  if (pr.kind == Profile2D::Kind::Loop) {
    // Shared vertices so the wire is closed exactly.
    std::vector<TopoDS_Vertex> verts;
    for (const auto& sg : pr.segments) verts.push_back(BRepBuilderAPI_MakeVertex(ElSLib::Value(sg.a.X(), sg.a.Y(), pln)));
    BRepBuilderAPI_MakeWire mw;
    for (size_t i = 0; i < pr.segments.size(); ++i) {
      const auto& sg = pr.segments[i];
      const TopoDS_Vertex& va = verts[i];
      const TopoDS_Vertex& vb = verts[(i + 1) % verts.size()];
      TopoDS_Edge e;
      if (sg.arc) {
        Handle(Geom_TrimmedCurve) arc = GC_MakeArcOfCircle(ElSLib::Value(sg.a.X(), sg.a.Y(), pln), ElSLib::Value(sg.mid.X(), sg.mid.Y(), pln),
                                                           ElSLib::Value(sg.b.X(), sg.b.Y(), pln)).Value();
        e = BRepBuilderAPI_MakeEdge(arc, va, vb);
      } else {
        e = BRepBuilderAPI_MakeEdge(va, vb);
      }
      names.nameEdge(sg.name + ".1", e);
      mw.Add(e);
    }
    out.wire = mw.Wire();
    out.ccw = signedArea(pr.points) > 0;
    return out;
  }
  std::vector<TopoDS_Vertex> verts;
  for (const auto& p : pr.points) verts.push_back(BRepBuilderAPI_MakeVertex(ElSLib::Value(p.X(), p.Y(), pln)));
  BRepBuilderAPI_MakeWire mw;
  for (size_t i = 0; i < verts.size(); ++i) {
    TopoDS_Edge e = BRepBuilderAPI_MakeEdge(verts[i], verts[(i + 1) % verts.size()]);
    names.nameEdge(pr.name + "." + std::to_string(i + 1), e);
    mw.Add(e);
  }
  out.wire = mw.Wire();
  out.ccw = signedArea(pr.points) > 0;
  return out;
}

// Same shape, same names, different root (e.g. a compound unwrapped to its
// only solid).
NamedShape rebase(const NamedShape& in, const TopoDS_Shape& root) {
  NamedShape out(root);
  TopTools_IndexedMapOfShape fs, es;
  TopExp::MapShapes(root, TopAbs_FACE, fs);
  TopExp::MapShapes(root, TopAbs_EDGE, es);
  for (const auto& [n, f] : in.namedFaces()) if (fs.Contains(f)) out.nameFace(n, f);
  for (const auto& [n, e] : in.namedEdges()) if (es.Contains(e)) out.nameEdge(n, e);
  return out;
}

TopoDS_Shape unwrapSingleSolid(const TopoDS_Shape& s) {
  if (s.ShapeType() != TopAbs_COMPOUND) return s;
  int solids = 0;
  TopoDS_Shape only;
  for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) { ++solids; only = ex.Current(); }
  int children = 0;
  for (TopoDS_Iterator it(s); it.More(); it.Next()) ++children;
  return solids == 1 && children == 1 ? only : s;
}

std::string profilePart(const std::string& faceName) {
  const auto dot = faceName.find('.');
  return dot == std::string::npos ? faceName : faceName.substr(dot + 1);
}

} // namespace

OpResult makeSketchFaces(SketchPlane plane, double offset, const std::vector<Profile2D>& profiles, const std::string& tag) {
  return makeSketchFaces(sketchFrame(plane, offset), profiles, tag);
}

OpResult makeSketchFaces(const gp_Ax3& frame, const std::vector<Profile2D>& profiles, const std::string& tag) {
  OpResult r;
  if (profiles.empty()) { r.error = "The sketch has no closed profiles"; return r; }
  for (const auto& p : profiles) {
    if (auto err = checkProfile(p); !err.empty()) { r.error = err; return r; }
  }
  const size_t n = profiles.size();
  for (size_t i = 0; i < n; ++i)
    for (size_t j = i + 1; j < n; ++j)
      if (profiles[i].name == profiles[j].name) { r.error = "Duplicate profile name " + profiles[i].name; return r; }

  // Nesting depth: how many profiles fully contain a profile (boundaries
  // apart). Profiles that touch or cross are on the same level and their
  // areas join; a profile lying inside another one cuts a hole, a profile
  // inside that hole is material again, and so on.
  std::vector<int> depth(n, 0);
  for (size_t i = 0; i < n; ++i) {
    const gp_Pnt2d s = samplePoint(profiles[i]);
    for (size_t j = 0; j < n; ++j)
      if (i != j && !boundariesTouch(profiles[i], profiles[j]) && inside(profiles[j], s)) ++depth[i];
  }

  try {
    const gp_Pln pln(frame);
    NamedShape names;
    std::vector<TopoDS_Face> full; // one filled face per profile
    for (const auto& p : profiles) {
      BuiltWire w = buildWire(p, frame, names);
      TopoDS_Wire outer = w.wire;
      if (!w.ccw) outer.Reverse();
      BRepBuilderAPI_MakeFace mf(pln, outer, true);
      if (!mf.IsDone()) { r.error = "Could not build a face from profile " + p.name; return r; }
      full.push_back(mf.Face());
    }

    // Split all profile faces against each other: every piece is a region
    // of the sketch, covered by a known set of profiles.
    // (A single profile needs no splitting.)
    BRepAlgoAPI_BuilderAlgo gf;
    const bool split = n > 1;
    TopoDS_Shape splitShape = full.front();
    if (split) {
      TopTools_ListOfShape args;
      for (const auto& f : full) args.Append(f);
      gf.SetArguments(args);
      gf.SetRunParallel(false);
      gf.Build();
      if (!gf.IsDone() || gf.HasErrors()) { r.error = "Could not split the sketch into regions"; return r; }
      splitShape = gf.Shape();
    }
    auto imagesOf = [&](const TopoDS_Shape& s) {
      TopTools_ListOfShape out;
      if (!split) { out.Append(s); return out; }
      const TopTools_ListOfShape& m = gf.Modified(s);
      if (!m.IsEmpty()) { for (TopTools_ListOfShape::Iterator mi(m); mi.More(); mi.Next()) out.Append(mi.Value()); }
      else if (!gf.IsDeleted(s)) out.Append(s);
      return out;
    };
    struct Piece {
      TopoDS_Face face;
      std::vector<size_t> cover;
    };
    std::vector<Piece> pieces;
    for (TopExp_Explorer ex(splitShape, TopAbs_FACE); ex.More(); ex.Next()) {
      Piece pc{TopoDS::Face(ex.Current()), {}};
      bool dup = false;
      for (const auto& q : pieces) dup = dup || q.face.IsSame(pc.face);
      if (!dup) pieces.push_back(pc);
    }
    for (size_t i = 0; i < n; ++i) {
      const TopTools_ListOfShape imgs = imagesOf(full[i]);
      for (TopTools_ListOfShape::Iterator it(imgs); it.More(); it.Next())
        for (auto& pc : pieces)
          if (pc.face.IsSame(it.Value())) pc.cover.push_back(i);
    }

    // Material pieces: the innermost covering profiles are on an even level.
    std::vector<size_t> material;
    std::vector<std::vector<size_t>> owners; // innermost profiles per material piece
    for (size_t k = 0; k < pieces.size(); ++k) {
      int level = -1;
      for (size_t i : pieces[k].cover) level = std::max(level, depth[i]);
      if (level < 0 || level % 2) continue;
      std::vector<size_t> own;
      for (size_t i : pieces[k].cover) if (depth[i] == level) own.push_back(i);
      material.push_back(k);
      owners.push_back(own);
    }
    if (material.empty()) { r.error = "The sketch has no area to use"; return r; }

    // Group material pieces that share an edge into one region.
    const size_t m = material.size();
    std::vector<int> group(m, -1);
    int groups = 0;
    std::vector<TopTools_IndexedMapOfShape> edgesOf(m);
    for (size_t k = 0; k < m; ++k) TopExp::MapShapes(pieces[material[k]].face, TopAbs_EDGE, edgesOf[k]);
    for (size_t k = 0; k < m; ++k) {
      if (group[k] >= 0) continue;
      group[k] = groups;
      std::vector<size_t> stack{k};
      while (!stack.empty()) {
        const size_t a = stack.back();
        stack.pop_back();
        for (size_t b2 = 0; b2 < m; ++b2) {
          if (group[b2] >= 0) continue;
          bool shares = false;
          for (int e = 1; e <= edgesOf[a].Extent() && !shares; ++e) shares = edgesOf[b2].Contains(edgesOf[a](e));
          if (shares) { group[b2] = groups; stack.push_back(b2); }
        }
      }
      ++groups;
    }

    // One face per group (pieces of a group are merged into one face).
    BRep_Builder bb;
    TopoDS_Compound comp;
    bb.MakeCompound(comp);
    std::vector<std::pair<std::string, TopoDS_Face>> faces;
    std::vector<Handle(BRepTools_History)> histories;
    for (int g = 0; g < groups; ++g) {
      std::vector<size_t> own;
      TopoDS_Shell shell;
      bb.MakeShell(shell);
      int count = 0;
      for (size_t k = 0; k < m; ++k) {
        if (group[k] != g) continue;
        bb.Add(shell, pieces[material[k]].face);
        ++count;
        for (size_t i : owners[k]) if (std::find(own.begin(), own.end(), i) == own.end()) own.push_back(i);
      }
      std::sort(own.begin(), own.end());
      std::string nm;
      for (size_t i : own) nm += (nm.empty() ? "" : "+") + profiles[i].name;
      TopoDS_Face face;
      if (count == 1) {
        for (TopExp_Explorer ex(shell, TopAbs_FACE); ex.More(); ex.Next()) face = TopoDS::Face(ex.Current());
      } else {
        ShapeUpgrade_UnifySameDomain unify(shell, true, true, false);
        unify.Build();
        for (TopExp_Explorer ex(unify.Shape(), TopAbs_FACE); ex.More(); ex.Next()) face = TopoDS::Face(ex.Current());
        histories.push_back(unify.History());
      }
      if (face.IsNull() || !BRepCheck_Analyzer(face).IsValid()) { r.error = "Region " + nm + " gives an invalid face"; return r; }
      faces.emplace_back(tag + "." + nm, face);
      bb.Add(comp, face);
    }
    const TopoDS_Shape root = faces.size() == 1 ? TopoDS_Shape(faces.front().second) : TopoDS_Shape(comp);
    NamedShape out(root);
    // Sketch edge names follow the split (a side cut in two keeps its name
    // on both parts).
    TopTools_IndexedMapOfShape finalEdges;
    TopExp::MapShapes(root, TopAbs_EDGE, finalEdges);
    for (const auto& [name, edge] : names.namedEdges()) {
      const TopTools_ListOfShape imgs = imagesOf(edge);
      for (TopTools_ListOfShape::Iterator it(imgs); it.More(); it.Next()) {
        TopTools_ListOfShape cur;
        cur.Append(it.Value());
        for (const auto& h : histories) {
          TopTools_ListOfShape next;
          for (TopTools_ListOfShape::Iterator c(cur); c.More(); c.Next()) {
            const TopTools_ListOfShape& mod = h->Modified(c.Value());
            if (!mod.IsEmpty()) { for (TopTools_ListOfShape::Iterator mi(mod); mi.More(); mi.Next()) next.Append(mi.Value()); }
            else if (!h->IsRemoved(c.Value())) next.Append(c.Value());
          }
          cur = next;
        }
        for (TopTools_ListOfShape::Iterator c(cur); c.More(); c.Next())
          if (finalEdges.Contains(c.Value())) out.nameEdge(name, c.Value());
      }
    }
    for (const auto& [nm, f] : faces) out.nameFace(nm, f);
    r.shape = out;
  } catch (const Standard_Failure& e) {
    r.error = std::string("Kernel exception: ") + e.GetMessageString();
  }
  return r;
}

namespace {
// Copies a named sketch shape moved by `t`, keeping the names.
NamedShape translatedSketch(const NamedShape& sketch, const gp_Vec& t) {
  if (t.Magnitude() <= Precision::Confusion()) return sketch;
  gp_Trsf tr;
  tr.SetTranslation(t);
  BRepBuilderAPI_Transform mk(sketch.shape(), tr, true);
  NamedShape out(mk.Shape());
  for (const auto& [name, face] : sketch.namedFaces()) {
    const TopoDS_Shape m = mk.ModifiedShape(face);
    if (!m.IsNull() && m.ShapeType() == TopAbs_FACE) out.nameFace(name, TopoDS::Face(m));
  }
  for (const auto& [name, edge] : sketch.namedEdges()) {
    const TopoDS_Shape m = mk.ModifiedShape(edge);
    if (!m.IsNull() && m.ShapeType() == TopAbs_EDGE) out.nameEdge(name, TopoDS::Edge(m));
  }
  return out;
}

// Names caps and side faces of a sweep (prism or revolution).
template <class Sweep>
void nameSweep(NamedShape& out, Sweep& mk, const NamedShape& sketch, const std::string& tag, bool caps) {
  if (caps)
    for (const auto& [name, face] : sketch.namedFaces()) {
      const std::string prof = profilePart(name);
      const TopoDS_Shape first = mk.FirstShape(face), last = mk.LastShape(face);
      if (!first.IsNull() && first.ShapeType() == TopAbs_FACE) out.nameFace(tag + ".Start." + prof, TopoDS::Face(first));
      if (!last.IsNull() && last.ShapeType() == TopAbs_FACE) out.nameFace(tag + ".End." + prof, TopoDS::Face(last));
    }
  for (const auto& [name, edge] : sketch.namedEdges()) {
    const TopTools_ListOfShape& gen = mk.Generated(edge);
    int k = 0;
    for (TopTools_ListOfShape::Iterator it(gen); it.More(); it.Next(), ++k) {
      if (it.Value().ShapeType() != TopAbs_FACE) continue;
      std::string nm = tag + "." + name;
      if (gen.Extent() > 1) nm += "#" + std::to_string(k + 1);
      out.nameFace(nm, TopoDS::Face(it.Value()));
    }
  }
}
} // namespace

OpResult extrudeFaces(const NamedShape& sketch0, const gp_Dir& normal, double distance, const std::string& tag, double start) {
  OpResult r;
  if (sketch0.isNull() || sketch0.namedFaces().empty()) { r.error = "The sketch has no closed profiles"; return r; }
  if (std::abs(distance) <= Precision::Confusion()) { r.error = "Extrude distance must not be zero"; return r; }
  try {
    const NamedShape sketch = translatedSketch(sketch0, gp_Vec(normal) * start);
    BRepPrimAPI_MakePrism mk(sketch.shape(), gp_Vec(normal) * distance);
    mk.Build();
    if (!mk.IsDone()) { r.error = "OCCT failed to extrude the sketch"; return r; }
    const TopoDS_Shape root = unwrapSingleSolid(mk.Shape());
    NamedShape out(root);
    nameSweep(out, mk, sketch, tag, true);
    if (!isValidSolid(root)) { r.error = "Extrude produced an invalid solid"; return r; }
    r.shape = out;
  } catch (const Standard_Failure& e) {
    r.error = std::string("Kernel exception: ") + e.GetMessageString();
  }
  return r;
}

OpResult revolveFaces(const NamedShape& sketch, const gp_Ax1& axis, double angleDeg, const std::string& tag) {
  OpResult r;
  if (sketch.isNull() || sketch.namedFaces().empty()) { r.error = "The sketch has no closed profiles"; return r; }
  if (std::abs(angleDeg) < 1e-6 || std::abs(angleDeg) > 360 + 1e-9) { r.error = "Revolve angle must be between 0 and 360 degrees"; return r; }
  // The profiles must lie strictly on one side of the axis.
  {
    BRepBuilderAPI_MakeEdge axisEdge(gp_Lin(axis), -1e5, 1e5);
    BRepExtrema_DistShapeShape dist(sketch.shape(), axisEdge.Edge());
    if (dist.IsDone() && dist.Value() < 1e-6) { r.error = "The profile touches or crosses the axis"; return r; }
  }
  try {
    const bool full = std::abs(std::abs(angleDeg) - 360) < 1e-9;
    BRepPrimAPI_MakeRevol mk(sketch.shape(), axis, angleDeg * M_PI / 180.0, true);
    mk.Build();
    if (!mk.IsDone()) { r.error = "OCCT failed to revolve the sketch"; return r; }
    const TopoDS_Shape root = unwrapSingleSolid(mk.Shape());
    NamedShape out(root);
    nameSweep(out, mk, sketch, tag, !full);
    if (!isValidSolid(root)) { r.error = "Revolve produced an invalid solid"; return r; }
    r.shape = out;
  } catch (const Standard_Failure& e) {
    r.error = std::string("Kernel exception: ") + e.GetMessageString();
  }
  return r;
}

OpResult combine(const NamedShape& target, const NamedShape& tool, BooleanOp op) {
  OpResult r;
  if (target.isNull()) { r.error = "No target body"; return r; }
  if (tool.isNull()) { r.error = "No tool body"; return r; }
  try {
    std::unique_ptr<BRepAlgoAPI_BooleanOperation> mk;
    switch (op) {
    case BooleanOp::Join: mk = std::make_unique<BRepAlgoAPI_Fuse>(target.shape(), tool.shape()); break;
    case BooleanOp::Cut: mk = std::make_unique<BRepAlgoAPI_Cut>(target.shape(), tool.shape()); break;
    case BooleanOp::Intersect: mk = std::make_unique<BRepAlgoAPI_Common>(target.shape(), tool.shape()); break;
    }
    if (!mk->IsDone() || mk->HasErrors()) { r.error = "Boolean operation failed"; return r; }
    mk->SimplifyResult(true, true);
    NamedShape merged = NamedShape::merge({&target, &tool}, *mk);
    TopTools_IndexedMapOfShape solids;
    TopExp::MapShapes(merged.shape(), TopAbs_SOLID, solids);
    if (solids.IsEmpty()) {
      r.error = op == BooleanOp::Cut ? "Cut removes the whole body" : "The bodies do not overlap";
      return r;
    }
    if (!isValidSolid(merged.shape())) { r.error = "Boolean operation produced an invalid solid"; return r; }
    r.shape = rebase(merged, unwrapSingleSolid(merged.shape()));
  } catch (const Standard_Failure& e) {
    r.error = std::string("Kernel exception: ") + e.GetMessageString();
  }
  return r;
}

namespace {

// The face as it sits in `body` (orientation included), or a null face.
TopoDS_Face faceInBody(const TopoDS_Shape& body, const TopoDS_Shape& face) {
  for (TopExp_Explorer ex(body, TopAbs_FACE); ex.More(); ex.Next())
    if (ex.Current().IsSame(face)) return TopoDS::Face(ex.Current());
  return {};
}

} // namespace

std::string planarFaceFrame(const TopoDS_Shape& body, const TopoDS_Face& faceIn, gp_Ax3& out) {
  try {
    TopoDS_Face face = body.IsNull() ? faceIn : faceInBody(body, faceIn);
    if (face.IsNull()) return "The face is not part of the body";
    BRepAdaptor_Surface surf(face, false);
    if (surf.GetType() != GeomAbs_Plane) return "Only flat faces can be sketched on or extruded";
    const gp_Pln pln = surf.Plane();
    gp_Dir n = pln.Axis().Direction();
    if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
    // Origin: world origin projected onto the plane.
    const gp_Pnt o = pln.Location();
    const gp_Vec on(gp_Pnt(0, 0, 0), o);
    const double h = on.Dot(gp_Vec(n));
    const gp_Pnt origin(n.X() * h, n.Y() * h, n.Z() * h);
    gp_Dir x;
    if (std::abs(n.Z()) > 0.999) {
      x = gp_Dir(1, 0, 0);
    } else {
      // v = world Z projected onto the plane, u = v x n.
      gp_Vec up(0, 0, 1);
      up -= gp_Vec(n) * up.Dot(gp_Vec(n));
      x = gp_Dir(gp_Vec(up).Crossed(gp_Vec(n)));
    }
    if (std::abs(gp_Vec(x).Dot(gp_Vec(n))) > 1e-9) {
      // Tilted top/bottom face: make x lie in the plane.
      gp_Vec xv(x);
      xv -= gp_Vec(n) * xv.Dot(gp_Vec(n));
      x = gp_Dir(xv);
    }
    out = gp_Ax3(origin, n, x);
    return {};
  } catch (const Standard_Failure& e) {
    return std::string("Kernel exception: ") + e.GetMessageString();
  }
}

OpResult extrudeBodyFace(const NamedShape& body, const std::string& faceRef, double distance, const std::string& tag) {
  OpResult r;
  if (body.isNull()) { r.error = "No body to extrude from"; return r; }
  if (std::abs(distance) <= Precision::Confusion()) { r.error = "Extrude distance must not be zero"; return r; }
  auto sub = body.resolve(faceRef);
  if (!sub || sub->ShapeType() != TopAbs_FACE) { r.error = "Face '" + faceRef + "' no longer exists"; return r; }
  try {
    const TopoDS_Face face = faceInBody(body.shape(), *sub);
    gp_Ax3 frame;
    if (auto err = planarFaceFrame(body.shape(), face, frame); !err.empty()) { r.error = err; return r; }

    // Neighbouring body face of every edge of the face.
    TopTools_IndexedDataMapOfShapeListOfShape edgeFaces;
    TopExp::MapShapesAndAncestors(body.shape(), TopAbs_EDGE, TopAbs_FACE, edgeFaces);

    // Work on a copy so the tool shares no topology with the body.
    BRepBuilderAPI_Copy copy(face);
    const TopoDS_Face tf = TopoDS::Face(copy.Shape());
    NamedShape src(tf);
    src.nameFace(tag + ".Start", tf);
    std::map<std::string, int> used;
    TopTools_IndexedMapOfShape faceEdges;
    TopExp::MapShapes(face, TopAbs_EDGE, faceEdges);
    for (int i = 1; i <= faceEdges.Extent(); ++i) {
      const TopoDS_Shape& e = faceEdges(i);
      std::string nb = "Side";
      if (edgeFaces.Contains(e))
        for (TopTools_ListOfShape::Iterator it(edgeFaces.FindFromKey(e)); it.More(); it.Next())
          if (!it.Value().IsSame(face))
            if (auto n = body.nameOf(it.Value())) { nb = *n; break; }
      const int k = ++used[nb];
      const TopTools_ListOfShape& mod = copy.Modified(e);
      if (mod.IsEmpty()) continue;
      src.nameEdge(k == 1 ? nb : nb + "#" + std::to_string(k), mod.First());
    }

    BRepPrimAPI_MakePrism mk(tf, gp_Vec(frame.Direction()) * distance);
    mk.Build();
    if (!mk.IsDone()) { r.error = "OCCT failed to extrude the face"; return r; }
    const TopoDS_Shape root = unwrapSingleSolid(mk.Shape());
    NamedShape out(root);
    const TopoDS_Shape first = mk.FirstShape(tf), last = mk.LastShape(tf);
    if (!first.IsNull() && first.ShapeType() == TopAbs_FACE) out.nameFace(tag + ".Start", TopoDS::Face(first));
    if (!last.IsNull() && last.ShapeType() == TopAbs_FACE) out.nameFace(tag + ".End", TopoDS::Face(last));
    for (const auto& [name, edge] : src.namedEdges()) {
      const TopTools_ListOfShape& gen = mk.Generated(edge);
      int k = 0;
      for (TopTools_ListOfShape::Iterator it(gen); it.More(); it.Next(), ++k) {
        if (it.Value().ShapeType() != TopAbs_FACE) continue;
        std::string nm = tag + "." + name;
        if (gen.Extent() > 1) nm += "~" + std::to_string(k + 1);
        out.nameFace(nm, TopoDS::Face(it.Value()));
      }
    }
    if (!isValidSolid(root)) { r.error = "Extrude produced an invalid solid"; return r; }
    r.shape = out;
  } catch (const Standard_Failure& e) {
    r.error = std::string("Kernel exception: ") + e.GetMessageString();
  }
  return r;
}

gp_Pnt facesCentre(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::SurfaceProperties(s, g);
  return g.CentreOfMass();
}

std::string edgeHandle(const NamedShape& body, const std::string& edgeRef, gp_Pnt& base, gp_Dir& dir) {
  auto sub = body.resolve(edgeRef);
  if (!sub || sub->ShapeType() != TopAbs_EDGE) return "Edge '" + edgeRef + "' no longer exists";
  try {
    const TopoDS_Edge edge = TopoDS::Edge(*sub);
    BRepAdaptor_Curve c(edge);
    base = c.Value((c.FirstParameter() + c.LastParameter()) / 2);
    TopTools_IndexedDataMapOfShapeListOfShape edgeFaces;
    TopExp::MapShapesAndAncestors(body.shape(), TopAbs_EDGE, TopAbs_FACE, edgeFaces);
    if (!edgeFaces.Contains(edge)) return "The edge has no faces";
    gp_Vec sum(0, 0, 0);
    int n = 0;
    for (TopTools_ListOfShape::Iterator it(edgeFaces.FindFromKey(edge)); it.More(); it.Next()) {
      const TopoDS_Face f = TopoDS::Face(it.Value());
      GeomAPI_ProjectPointOnSurf proj(base, BRep_Tool::Surface(f));
      if (!proj.IsDone() || proj.NbPoints() == 0) continue;
      double u, v;
      proj.LowerDistanceParameters(u, v);
      BRepGProp_Face gf(f);
      gp_Pnt p;
      gp_Vec nrm;
      gf.Normal(u, v, p, nrm); // respects the face orientation: points out of the material
      if (nrm.Magnitude() < 1e-12) continue;
      sum += nrm.Normalized();
      ++n;
    }
    if (n == 0 || sum.Magnitude() < 1e-9) return "Could not find the direction of the edge";
    dir = gp_Dir(sum);
    return {};
  } catch (const Standard_Failure& e) {
    return std::string("Kernel exception: ") + e.GetMessageString();
  }
}

} // namespace hcad::kernel
