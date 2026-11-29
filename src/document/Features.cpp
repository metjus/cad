#include "document/Features.h"
#include "kernel/Primitives.h"

#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hcad::doc {

// ---------------------------------------------------------------- Box
BoxFeature::BoxFeature(std::string id, std::string w, std::string d, std::string h)
  : Feature(std::move(id), "Box") {
  addParam("Width", "Width (X)", ParamKind::Length, std::move(w));
  addParam("Depth", "Depth (Y)", ParamKind::Length, std::move(d));
  addParam("Height", "Height (Z)", ParamKind::Length, std::move(h));
}

std::string BoxFeature::summary() const {
  char b[128];
  std::snprintf(b, sizeof b, "Box %.2f x %.2f x %.2f mm", value("Width"), value("Depth"), value("Height"));
  return b;
}

std::string BoxFeature::execute(const FeatureContext&) {
  auto r = kernel::makeBox(value("Width"), value("Depth"), value("Height"), id());
  if (!r.ok()) return r.error;
  result.body = r.shape;
  return {};
}

// ---------------------------------------------------------------- Chamfer / Fillet
EdgeBlendFeature::EdgeBlendFeature(std::string id, Kind k, std::string input, std::vector<std::string> refs, std::string size)
  : Feature(std::move(id), k == Kind::Chamfer ? "Chamfer" : "Fillet"), edgeRefs(std::move(refs)), kind(k) {
  setInputId(std::move(input));
  addParam(k == Kind::Chamfer ? "Distance" : "Radius", k == Kind::Chamfer ? "Distance" : "Radius", ParamKind::Length, std::move(size));
}

std::string EdgeBlendFeature::summary() const {
  char b[128];
  std::snprintf(b, sizeof b, "%s %.2f mm on %zu edge(s)", type().c_str(), params_.front().value, edgeRefs.size());
  return b;
}

std::string EdgeBlendFeature::execute(const FeatureContext& ctx) {
  const FeatureResult* in = inputResult(ctx);
  if (!in || in->body.isNull()) return "Input body '" + inputId() + "' is not available";
  auto r = kind == Kind::Chamfer ? kernel::chamferEdges(in->body, edgeRefs, params_.front().value, id())
                                 : kernel::filletEdges(in->body, edgeRefs, params_.front().value, id());
  if (!r.ok()) return r.error;
  result.body = r.shape;
  return {};
}

// ---------------------------------------------------------------- NURBS surface
NurbsSurfaceFeature::NurbsSurfaceFeature(std::string id, std::string su, std::string sv, int cu, int cv, int degree,
                                         std::string ox, std::string oy)
  : Feature(std::move(id), "NURBS Surface") {
  addParam("OriginX", "Origin X", ParamKind::Length, std::move(ox));
  addParam("OriginY", "Origin Y", ParamKind::Length, std::move(oy));
  addParam("SizeU", "Size U", ParamKind::Length, std::move(su));
  addParam("SizeV", "Size V", ParamKind::Length, std::move(sv));
  addParam("CountU", "Control points U", ParamKind::Count, std::to_string(cu));
  addParam("CountV", "Control points V", ParamKind::Count, std::to_string(cv));
  addParam("Degree", "Degree", ParamKind::Count, std::to_string(degree));
}

std::string NurbsSurfaceFeature::summary() const {
  char b[128];
  std::snprintf(b, sizeof b, "NURBS %dx%d poles, degree %d", int(value("CountU")), int(value("CountV")), int(value("Degree")));
  return b;
}

std::string NurbsSurfaceFeature::execute(const FeatureContext&) {
  int cu = static_cast<int>(std::lround(value("CountU")));
  int cv = static_cast<int>(std::lround(value("CountV")));
  int deg = static_cast<int>(std::lround(value("Degree")));
  if (cu < 2 || cv < 2 || cu > 64 || cv > 64) return "Control point counts must be between 2 and 64";
  if (deg < 1 || deg > 9) return "Degree must be between 1 and 9";
  auto def = kernel::NurbsSurfaceDef::planarGrid(cu, cv, value("SizeU"), value("SizeV"), 0.0, deg);
  for (auto& p : def.poles) p.SetCoord(p.X() + value("OriginX"), p.Y() + value("OriginY"), p.Z());
  auto r = kernel::buildNurbsSurface(def, id());
  if (!r.ok()) return r.error;
  result.nurbs = def;
  result.body = r.face;
  return {};
}

// ---------------------------------------------------------------- Control point edit
ControlPointEditFeature::ControlPointEditFeature(std::string id, std::string input, int u_, int v_,
                                                 std::string dx, std::string dy, std::string dz, std::string w)
  : Feature(std::move(id), "Move Control Point"), u(u_), v(v_) {
  setInputId(std::move(input));
  addParam("DX", "Offset X", ParamKind::Length, std::move(dx));
  addParam("DY", "Offset Y", ParamKind::Length, std::move(dy));
  addParam("DZ", "Offset Z", ParamKind::Length, std::move(dz));
  addParam("Weight", "Weight", ParamKind::Scalar, std::move(w));
}

std::string ControlPointEditFeature::summary() const {
  char b[160];
  std::snprintf(b, sizeof b, "Move CP[%d,%d] by (%.2f, %.2f, %.2f) mm", u, v, value("DX"), value("DY"), value("DZ"));
  return b;
}

std::string ControlPointEditFeature::execute(const FeatureContext& ctx) {
  const FeatureResult* in = inputResult(ctx);
  if (!in || !in->nurbs) return "Input '" + inputId() + "' is not a NURBS surface";
  kernel::NurbsSurfaceDef def = *in->nurbs;
  if (u < 0 || v < 0 || u >= def.countU || v >= def.countV)
    return "Control point [" + std::to_string(u) + "," + std::to_string(v) + "] no longer exists in the input surface";
  gp_Pnt& p = def.pole(u, v);
  p.SetCoord(p.X() + value("DX"), p.Y() + value("DY"), p.Z() + value("DZ"));
  double w = value("Weight");
  if (std::abs(w - 1.0) > 1e-12 || !def.weights.empty()) {
    if (def.weights.empty()) def.weights.assign(def.poles.size(), 1.0);
    def.weights[static_cast<size_t>(u * def.countV + v)] = w;
  }
  // Keep the face name of the source surface so references stay stable.
  std::string tag = inputId();
  if (!in->body.namedFaces().empty()) {
    const std::string& n = in->body.namedFaces().front().first;
    tag = n.substr(0, n.rfind(".Surface"));
  }
  auto r = kernel::buildNurbsSurface(def, tag);
  if (!r.ok()) return r.error;
  result.nurbs = def;
  result.body = r.face;
  return {};
}

} // namespace hcad::doc

namespace hcad::doc {

// ---------------------------------------------------------------- Sketch
const char* toString(SketchEntity::Kind k) {
  switch (k) {
  case SketchEntity::Kind::Rectangle: return "Rectangle";
  case SketchEntity::Kind::Circle: return "Circle";
  case SketchEntity::Kind::Polygon: return "Polygon";
  }
  return "Rectangle";
}

SketchFeature::SketchFeature(std::string id, kernel::SketchPlane p, std::string offset)
  : Feature(std::move(id), "Sketch"), plane(p) {
  addParam("Offset", "Plane offset", ParamKind::Length, std::move(offset));
}

std::string SketchFeature::summary() const {
  const std::string where = onFace() ? "a face of " + faceFeature : std::string(kernel::toString(plane));
  return "Sketch on " + where + ", " + std::to_string(entities_.size()) + " profile(s)";
}

std::vector<std::string> SketchFeature::dependencies() const {
  if (onFace()) return {faceFeature};
  return {};
}

gp_Ax3 SketchFeature::frame() const {
  if (!onFace()) return kernel::sketchFrame(plane, value("Offset"));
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
  }
  entities_.push_back(std::move(e));
}

std::string SketchFeature::addRectangle(std::string x, std::string y, std::string w, std::string h) {
  const std::string n = freeName('R');
  addEntityRaw({SketchEntity::Kind::Rectangle, n, 0});
  param(n + ".X")->expression = std::move(x);
  param(n + ".Y")->expression = std::move(y);
  param(n + ".W")->expression = std::move(w);
  param(n + ".H")->expression = std::move(h);
  return n;
}

std::string SketchFeature::addCircle(std::string cx, std::string cy, std::string d) {
  const std::string n = freeName('C');
  addEntityRaw({SketchEntity::Kind::Circle, n, 0});
  param(n + ".X")->expression = std::move(cx);
  param(n + ".Y")->expression = std::move(cy);
  param(n + ".D")->expression = std::move(d);
  return n;
}

std::string SketchFeature::addPolygon(const std::vector<std::pair<std::string, std::string>>& corners) {
  const std::string n = freeName('P');
  addEntityRaw({SketchEntity::Kind::Polygon, n, static_cast<int>(corners.size())});
  for (size_t i = 0; i < corners.size(); ++i) {
    param(n + ".X" + std::to_string(i + 1))->expression = corners[i].first;
    param(n + ".Y" + std::to_string(i + 1))->expression = corners[i].second;
  }
  return n;
}

bool SketchFeature::removeEntity(const std::string& name) {
  auto it = std::find_if(entities_.begin(), entities_.end(), [&](const SketchEntity& e) { return e.name == name; });
  if (it == entities_.end()) return false;
  entities_.erase(it);
  const std::string prefix = name + ".";
  params_.erase(std::remove_if(params_.begin(), params_.end(),
                               [&](const FeatureParam& p) { return p.key.rfind(prefix, 0) == 0; }),
                params_.end());
  return true;
}

std::vector<kernel::Profile2D> SketchFeature::profiles() const {
  std::vector<kernel::Profile2D> out;
  for (const auto& e : entities_) {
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
    }
    out.push_back(std::move(p));
  }
  return out;
}

std::string SketchFeature::execute(const FeatureContext& ctx) {
  if (onFace()) {
    const Feature* body = ctx.findFeature(faceFeature);
    if (!body || body->result.body.isNull()) return "Body '" + faceFeature + "' is not available";
    auto sub = body->result.body.resolve(faceRef);
    if (!sub || sub->ShapeType() != TopAbs_FACE) return "The face this sketch is on (" + faceRef + ") no longer exists";
    if (auto err = kernel::planarFaceFrame(body->result.body.shape(), TopoDS::Face(*sub), faceFrame_); !err.empty()) return err;
  }
  if (entities_.empty()) return {}; // an empty sketch is fine, it just has no faces yet
  for (const auto& e : entities_)
    if (e.kind == SketchEntity::Kind::Rectangle && (std::abs(value(e.name + ".W")) < 1e-6 || std::abs(value(e.name + ".H")) < 1e-6))
      return "Rectangle " + e.name + " needs a non-zero width and height";
  auto r = kernel::makeSketchFaces(frame(), profiles(), id());
  if (!r.ok()) return r.error;
  result.body = r.shape;
  return {};
}

// ---------------------------------------------------------------- Extrude
const char* toString(ExtrudeExtent e) {
  switch (e) {
  case ExtrudeExtent::OneSide: return "One Side";
  case ExtrudeExtent::Symmetric: return "Symmetric";
  case ExtrudeExtent::TwoSides: return "Two Sides";
  }
  return "One Side";
}

bool extrudeExtentFromString(const std::string& s, ExtrudeExtent& out) {
  for (auto e : {ExtrudeExtent::OneSide, ExtrudeExtent::Symmetric, ExtrudeExtent::TwoSides})
    if (s == toString(e)) { out = e; return true; }
  return false;
}

void ExtrudeFeature::setExtent(ExtrudeExtent e, std::string distance2) {
  extent_ = e;
  const bool has = param("Distance2") != nullptr;
  if (e == ExtrudeExtent::TwoSides && !has) addParam("Distance2", "Other side", ParamKind::Length, std::move(distance2));
  if (e != ExtrudeExtent::TwoSides && has)
    params_.erase(std::remove_if(params_.begin(), params_.end(), [](const FeatureParam& p) { return p.key == "Distance2"; }),
                  params_.end());
}

const char* toString(ExtrudeOperation op) {
  switch (op) {
  case ExtrudeOperation::NewBody: return "New Body";
  case ExtrudeOperation::Join: return "Join";
  case ExtrudeOperation::Cut: return "Cut";
  case ExtrudeOperation::Intersect: return "Intersect";
  }
  return "New Body";
}

bool extrudeOperationFromString(const std::string& s, ExtrudeOperation& out) {
  for (auto op : {ExtrudeOperation::NewBody, ExtrudeOperation::Join, ExtrudeOperation::Cut, ExtrudeOperation::Intersect})
    if (s == toString(op)) { out = op; return true; }
  return false;
}

ExtrudeFeature::ExtrudeFeature(std::string id, std::string sketchId, std::string distance, ExtrudeOperation op,
                               std::string target)
  : Feature(std::move(id), "Extrude"), operation(op), targetId(std::move(target)) {
  setInputId(std::move(sketchId));
  addParam("Distance", "Distance", ParamKind::Length, std::move(distance));
}

std::unique_ptr<ExtrudeFeature> ExtrudeFeature::onFace(std::string id, std::string bodyId, std::string ref,
                                                       std::string distance, ExtrudeOperation op) {
  auto f = std::make_unique<ExtrudeFeature>(std::move(id), std::move(bodyId), std::move(distance), op);
  f->faceRef = std::move(ref);
  return f;
}

std::vector<std::string> ExtrudeFeature::dependencies() const {
  auto d = Feature::dependencies();
  if (!isFaceMode() && operation != ExtrudeOperation::NewBody && !targetId.empty()) d.push_back(targetId);
  return d;
}

std::vector<std::string> ExtrudeFeature::consumes() const {
  if (isFaceMode() && operation == ExtrudeOperation::NewBody) return {}; // the body stays
  return dependencies();
}

std::string ExtrudeFeature::passThroughId() const {
  if (isFaceMode()) return operation == ExtrudeOperation::NewBody ? std::string() : inputId();
  return operation == ExtrudeOperation::NewBody ? std::string() : targetId;
}

std::string ExtrudeFeature::summary() const {
  char b[320];
  if (isFaceMode()) {
    std::snprintf(b, sizeof b, "%s face of %s by %.2f mm",
                  operation == ExtrudeOperation::Cut ? "Push" : "Pull", inputId().c_str(), value("Distance"));
    return b;
  }
  if (extent_ == ExtrudeExtent::Symmetric)
    std::snprintf(b, sizeof b, "Extrude %.2f mm both sides (%s%s%s)", value("Distance"), toString(operation),
                  operation == ExtrudeOperation::NewBody ? "" : " with ", targetId.c_str());
  else if (extent_ == ExtrudeExtent::TwoSides)
    std::snprintf(b, sizeof b, "Extrude %.2f / %.2f mm (%s%s%s)", value("Distance"), value("Distance2"), toString(operation),
                  operation == ExtrudeOperation::NewBody ? "" : " with ", targetId.c_str());
  else
    std::snprintf(b, sizeof b, "Extrude %.2f mm (%s%s%s)", value("Distance"), toString(operation),
                  operation == ExtrudeOperation::NewBody ? "" : " with ", targetId.c_str());
  return b;
}

std::string ExtrudeFeature::execute(const FeatureContext& ctx) {
  if (isFaceMode()) {
    const Feature* body = ctx.findFeature(inputId());
    if (!body || body->result.body.isNull()) return "Body '" + inputId() + "' is not available";
    // Cut pushes the face into the material, the others pull it out.
    const double d = operation == ExtrudeOperation::Cut ? -value("Distance") : value("Distance");
    auto tool = kernel::extrudeBodyFace(body->result.body, faceRef, d, id());
    if (!tool.ok()) return tool.error;
    if (operation == ExtrudeOperation::NewBody) {
      result.body = tool.shape;
      return {};
    }
    const auto op = operation == ExtrudeOperation::Join  ? kernel::BooleanOp::Join
                    : operation == ExtrudeOperation::Cut ? kernel::BooleanOp::Cut
                                                         : kernel::BooleanOp::Intersect;
    auto r = kernel::combine(body->result.body, tool.shape, op);
    if (!r.ok()) return r.error;
    result.body = r.shape;
    return {};
  }
  const Feature* f = ctx.findFeature(inputId());
  const auto* sketch = dynamic_cast<const SketchFeature*>(f);
  if (!sketch) return "Extrude needs a sketch as its input";
  if (sketch->result.body.isNull()) return "Sketch '" + inputId() + "' has no profiles";
  if (operation != ExtrudeOperation::NewBody && targetId.empty())
    return std::string(toString(operation)) + " needs a target body";
  double start = 0, length = value("Distance");
  if (extent_ == ExtrudeExtent::Symmetric) {
    if (length <= 0) return "A symmetric extrude needs a positive distance";
    start = -length;
    length *= 2;
  } else if (extent_ == ExtrudeExtent::TwoSides) {
    start = -value("Distance2");
    length = value("Distance") + value("Distance2");
    if (length <= 1e-9) return "The two distances must add up to more than zero";
  }
  auto tool = kernel::extrudeFaces(sketch->result.body, sketch->frame().Direction(), length, id(), start);
  if (!tool.ok()) return tool.error;
  if (operation == ExtrudeOperation::NewBody) {
    result.body = tool.shape;
    return {};
  }
  const Feature* target = ctx.findFeature(targetId);
  if (!target || target->result.body.isNull()) return "Target body '" + targetId + "' is not available";
  const auto op = operation == ExtrudeOperation::Join  ? kernel::BooleanOp::Join
                  : operation == ExtrudeOperation::Cut ? kernel::BooleanOp::Cut
                                                       : kernel::BooleanOp::Intersect;
  auto r = kernel::combine(target->result.body, tool.shape, op);
  if (!r.ok()) return r.error;
  result.body = r.shape;
  return {};
}

// ---------------------------------------------------------------- Revolve
const char* toString(RevolveAxis a) { return a == RevolveAxis::SketchU ? "Sketch U" : "Sketch V"; }

bool revolveAxisFromString(const std::string& s, RevolveAxis& out) {
  if (s == "Sketch U") { out = RevolveAxis::SketchU; return true; }
  if (s == "Sketch V") { out = RevolveAxis::SketchV; return true; }
  return false;
}

RevolveFeature::RevolveFeature(std::string id, std::string sketchId, RevolveAxis a, std::string angle, ExtrudeOperation op,
                               std::string target)
  : Feature(std::move(id), "Revolve"), axis(a), operation(op), targetId(std::move(target)) {
  setInputId(std::move(sketchId));
  addParam("Angle", "Angle (deg)", ParamKind::Angle, std::move(angle));
}

gp_Ax1 RevolveFeature::axisFor(const gp_Ax3& frame, RevolveAxis a) {
  return gp_Ax1(frame.Location(), a == RevolveAxis::SketchU ? frame.XDirection() : frame.YDirection());
}

std::vector<std::string> RevolveFeature::dependencies() const {
  auto d = Feature::dependencies();
  if (operation != ExtrudeOperation::NewBody && !targetId.empty()) d.push_back(targetId);
  return d;
}

std::string RevolveFeature::passThroughId() const { return operation == ExtrudeOperation::NewBody ? std::string() : targetId; }

std::string RevolveFeature::summary() const {
  char b[320];
  std::snprintf(b, sizeof b, "Revolve %.1f deg about %s (%s%s%s)", value("Angle"), toString(axis), toString(operation),
                operation == ExtrudeOperation::NewBody ? "" : " with ", targetId.c_str());
  return b;
}

std::string RevolveFeature::execute(const FeatureContext& ctx) {
  const auto* sketch = dynamic_cast<const SketchFeature*>(ctx.findFeature(inputId()));
  if (!sketch) return "Revolve needs a sketch as its input";
  if (sketch->result.body.isNull()) return "Sketch '" + inputId() + "' has no profiles";
  if (operation != ExtrudeOperation::NewBody && targetId.empty()) return std::string(toString(operation)) + " needs a target body";
  auto tool = kernel::revolveFaces(sketch->result.body, axisFor(sketch->frame(), axis), value("Angle"), id());
  if (!tool.ok()) return tool.error;
  if (operation == ExtrudeOperation::NewBody) {
    result.body = tool.shape;
    return {};
  }
  const Feature* target = ctx.findFeature(targetId);
  if (!target || target->result.body.isNull()) return "Target body '" + targetId + "' is not available";
  const auto op = operation == ExtrudeOperation::Join  ? kernel::BooleanOp::Join
                  : operation == ExtrudeOperation::Cut ? kernel::BooleanOp::Cut
                                                       : kernel::BooleanOp::Intersect;
  auto r = kernel::combine(target->result.body, tool.shape, op);
  if (!r.ok()) return r.error;
  result.body = r.shape;
  return {};
}

} // namespace hcad::doc
