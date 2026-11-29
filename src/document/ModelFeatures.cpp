// Phase 4 / 5 modelling steps: sweep, loft, shell, draft, combine,
// construction planes and axes, patterns and mirror.
#include "document/Features.h"
#include "kernel/Advanced.h"

#include <gp_Ax2.hxx>
#include <gp_Pln.hxx>

#include <cmath>
#include <cstdio>

namespace hcad::doc {

namespace {

kernel::BooleanOp booleanOf(ExtrudeOperation op) {
  return op == ExtrudeOperation::Cut ? kernel::BooleanOp::Cut
         : op == ExtrudeOperation::Intersect ? kernel::BooleanOp::Intersect
                                             : kernel::BooleanOp::Join;
}

// Applies a NewBody / Join / Cut / Intersect step: `tool` alone or combined
// with the target body.
std::string finish(Feature& f, const FeatureContext& ctx, const kernel::NamedShape& tool, ExtrudeOperation op,
                   const std::string& targetId) {
  f.result.tool = tool;
  if (op == ExtrudeOperation::NewBody) {
    f.result.body = tool;
    return {};
  }
  if (targetId.empty()) return std::string(toString(op)) + " needs a target body";
  const Feature* target = ctx.findFeature(targetId);
  if (!target || target->result.body.isNull()) return "Target body '" + targetId + "' is not available";
  auto r = kernel::combine(target->result.body, tool, booleanOf(op));
  if (!r.ok()) return r.error;
  f.result.body = r.shape;
  return {};
}

// The tool an earlier step added or removed, and how it was applied.
std::string toolOf(const FeatureContext& ctx, const std::string& id, kernel::NamedShape& tool, ExtrudeOperation& op) {
  const Feature* f = ctx.findFeature(id);
  if (!f) return "Step '" + id + "' does not exist";
  op = ExtrudeOperation::Join;
  if (auto* x = dynamic_cast<const ExtrudeFeature*>(f)) op = x->operation;
  else if (auto* r = dynamic_cast<const RevolveFeature*>(f)) op = r->operation;
  else if (auto* s = dynamic_cast<const SweepFeature*>(f)) op = s->operation;
  else if (auto* l = dynamic_cast<const LoftFeature*>(f)) op = l->operation;
  else return "Step '" + id + "' cannot be repeated (only extrude, revolve, sweep and loft steps can)";
  if (op == ExtrudeOperation::NewBody) op = ExtrudeOperation::Join;
  if (op == ExtrudeOperation::Intersect) return "An intersecting step cannot be repeated";
  tool = f->result.tool.isNull() ? f->result.body : f->result.tool;
  if (tool.isNull()) return "Step '" + id + "' has no result to repeat";
  return {};
}

std::string sketchPlaneName(kernel::SketchPlane p) { return kernel::toString(p); }

} // namespace

// ---------------------------------------------------------------- axis / plane specs
std::string resolveAxis(const FeatureContext& ctx, const std::string& spec, gp_Ax1& out) {
  if (spec == "X" || spec == "Y" || spec == "Z") {
    out = gp_Ax1(gp_Pnt(0, 0, 0), spec == "X" ? gp_Dir(1, 0, 0) : spec == "Y" ? gp_Dir(0, 1, 0) : gp_Dir(0, 0, 1));
    return {};
  }
  const Feature* f = ctx.findFeature(spec);
  if (!f) return "Axis '" + spec + "' does not exist";
  if (!f->result.axis) return "'" + spec + "' is not an axis";
  out = *f->result.axis;
  return {};
}

std::string resolvePlane(const FeatureContext& ctx, const std::string& spec, const kernel::NamedShape* body, gp_Ax3& out) {
  kernel::SketchPlane sp;
  if (kernel::sketchPlaneFromString(spec, sp)) {
    out = kernel::sketchFrame(sp, 0);
    return {};
  }
  if (spec.rfind("Face:", 0) == 0) {
    if (!body || body->isNull()) return "No body for the mirror face";
    gp_Pln pln;
    if (auto err = kernel::planeOfFace(*body, spec.substr(5), pln); !err.empty()) return "Mirror face: " + err;
    out = pln.Position();
    return {};
  }
  const Feature* f = ctx.findFeature(spec);
  if (!f) return "Plane '" + spec + "' does not exist";
  if (!f->result.plane) return "'" + spec + "' is not a plane";
  out = *f->result.plane;
  return {};
}

// ---------------------------------------------------------------- Sweep
SweepFeature::SweepFeature(std::string id, std::string profile, std::string path, ExtrudeOperation op, std::string target)
  : Feature(std::move(id), "Sweep"), pathSketch(std::move(path)), operation(op), targetId(std::move(target)) {
  setInputId(std::move(profile));
}

std::vector<std::string> SweepFeature::dependencies() const {
  auto d = Feature::dependencies();
  if (!pathSketch.empty()) d.push_back(pathSketch);
  if (operation != ExtrudeOperation::NewBody && !targetId.empty()) d.push_back(targetId);
  return d;
}

std::vector<std::string> SweepFeature::consumes() const {
  auto d = dependencies();
  return d;
}

std::string SweepFeature::passThroughId() const { return operation == ExtrudeOperation::NewBody ? std::string() : targetId; }

std::string SweepFeature::summary() const {
  return "Sweep " + inputId() + " along " + pathSketch + " (" + toString(operation) +
         (operation == ExtrudeOperation::NewBody ? "" : " with " + targetId) + ")";
}

std::string SweepFeature::execute(const FeatureContext& ctx) {
  const auto* profile = dynamic_cast<const SketchFeature*>(ctx.findFeature(inputId()));
  if (!profile) return "Sweep needs a profile sketch";
  if (profile->result.body.isNull()) return "Sketch '" + inputId() + "' has no closed profiles";
  const auto* path = dynamic_cast<const SketchFeature*>(ctx.findFeature(pathSketch));
  if (!path) return "Sweep needs a path sketch";
  TopoDS_Wire wire;
  if (auto err = path->pathWire(wire); !err.empty()) return "Path " + pathSketch + ": " + err;
  auto tool = kernel::sweepFaces(profile->result.body, wire, id());
  if (!tool.ok()) return tool.error;
  return finish(*this, ctx, tool.shape, operation, targetId);
}

// ---------------------------------------------------------------- Loft
LoftFeature::LoftFeature(std::string id, std::vector<std::string> secs, bool r, ExtrudeOperation op, std::string target)
  : Feature(std::move(id), "Loft"), sections(std::move(secs)), ruled(r), operation(op), targetId(std::move(target)) {
  if (!sections.empty()) setInputId(sections.front());
}

std::vector<std::string> LoftFeature::dependencies() const {
  std::vector<std::string> d = sections;
  if (operation != ExtrudeOperation::NewBody && !targetId.empty()) d.push_back(targetId);
  return d;
}

std::string LoftFeature::passThroughId() const { return operation == ExtrudeOperation::NewBody ? std::string() : targetId; }

std::string LoftFeature::summary() const {
  std::string s = "Loft through";
  for (const auto& x : sections) s += " " + x;
  if (ruled) s += " (straight)";
  if (operation != ExtrudeOperation::NewBody) s += std::string(" - ") + toString(operation) + " with " + targetId;
  return s;
}

std::string LoftFeature::execute(const FeatureContext& ctx) {
  if (sections.size() < 2) return "A loft needs at least two sketches";
  std::vector<const kernel::NamedShape*> secs;
  for (const auto& id : sections) {
    const auto* sk = dynamic_cast<const SketchFeature*>(ctx.findFeature(id));
    if (!sk) return "'" + id + "' is not a sketch";
    if (sk->result.body.isNull()) return "Sketch '" + id + "' has no closed profile";
    secs.push_back(&sk->result.body);
  }
  auto tool = kernel::loftSections(secs, ruled, id());
  if (!tool.ok()) return tool.error;
  return finish(*this, ctx, tool.shape, operation, targetId);
}

// ---------------------------------------------------------------- Shell
ShellFeature::ShellFeature(std::string id, std::string input, std::vector<std::string> open, std::string thickness)
  : Feature(std::move(id), "Shell"), openFaces(std::move(open)) {
  setInputId(std::move(input));
  addParam("Thickness", "Wall thickness", ParamKind::Length, std::move(thickness));
}

std::string ShellFeature::summary() const {
  char b[160];
  std::snprintf(b, sizeof b, "Shell %.2f mm, %zu open face(s)", value("Thickness"), openFaces.size());
  return b;
}

std::string ShellFeature::execute(const FeatureContext& ctx) {
  const FeatureResult* in = inputResult(ctx);
  if (!in || in->body.isNull()) return "Input body '" + inputId() + "' is not available";
  auto r = kernel::shellSolid(in->body, openFaces, value("Thickness"), id());
  if (!r.ok()) return r.error;
  result.body = r.shape;
  return {};
}

// ---------------------------------------------------------------- Draft
DraftFeature::DraftFeature(std::string id, std::string input, std::vector<std::string> fs, std::string neutral, std::string angle)
  : Feature(std::move(id), "Draft"), faces(std::move(fs)), neutralFace(std::move(neutral)) {
  setInputId(std::move(input));
  addParam("Angle", "Draft angle (deg)", ParamKind::Angle, std::move(angle));
}

std::string DraftFeature::summary() const {
  char b[200];
  std::snprintf(b, sizeof b, "Draft %.1f deg on %zu face(s) from %s", value("Angle"), faces.size(), neutralFace.c_str());
  return b;
}

std::string DraftFeature::execute(const FeatureContext& ctx) {
  const FeatureResult* in = inputResult(ctx);
  if (!in || in->body.isNull()) return "Input body '" + inputId() + "' is not available";
  auto r = kernel::draftFaces(in->body, faces, neutralFace, value("Angle"), id());
  if (!r.ok()) return r.error;
  result.body = r.shape;
  return {};
}

// ---------------------------------------------------------------- Combine
CombineFeature::CombineFeature(std::string id, std::string target, std::string tool, ExtrudeOperation op, bool keep)
  : Feature(std::move(id), "Combine"), toolId(std::move(tool)), operation(op), keepTool(keep) {
  setInputId(std::move(target));
}

std::vector<std::string> CombineFeature::dependencies() const { return {inputId(), toolId}; }

std::vector<std::string> CombineFeature::consumes() const {
  if (keepTool) return {inputId()};
  return {inputId(), toolId};
}

std::string CombineFeature::summary() const {
  return std::string("Combine ") + inputId() + " " + toString(operation) + " " + toolId + (keepTool ? " (tool kept)" : "");
}

std::string CombineFeature::execute(const FeatureContext& ctx) {
  if (operation == ExtrudeOperation::NewBody) return "Combine needs Join, Cut or Intersect";
  if (toolId == inputId()) return "A body cannot be combined with itself";
  const Feature* a = ctx.findFeature(inputId());
  const Feature* b = ctx.findFeature(toolId);
  if (!a || a->result.body.isNull()) return "Body '" + inputId() + "' is not available";
  if (!b || b->result.body.isNull()) return "Body '" + toolId + "' is not available";
  if (dynamic_cast<const SketchFeature*>(a) || dynamic_cast<const SketchFeature*>(b)) return "Sketches cannot be combined; pick solid bodies";
  auto r = kernel::combine(a->result.body, b->result.body, booleanOf(operation));
  if (!r.ok()) return r.error;
  result.body = r.shape;
  return {};
}

// ---------------------------------------------------------------- Construction plane
ConstructionPlaneFeature::ConstructionPlaneFeature(std::string id, kernel::SketchPlane p, std::string offset, std::string angle)
  : Feature(std::move(id), "Construction Plane"), plane(p) {
  addParam("Offset", "Offset", ParamKind::Length, std::move(offset));
  addParam("Angle", "Tilt (deg)", ParamKind::Angle, std::move(angle));
}

std::unique_ptr<ConstructionPlaneFeature> ConstructionPlaneFeature::onFace(std::string id, std::string body, std::string face,
                                                                           std::string offset) {
  auto f = std::make_unique<ConstructionPlaneFeature>(std::move(id), kernel::SketchPlane::XY, std::move(offset));
  f->mode = Mode::Face;
  f->bodyId = std::move(body);
  f->faceRef = std::move(face);
  return f;
}

std::vector<std::string> ConstructionPlaneFeature::dependencies() const {
  if (mode == Mode::Face && !bodyId.empty()) return {bodyId};
  return {};
}

std::string ConstructionPlaneFeature::summary() const {
  char b[260];
  if (mode == Mode::Face)
    std::snprintf(b, sizeof b, "Plane on %s of %s, offset %.2f mm", faceRef.c_str(), bodyId.c_str(), value("Offset"));
  else if (std::abs(value("Angle")) > 1e-9)
    std::snprintf(b, sizeof b, "Plane %s offset %.2f mm, tilted %.1f deg about %c", sketchPlaneName(plane).c_str(), value("Offset"),
                  value("Angle"), tiltAxis);
  else std::snprintf(b, sizeof b, "Plane %s offset %.2f mm", sketchPlaneName(plane).c_str(), value("Offset"));
  return b;
}

std::string ConstructionPlaneFeature::execute(const FeatureContext& ctx) {
  gp_Ax3 frame;
  if (mode == Mode::Face) {
    const Feature* body = ctx.findFeature(bodyId);
    if (!body || body->result.body.isNull()) return "Body '" + bodyId + "' is not available";
    gp_Pln pln;
    if (auto err = kernel::planeOfFace(body->result.body, faceRef, pln); !err.empty()) return err;
    frame = pln.Position();
    frame.Translate(gp_Vec(frame.Direction()) * value("Offset"));
  } else {
    frame = kernel::sketchFrame(plane, value("Offset"));
    const double a = value("Angle");
    if (std::abs(a) > 1e-12) {
      if (std::abs(a) >= 180) return "Tilt must be between -180 and 180 degrees";
      const gp_Ax1 ax(frame.Location(), tiltAxis == 'V' ? frame.YDirection() : frame.XDirection());
      frame.Rotate(ax, a * M_PI / 180.0);
    }
  }
  result.plane = frame;
  return {};
}

// ---------------------------------------------------------------- Construction axis
ConstructionAxisFeature::ConstructionAxisFeature(std::string id, char axis)
  : Feature(std::move(id), "Construction Axis"), standard(axis) {}

ConstructionAxisFeature::ConstructionAxisFeature(std::string id, std::string body, std::string r)
  : Feature(std::move(id), "Construction Axis"), bodyId(std::move(body)), ref(std::move(r)) {}

std::vector<std::string> ConstructionAxisFeature::dependencies() const {
  if (!bodyId.empty()) return {bodyId};
  return {};
}

std::string ConstructionAxisFeature::summary() const {
  if (bodyId.empty()) return std::string("Axis ") + standard;
  return "Axis through " + ref + " of " + bodyId;
}

std::string ConstructionAxisFeature::execute(const FeatureContext& ctx) {
  gp_Ax1 ax;
  if (bodyId.empty()) {
    if (standard != 'X' && standard != 'Y' && standard != 'Z') return "Unknown standard axis";
    if (auto err = resolveAxis(ctx, std::string(1, standard), ax); !err.empty()) return err;
  } else {
    const Feature* body = ctx.findFeature(bodyId);
    if (!body || body->result.body.isNull()) return "Body '" + bodyId + "' is not available";
    if (auto err = kernel::axisOfRef(body->result.body, ref, ax); !err.empty()) return err;
  }
  result.axis = ax;
  return {};
}

// ---------------------------------------------------------------- Pattern
PatternFeature::PatternFeature(std::string id, Kind k, std::string input, std::string ax, std::string count, std::string step,
                               std::string source)
  : Feature(std::move(id), k == Kind::Linear ? "Linear Pattern" : "Circular Pattern"), kind(k), axis(std::move(ax)),
    sourceFeature(std::move(source)) {
  setInputId(std::move(input));
  addParam("Count", "Count", ParamKind::Count, std::move(count));
  if (k == Kind::Linear) addParam("Spacing", "Spacing", ParamKind::Length, std::move(step));
  else addParam("Angle", "Total angle (deg)", ParamKind::Angle, std::move(step));
}

std::vector<std::string> PatternFeature::dependencies() const {
  std::vector<std::string> d{inputId()};
  if (!sourceFeature.empty() && sourceFeature != inputId()) d.push_back(sourceFeature);
  if (axis != "X" && axis != "Y" && axis != "Z" && !axis.empty()) d.push_back(axis);
  return d;
}

std::string PatternFeature::summary() const {
  char b[260];
  const std::string what = sourceFeature.empty() ? "body" : sourceFeature;
  if (kind == Kind::Linear)
    std::snprintf(b, sizeof b, "Pattern %s: %d x %.2f mm along %s", what.c_str(), int(std::lround(value("Count"))), value("Spacing"),
                  axis.c_str());
  else
    std::snprintf(b, sizeof b, "Pattern %s: %d over %.1f deg about %s", what.c_str(), int(std::lround(value("Count"))), value("Angle"),
                  axis.c_str());
  return b;
}

std::string PatternFeature::execute(const FeatureContext& ctx) {
  const FeatureResult* in = inputResult(ctx);
  if (!in || in->body.isNull()) return "Input body '" + inputId() + "' is not available";
  const double cv = value("Count");
  const int count = static_cast<int>(std::lround(cv));
  if (std::abs(cv - count) > 1e-9 || count < 2 || count > 500) return "Count must be a whole number from 2 to 500";
  gp_Ax1 ax;
  if (auto err = resolveAxis(ctx, axis, ax); !err.empty()) return err;
  std::vector<gp_Trsf> moves;
  if (kind == Kind::Linear) {
    const double s = value("Spacing");
    if (std::abs(s) < 1e-9) return "Spacing must not be zero";
    for (int i = 1; i < count; ++i) {
      gp_Trsf t;
      t.SetTranslation(gp_Vec(ax.Direction()) * (s * i));
      moves.push_back(t);
    }
  } else {
    const double total = value("Angle");
    if (std::abs(total) < 1e-6 || std::abs(total) > 360 + 1e-9) return "Total angle must be between 0 and 360 degrees";
    const double step = std::abs(std::abs(total) - 360) < 1e-9 ? total / count : total / (count - 1);
    for (int i = 1; i < count; ++i) {
      gp_Trsf t;
      t.SetRotation(ax, step * i * M_PI / 180.0);
      moves.push_back(t);
    }
  }
  if (sourceFeature.empty()) {
    std::vector<kernel::NamedShape> parts{in->body};
    for (size_t i = 0; i < moves.size(); ++i) parts.push_back(kernel::transformed(in->body, moves[i], "@" + std::to_string(i + 2)));
    auto r = kernel::fuseAll(parts);
    if (!r.ok()) return r.error;
    result.body = r.shape;
    return {};
  }
  kernel::NamedShape tool;
  ExtrudeOperation op;
  if (auto err = toolOf(ctx, sourceFeature, tool, op); !err.empty()) return err;
  std::vector<kernel::NamedShape> copies;
  for (size_t i = 0; i < moves.size(); ++i) copies.push_back(kernel::transformed(tool, moves[i], "@" + std::to_string(i + 2)));
  auto tools = kernel::fuseAll(copies);
  if (!tools.ok()) return tools.error;
  auto r = kernel::combine(in->body, tools.shape, booleanOf(op));
  if (!r.ok()) return r.error;
  result.body = r.shape;
  result.tool = tools.shape;
  return {};
}

// ---------------------------------------------------------------- Mirror
MirrorFeature::MirrorFeature(std::string id, std::string input, std::string pl, std::string source)
  : Feature(std::move(id), "Mirror"), plane(std::move(pl)), sourceFeature(std::move(source)) {
  setInputId(std::move(input));
}

std::vector<std::string> MirrorFeature::dependencies() const {
  std::vector<std::string> d{inputId()};
  if (!sourceFeature.empty() && sourceFeature != inputId()) d.push_back(sourceFeature);
  kernel::SketchPlane sp;
  if (!plane.empty() && !kernel::sketchPlaneFromString(plane, sp) && plane.rfind("Face:", 0) != 0) d.push_back(plane);
  return d;
}

std::string MirrorFeature::summary() const {
  return "Mirror " + (sourceFeature.empty() ? std::string("body") : sourceFeature) + " about " + plane;
}

std::string MirrorFeature::execute(const FeatureContext& ctx) {
  const FeatureResult* in = inputResult(ctx);
  if (!in || in->body.isNull()) return "Input body '" + inputId() + "' is not available";
  gp_Ax3 frame;
  if (auto err = resolvePlane(ctx, plane, &in->body, frame); !err.empty()) return err;
  gp_Trsf t;
  t.SetMirror(gp_Ax2(frame.Location(), frame.Direction(), frame.XDirection()));
  if (sourceFeature.empty()) {
    auto r = kernel::fuseAll({in->body, kernel::transformed(in->body, t, "@M")});
    if (!r.ok()) return r.error;
    result.body = r.shape;
    return {};
  }
  kernel::NamedShape tool;
  ExtrudeOperation op;
  if (auto err = toolOf(ctx, sourceFeature, tool, op); !err.empty()) return err;
  const kernel::NamedShape m = kernel::transformed(tool, t, "@M");
  auto r = kernel::combine(in->body, m, booleanOf(op));
  if (!r.ok()) return r.error;
  result.body = r.shape;
  result.tool = m;
  return {};
}

} // namespace hcad::doc
