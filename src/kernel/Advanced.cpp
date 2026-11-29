#include "kernel/Advanced.h"
#include "kernel/ShapeInfo.h"
#include "kernel/Sketch.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepOffsetAPI_DraftAngle.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepTools.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Iterator.hxx>

#include <cmath>

namespace hcad::kernel {

namespace {

TopoDS_Shape unwrapSingle(const TopoDS_Shape& s) {
  if (s.IsNull() || s.ShapeType() != TopAbs_COMPOUND) return s;
  int solids = 0, children = 0;
  TopoDS_Shape only;
  for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) {
    ++solids;
    only = ex.Current();
  }
  for (TopoDS_Iterator it(s); it.More(); it.Next()) ++children;
  return solids == 1 && children == 1 ? only : s;
}

NamedShape rebaseNames(const NamedShape& in, const TopoDS_Shape& root) {
  NamedShape out(root);
  TopTools_IndexedMapOfShape fs, es;
  TopExp::MapShapes(root, TopAbs_FACE, fs);
  TopExp::MapShapes(root, TopAbs_EDGE, es);
  for (const auto& [n, f] : in.namedFaces())
    if (fs.Contains(f)) out.nameFace(n, f);
  for (const auto& [n, e] : in.namedEdges())
    if (es.Contains(e)) out.nameEdge(n, e);
  return out;
}

std::string profilePart(const std::string& faceName) {
  const auto dot = faceName.find('.');
  return dot == std::string::npos ? faceName : faceName.substr(dot + 1);
}

TopoDS_Face firstFace(const TopoDS_Shape& s) {
  if (s.IsNull()) return {};
  TopExp_Explorer ex(s, TopAbs_FACE);
  return ex.More() ? TopoDS::Face(ex.Current()) : TopoDS_Face();
}

bool resolveFaces(const NamedShape& body, const std::vector<std::string>& refs, std::vector<TopoDS_Face>& out, std::string& err) {
  for (const auto& ref : refs) {
    auto f = body.resolve(ref);
    if (!f || f->ShapeType() != TopAbs_FACE) {
      err = "Face '" + ref + "' could not be found on the body";
      return false;
    }
    out.push_back(TopoDS::Face(*f));
  }
  return true;
}

} // namespace

OpResult sweepFaces(const NamedShape& sketch, const TopoDS_Wire& path, const std::string& tag) {
  OpResult r;
  if (sketch.isNull() || sketch.namedFaces().empty()) {
    r.error = "The profile sketch has no closed profiles";
    return r;
  }
  if (path.IsNull()) {
    r.error = "No path";
    return r;
  }
  try {
    std::vector<NamedShape> parts;
    for (const auto& [name, face] : sketch.namedFaces()) {
      BRepOffsetAPI_MakePipe mk(path, face);
      mk.Build();
      if (!mk.IsDone()) {
        r.error = "OCCT could not sweep profile " + profilePart(name) + " along the path";
        return r;
      }
      NamedShape out(unwrapSingle(mk.Shape()));
      const std::string prof = profilePart(name);
      if (auto f = firstFace(mk.FirstShape()); !f.IsNull()) out.nameFace(tag + ".Start." + prof, f);
      if (auto f = firstFace(mk.LastShape()); !f.IsNull()) out.nameFace(tag + ".End." + prof, f);
      TopTools_IndexedMapOfShape faceEdges;
      TopExp::MapShapes(face, TopAbs_EDGE, faceEdges);
      for (const auto& [en, edge] : sketch.namedEdges()) {
        if (!faceEdges.Contains(edge)) continue;
        const TopTools_ListOfShape& gen = mk.Generated(edge);
        int k = 0;
        for (TopTools_ListOfShape::Iterator it(gen); it.More(); it.Next(), ++k) {
          if (it.Value().ShapeType() != TopAbs_FACE) continue;
          out.nameFace(tag + "." + en + (gen.Extent() > 1 ? "#" + std::to_string(k + 1) : std::string()), TopoDS::Face(it.Value()));
        }
      }
      if (!isValidSolid(out.shape())) {
        r.error = "Sweeping profile " + prof + " gives an invalid solid (the path bends too tightly or crosses itself?)";
        return r;
      }
      parts.push_back(std::move(out));
    }
    return fuseAll(parts);
  } catch (const Standard_Failure& e) {
    r.error = std::string("Sweep kernel exception: ") + e.GetMessageString();
  }
  return r;
}

OpResult loftSections(const std::vector<const NamedShape*>& sections, bool ruled, const std::string& tag) {
  OpResult r;
  if (sections.size() < 2) {
    r.error = "A loft needs at least two sketches";
    return r;
  }
  try {
    BRepOffsetAPI_ThruSections mk(true, ruled);
    std::vector<std::pair<std::string, TopoDS_Shape>> firstEdges;
    for (size_t i = 0; i < sections.size(); ++i) {
      const NamedShape* s = sections[i];
      if (!s || s->namedFaces().size() != 1) {
        r.error = "Every loft sketch must have exactly one closed profile (sketch " + std::to_string(i + 1) + " has " +
                  std::to_string(s ? s->namedFaces().size() : 0) + ")";
        return r;
      }
      const TopoDS_Wire outer = BRepTools::OuterWire(s->namedFaces().front().second);
      if (outer.IsNull()) {
        r.error = "Loft sketch " + std::to_string(i + 1) + " has no outer boundary";
        return r;
      }
      mk.AddWire(outer);
      if (i == 0) {
        TopTools_IndexedMapOfShape es;
        TopExp::MapShapes(outer, TopAbs_EDGE, es);
        for (const auto& [n, e] : s->namedEdges())
          if (es.Contains(e)) firstEdges.emplace_back(n, e);
      }
    }
    mk.CheckCompatibility(true);
    mk.Build();
    if (!mk.IsDone()) {
      r.error = "OCCT could not build the loft (do the sections cross each other?)";
      return r;
    }
    NamedShape out(unwrapSingle(mk.Shape()));
    TopTools_IndexedMapOfShape resultFaces;
    TopExp::MapShapes(out.shape(), TopAbs_FACE, resultFaces);
    if (auto f = firstFace(mk.FirstShape()); !f.IsNull() && resultFaces.Contains(f)) out.nameFace(tag + ".Start", f);
    if (auto f = firstFace(mk.LastShape()); !f.IsNull() && resultFaces.Contains(f)) out.nameFace(tag + ".End", f);
    for (const auto& [n, e] : firstEdges) {
      const TopoDS_Shape g = mk.GeneratedFace(e);
      if (!g.IsNull() && g.ShapeType() == TopAbs_FACE && resultFaces.Contains(g)) out.nameFace(tag + "." + n, TopoDS::Face(g));
    }
    if (!isValidSolid(out.shape())) {
      r.error = "The loft gives an invalid solid";
      return r;
    }
    r.shape = out;
  } catch (const Standard_Failure& e) {
    r.error = std::string("Loft kernel exception: ") + e.GetMessageString();
  }
  return r;
}

OpResult shellSolid(const NamedShape& body, const std::vector<std::string>& openRefs, double thickness, const std::string& tag) {
  OpResult r;
  if (body.isNull()) {
    r.error = "No input body";
    return r;
  }
  if (thickness <= Precision::Confusion()) {
    r.error = "Shell thickness must be positive";
    return r;
  }
  std::vector<TopoDS_Face> open;
  if (!resolveFaces(body, openRefs, open, r.error)) return r;
  try {
    TopTools_ListOfShape closing;
    for (const auto& f : open) closing.Append(f);
    BRepOffsetAPI_MakeThickSolid mk;
    mk.MakeThickSolidByJoin(body.shape(), closing, -thickness, 1e-3, BRepOffset_Skin, false, false, GeomAbs_Intersection);
    mk.Build();
    if (!mk.IsDone()) {
      r.error = "Shell failed (the wall is thicker than the part allows?)";
      return r;
    }
    NamedShape named = NamedShape::propagate(body, mk, tag);
    TopTools_IndexedMapOfShape resultFaces;
    TopExp::MapShapes(mk.Shape(), TopAbs_FACE, resultFaces);
    // Removed faces lose their names; what OCCT reports as their successor
    // (the rim of the opening) is <tag>.Rim.<face>.
    NamedShape out(named.shape());
    auto isOpen = [&](const std::string& n) {
      for (const auto& o : openRefs)
        if (n == o || n.rfind(o + "#", 0) == 0) return true;
      return false;
    };
    for (const auto& [n, f] : named.namedFaces())
      out.nameFace(isOpen(n) ? tag + ".Rim." + n : n, f);
    for (const auto& [name, face] : body.namedFaces()) {
      const TopTools_ListOfShape& gen = mk.Generated(face);
      int k = 0;
      for (TopTools_ListOfShape::Iterator it(gen); it.More(); it.Next(), ++k)
        if (it.Value().ShapeType() == TopAbs_FACE && resultFaces.Contains(it.Value()))
          out.nameFace(tag + ".Inner." + name + (gen.Extent() > 1 ? "#" + std::to_string(k + 1) : std::string()), TopoDS::Face(it.Value()));
    }
    out = rebaseNames(out, unwrapSingle(out.shape()));
    if (!isValidSolid(out.shape())) {
      r.error = "Shell produced an invalid solid (try a thinner wall)";
      return r;
    }
    r.shape = out;
  } catch (const Standard_Failure& e) {
    r.error = std::string("Shell kernel exception: ") + e.GetMessageString();
  }
  return r;
}

OpResult draftFaces(const NamedShape& body, const std::vector<std::string>& faceRefs, const std::string& neutralRef,
                    double angleDeg, const std::string& tag) {
  OpResult r;
  if (body.isNull()) {
    r.error = "No input body";
    return r;
  }
  if (faceRefs.empty()) {
    r.error = "Draft needs at least one face";
    return r;
  }
  if (!(std::abs(angleDeg) > 1e-6 && std::abs(angleDeg) < 89)) {
    r.error = "Draft angle must be between 0 and 89 degrees";
    return r;
  }
  gp_Pln neutral;
  if (auto err = planeOfFace(body, neutralRef, neutral); !err.empty()) {
    r.error = "Neutral plane: " + err;
    return r;
  }
  std::vector<TopoDS_Face> faces;
  if (!resolveFaces(body, faceRefs, faces, r.error)) return r;
  try {
    BRepOffsetAPI_DraftAngle mk(body.shape());
    const gp_Dir pull = neutral.Axis().Direction();
    for (size_t i = 0; i < faces.size(); ++i) {
      mk.Add(faces[i], pull, angleDeg * M_PI / 180.0, neutral);
      if (!mk.AddDone()) {
        r.error = "Face '" + faceRefs[i] + "' cannot be drafted (it must cross the neutral plane and not be parallel to it)";
        return r;
      }
    }
    mk.Build();
    if (!mk.IsDone()) {
      r.error = "Draft failed";
      return r;
    }
    // DraftAngle reports its history through ModifiedShape(), not Modified().
    NamedShape out(unwrapSingle(mk.Shape()));
    TopTools_IndexedMapOfShape resultFaces;
    TopExp::MapShapes(out.shape(), TopAbs_FACE, resultFaces);
    for (const auto& [name, face] : body.namedFaces()) {
      const TopoDS_Shape m = mk.ModifiedShape(face);
      if (!m.IsNull() && m.ShapeType() == TopAbs_FACE && resultFaces.Contains(m)) out.nameFace(name, TopoDS::Face(m));
    }
    if (!isValidSolid(out.shape())) {
      r.error = "Draft produced an invalid solid";
      return r;
    }
    r.shape = out;
  } catch (const Standard_Failure& e) {
    r.error = std::string("Draft kernel exception: ") + e.GetMessageString();
  }
  return r;
}

NamedShape transformed(const NamedShape& s, const gp_Trsf& t, const std::string& suffix) {
  BRepBuilderAPI_Transform mk(s.shape(), t, true);
  NamedShape out(mk.Shape());
  for (const auto& [name, face] : s.namedFaces()) {
    const TopoDS_Shape m = mk.ModifiedShape(face);
    if (!m.IsNull() && m.ShapeType() == TopAbs_FACE) out.nameFace(name + suffix, TopoDS::Face(m));
  }
  for (const auto& [name, edge] : s.namedEdges()) {
    const TopoDS_Shape m = mk.ModifiedShape(edge);
    if (!m.IsNull() && m.ShapeType() == TopAbs_EDGE) out.nameEdge(name + suffix, m);
  }
  return out;
}

OpResult fuseAll(const std::vector<NamedShape>& shapes) {
  OpResult r;
  if (shapes.empty()) {
    r.error = "Nothing to join";
    return r;
  }
  if (shapes.size() == 1) {
    r.shape = shapes.front();
    return r;
  }
  try {
    TopTools_ListOfShape args, tools;
    args.Append(shapes.front().shape());
    for (size_t i = 1; i < shapes.size(); ++i) tools.Append(shapes[i].shape());
    BRepAlgoAPI_Fuse mk;
    mk.SetArguments(args);
    mk.SetTools(tools);
    mk.Build();
    if (!mk.IsDone() || mk.HasErrors()) {
      r.error = "Joining the bodies failed";
      return r;
    }
    mk.SimplifyResult(true, true);
    std::vector<const NamedShape*> in;
    for (const auto& s : shapes) in.push_back(&s);
    NamedShape merged = NamedShape::merge(in, mk);
    r.shape = rebaseNames(merged, unwrapSingle(merged.shape()));
    if (!isValidSolid(r.shape.shape())) {
      r.error = "Joining the bodies gives an invalid solid";
      r.shape = NamedShape();
    }
  } catch (const Standard_Failure& e) {
    r.error = std::string("Join kernel exception: ") + e.GetMessageString();
  }
  return r;
}

std::string planeOfFace(const NamedShape& body, const std::string& faceRef, gp_Pln& out) {
  auto f = body.resolve(faceRef);
  if (!f || f->ShapeType() != TopAbs_FACE) return "face '" + faceRef + "' not found";
  gp_Ax3 frame;
  if (auto err = planarFaceFrame(body.shape(), TopoDS::Face(*f), frame); !err.empty()) return err;
  out = gp_Pln(frame);
  return {};
}

std::string axisOfRef(const NamedShape& body, const std::string& ref, gp_Ax1& out) {
  auto s = body.resolve(ref);
  if (!s) return "'" + ref + "' not found on the body";
  try {
    if (s->ShapeType() == TopAbs_EDGE) {
      BRepAdaptor_Curve c(TopoDS::Edge(*s));
      if (c.GetType() == GeomAbs_Line) {
        out = gp_Ax1(c.Value(c.FirstParameter()), c.Line().Direction());
        return {};
      }
      if (c.GetType() == GeomAbs_Circle) {
        out = c.Circle().Axis();
        return {};
      }
      return "the edge is neither straight nor round";
    }
    if (s->ShapeType() == TopAbs_FACE) {
      BRepAdaptor_Surface a(TopoDS::Face(*s));
      if (a.GetType() == GeomAbs_Cylinder) {
        out = a.Cylinder().Axis();
        return {};
      }
      if (a.GetType() == GeomAbs_Cone) {
        out = a.Cone().Axis();
        return {};
      }
      return "the face is not cylindrical or conical";
    }
  } catch (const Standard_Failure& e) {
    return e.GetMessageString();
  }
  return "'" + ref + "' is not an edge or face";
}

} // namespace hcad::kernel
