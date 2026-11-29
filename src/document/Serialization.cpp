#include "document/Serialization.h"
#include "document/Features.h"
#include "mesh/MeshAnalysis.h"

#include <nlohmann/json.hpp>

#include <cstring>
#include <fstream>
#include <sstream>

namespace hcad::doc {

using nlohmann::json;

namespace {

constexpr const char* kFormatName = "HybridCAD project";

// ---------------------------------------------------------------- base64
const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string toBase64(const void* data, size_t n) {
  const auto* p = static_cast<const unsigned char*>(data);
  std::string out;
  out.reserve((n + 2) / 3 * 4);
  for (size_t i = 0; i < n; i += 3) {
    const unsigned v = (unsigned(p[i]) << 16) | (i + 1 < n ? unsigned(p[i + 1]) << 8 : 0u) | (i + 2 < n ? p[i + 2] : 0u);
    out += kB64[(v >> 18) & 63];
    out += kB64[(v >> 12) & 63];
    out += i + 1 < n ? kB64[(v >> 6) & 63] : '=';
    out += i + 2 < n ? kB64[v & 63] : '=';
  }
  return out;
}

bool fromBase64(const std::string& s, std::vector<unsigned char>& out) {
  int dec[256];
  for (int& d : dec) d = -1;
  for (int i = 0; i < 64; ++i) dec[static_cast<unsigned char>(kB64[i])] = i;
  out.clear();
  out.reserve(s.size() / 4 * 3);
  unsigned v = 0;
  int bits = 0;
  for (char c : s) {
    if (c == '=') break;
    const int d = dec[static_cast<unsigned char>(c)];
    if (d < 0) return false;
    v = (v << 6) | unsigned(d);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<unsigned char>((v >> bits) & 0xFF));
    }
  }
  return true;
}

// ---------------------------------------------------------------- features
json featureToJson(const Feature& f) {
  json j;
  j["type"] = f.type();
  j["id"] = f.id();
  if (!f.inputId().empty()) j["input"] = f.inputId();
  if (f.suppressed) j["suppressed"] = true;
  json params = json::object();
  for (const auto& p : f.params()) params[p.key] = p.expression;
  j["params"] = params;

  if (const auto* e = dynamic_cast<const EdgeBlendFeature*>(&f)) {
    j["edges"] = e->edgeRefs;
  } else if (const auto* c = dynamic_cast<const ControlPointEditFeature*>(&f)) {
    j["u"] = c->u;
    j["v"] = c->v;
  } else if (const auto* s = dynamic_cast<const SketchFeature*>(&f)) {
    j["plane"] = kernel::toString(s->plane);
    if (s->onFace()) j["face"] = json{{"feature", s->faceFeature}, {"ref", s->faceRef}};
    if (s->onPlaneFeature()) j["planeFeature"] = s->planeFeature;
    json ents = json::array();
    for (const auto& en : s->entities()) {
      json je{{"kind", toString(en.kind)}, {"name", en.name}};
      if (en.kind == SketchEntity::Kind::Polygon) je["corners"] = en.corners;
      if (en.construction) je["construction"] = true;
      ents.push_back(je);
    }
    j["entities"] = ents;
    if (!s->constraints().empty()) {
      json cons = json::array();
      for (const auto& c : s->constraints()) {
        json jc{{"name", c.name}, {"type", toString(c.type)}, {"refs", c.refs}};
        if (c.sign < 0) jc["sign"] = -1;
        if (c.type == SketchConstraint::Type::Fix) {
          jc["u"] = c.fixU;
          jc["v"] = c.fixV;
        }
        cons.push_back(jc);
      }
      j["constraints"] = cons;
    }
    if (!s->locked.empty()) j["locked"] = std::vector<std::string>(s->locked.begin(), s->locked.end());
  } else if (const auto* x = dynamic_cast<const ExtrudeFeature*>(&f)) {
    j["operation"] = toString(x->operation);
    if (!x->targetId.empty()) j["target"] = x->targetId;
    if (x->isFaceMode()) j["face"] = x->faceRef;
    if (x->extent() != ExtrudeExtent::OneSide) j["extent"] = toString(x->extent());
  } else if (const auto* rv = dynamic_cast<const RevolveFeature*>(&f)) {
    j["axis"] = toString(rv->axis);
    if (!rv->axisRef.empty()) j["axisRef"] = rv->axisRef;
    j["operation"] = toString(rv->operation);
    if (!rv->targetId.empty()) j["target"] = rv->targetId;
  } else if (const auto* sw = dynamic_cast<const SweepFeature*>(&f)) {
    j["path"] = sw->pathSketch;
    j["operation"] = toString(sw->operation);
    if (!sw->targetId.empty()) j["target"] = sw->targetId;
  } else if (const auto* lo = dynamic_cast<const LoftFeature*>(&f)) {
    j["sections"] = lo->sections;
    if (lo->ruled) j["ruled"] = true;
    j["operation"] = toString(lo->operation);
    if (!lo->targetId.empty()) j["target"] = lo->targetId;
  } else if (const auto* sh = dynamic_cast<const ShellFeature*>(&f)) {
    j["openFaces"] = sh->openFaces;
  } else if (const auto* dr = dynamic_cast<const DraftFeature*>(&f)) {
    j["faces"] = dr->faces;
    j["neutral"] = dr->neutralFace;
  } else if (const auto* cb = dynamic_cast<const CombineFeature*>(&f)) {
    j["tool"] = cb->toolId;
    j["operation"] = toString(cb->operation);
    if (cb->keepTool) j["keepTool"] = true;
  } else if (const auto* cp = dynamic_cast<const ConstructionPlaneFeature*>(&f)) {
    if (cp->mode == ConstructionPlaneFeature::Mode::Face) {
      j["face"] = json{{"feature", cp->bodyId}, {"ref", cp->faceRef}};
    } else {
      j["plane"] = kernel::toString(cp->plane);
      j["tiltAxis"] = std::string(1, cp->tiltAxis);
    }
  } else if (const auto* ca = dynamic_cast<const ConstructionAxisFeature*>(&f)) {
    if (ca->bodyId.empty()) j["axis"] = std::string(1, ca->standard);
    else j["ref"] = json{{"feature", ca->bodyId}, {"ref", ca->ref}};
  } else if (const auto* pt = dynamic_cast<const PatternFeature*>(&f)) {
    j["axis"] = pt->axis;
    if (!pt->sourceFeature.empty()) j["source"] = pt->sourceFeature;
  } else if (const auto* mi = dynamic_cast<const MirrorFeature*>(&f)) {
    j["plane"] = mi->plane;
    if (!mi->sourceFeature.empty()) j["source"] = mi->sourceFeature;
  }
  return j;
}


std::unique_ptr<Feature> featureFromJson(const json& j, std::string& err) {
  const std::string type = j.value("type", "");
  const std::string id = j.value("id", "");
  const std::string input = j.value("input", "");
  if (id.empty()) { err = "A feature has no id"; return nullptr; }
  std::unique_ptr<Feature> f;
  if (type == "Box") {
    f = std::make_unique<BoxFeature>(id, "10 mm", "10 mm", "10 mm");
  } else if (type == "Chamfer" || type == "Fillet") {
    f = std::make_unique<EdgeBlendFeature>(id, type == "Chamfer" ? EdgeBlendFeature::Kind::Chamfer : EdgeBlendFeature::Kind::Fillet,
                                           input, j.value("edges", std::vector<std::string>{}), "1 mm");
  } else if (type == "NURBS Surface") {
    f = std::make_unique<NurbsSurfaceFeature>(id, "10 mm", "10 mm", 4, 4, 3);
  } else if (type == "Move Control Point") {
    f = std::make_unique<ControlPointEditFeature>(id, input, j.value("u", 0), j.value("v", 0), "0", "0", "0");
  } else if (type == "Sketch") {
    kernel::SketchPlane plane;
    if (!kernel::sketchPlaneFromString(j.value("plane", ""), plane)) { err = id + ": unknown sketch plane"; return nullptr; }
    auto s = std::make_unique<SketchFeature>(id, plane);
    if (j.contains("face")) {
      s->faceFeature = j["face"].value("feature", "");
      s->faceRef = j["face"].value("ref", "");
      if (s->faceFeature.empty() || s->faceRef.empty()) { err = id + ": incomplete sketch face reference"; return nullptr; }
    }
    for (const auto& je : j.value("entities", json::array())) {
      SketchEntity e;
      const std::string kind = je.value("kind", "");
      if (kind == "Rectangle") e.kind = SketchEntity::Kind::Rectangle;
      else if (kind == "Circle") e.kind = SketchEntity::Kind::Circle;
      else if (kind == "Polygon") e.kind = SketchEntity::Kind::Polygon;
      else if (kind == "Line") e.kind = SketchEntity::Kind::Line;
      else if (kind == "Arc") e.kind = SketchEntity::Kind::Arc;
      else { err = id + ": unknown sketch entity '" + kind + "'"; return nullptr; }
      e.name = je.value("name", "");
      e.corners = je.value("corners", 0);
      e.construction = je.value("construction", false);
      s->addEntityRaw(e);
    }
    s->planeFeature = j.value("planeFeature", "");
    for (const auto& jc : j.value("constraints", json::array())) {
      SketchConstraint c;
      c.name = jc.value("name", "");
      if (!sketchConstraintTypeFromString(jc.value("type", ""), c.type)) { err = id + ": unknown sketch constraint '" + jc.value("type", "") + "'"; return nullptr; }
      c.refs = jc.value("refs", std::vector<std::string>{});
      c.sign = jc.value("sign", 1.0) < 0 ? -1 : 1;
      c.fixU = jc.value("u", 0.0);
      c.fixV = jc.value("v", 0.0);
      if (c.name.empty()) { err = id + ": a sketch constraint has no name"; return nullptr; }
      s->addConstraintRaw(c);
    }
    for (const auto& k : j.value("locked", std::vector<std::string>{})) s->locked.insert(k);
    f = std::move(s);
  } else if (type == "Extrude") {
    ExtrudeOperation op = ExtrudeOperation::NewBody;
    if (!extrudeOperationFromString(j.value("operation", "New Body"), op)) { err = id + ": unknown extrude operation"; return nullptr; }
    auto x = std::make_unique<ExtrudeFeature>(id, input, "10 mm", op, j.value("target", ""));
    x->faceRef = j.value("face", "");
    ExtrudeExtent ext = ExtrudeExtent::OneSide;
    if (!extrudeExtentFromString(j.value("extent", "One Side"), ext)) { err = id + ": unknown extrude extent"; return nullptr; }
    x->setExtent(ext);
    f = std::move(x);
  } else if (type == "Revolve") {
    ExtrudeOperation op = ExtrudeOperation::NewBody;
    if (!extrudeOperationFromString(j.value("operation", "New Body"), op)) { err = id + ": unknown revolve operation"; return nullptr; }
    RevolveAxis ax;
    if (!revolveAxisFromString(j.value("axis", ""), ax)) { err = id + ": unknown revolve axis"; return nullptr; }
    auto rv = std::make_unique<RevolveFeature>(id, input, ax, "360", op, j.value("target", ""));
    rv->axisRef = j.value("axisRef", "");
    f = std::move(rv);
  } else if (type == "Sweep" || type == "Loft" || type == "Combine") {
    ExtrudeOperation op = ExtrudeOperation::NewBody;
    if (!extrudeOperationFromString(j.value("operation", "New Body"), op)) { err = id + ": unknown operation"; return nullptr; }
    if (type == "Sweep") f = std::make_unique<SweepFeature>(id, input, j.value("path", ""), op, j.value("target", ""));
    else if (type == "Loft")
      f = std::make_unique<LoftFeature>(id, j.value("sections", std::vector<std::string>{}), j.value("ruled", false), op, j.value("target", ""));
    else f = std::make_unique<CombineFeature>(id, input, j.value("tool", ""), op, j.value("keepTool", false));
  } else if (type == "Shell") {
    f = std::make_unique<ShellFeature>(id, input, j.value("openFaces", std::vector<std::string>{}), "1 mm");
  } else if (type == "Draft") {
    f = std::make_unique<DraftFeature>(id, input, j.value("faces", std::vector<std::string>{}), j.value("neutral", ""), "1 deg");
  } else if (type == "Construction Plane") {
    if (j.contains("face")) {
      f = ConstructionPlaneFeature::onFace(id, j["face"].value("feature", ""), j["face"].value("ref", ""), "0 mm");
    } else {
      kernel::SketchPlane plane;
      if (!kernel::sketchPlaneFromString(j.value("plane", ""), plane)) { err = id + ": unknown plane"; return nullptr; }
      auto cp = std::make_unique<ConstructionPlaneFeature>(id, plane);
      const std::string t = j.value("tiltAxis", "U");
      cp->tiltAxis = t == "V" ? 'V' : 'U';
      f = std::move(cp);
    }
  } else if (type == "Construction Axis") {
    if (j.contains("ref")) f = std::make_unique<ConstructionAxisFeature>(id, j["ref"].value("feature", ""), j["ref"].value("ref", ""));
    else {
      const std::string a = j.value("axis", "Z");
      if (a != "X" && a != "Y" && a != "Z") { err = id + ": unknown axis"; return nullptr; }
      f = std::make_unique<ConstructionAxisFeature>(id, a[0]);
    }
  } else if (type == "Linear Pattern" || type == "Circular Pattern") {
    f = std::make_unique<PatternFeature>(id, type == "Linear Pattern" ? PatternFeature::Kind::Linear : PatternFeature::Kind::Circular, input,
                                         j.value("axis", "X"), "2", "10", j.value("source", ""));
  } else if (type == "Mirror") {
    f = std::make_unique<MirrorFeature>(id, input, j.value("plane", "YZ"), j.value("source", ""));
  } else {
    err = "Unknown feature type '" + type + "' (" + id + "). The file was probably made by a newer HybridCAD.";
    return nullptr;
  }
  f->setInputId(input);
  f->suppressed = j.value("suppressed", false);
  if (j.contains("params")) {
    for (const auto& [key, expr] : j["params"].items()) {
      FeatureParam* p = f->param(key);
      if (!p) { err = id + ": unknown parameter '" + key + "'"; return nullptr; }
      p->expression = expr.get<std::string>();
    }
  }
  return f;
}

// ---------------------------------------------------------------- meshes
json meshToJson(const MeshReference& m, bool withData) {
  json j{{"id", m.id}, {"name", m.mesh ? m.mesh->name : ""}, {"sourcePath", m.sourcePath},
         {"format", m.format}, {"visible", m.visible}};
  if (withData && m.mesh) {
    // Little-endian float64 xyz triples and uint32 index triples.
    j["vertexCount"] = m.mesh->vertices.size();
    j["triangleCount"] = m.mesh->triangles.size();
    j["vertices"] = toBase64(m.mesh->vertices.data(), m.mesh->vertices.size() * sizeof(mesh::Vec3));
    j["triangles"] = toBase64(m.mesh->triangles.data(), m.mesh->triangles.size() * sizeof(mesh::Tri));
  }
  return j;
}

bool meshFromJson(const json& j, MeshReference& m, std::string& err) {
  m.id = j.value("id", "");
  m.sourcePath = j.value("sourcePath", "");
  m.format = j.value("format", "");
  m.visible = j.value("visible", true);
  auto tm = std::make_shared<mesh::TriMesh>();
  tm->name = j.value("name", "");
  const size_t nv = j.value("vertexCount", size_t(0)), nt = j.value("triangleCount", size_t(0));
  std::vector<unsigned char> buf;
  if (!fromBase64(j.value("vertices", ""), buf) || buf.size() != nv * sizeof(mesh::Vec3)) {
    err = "Mesh " + m.id + ": vertex data is damaged";
    return false;
  }
  tm->vertices.resize(nv);
  if (nv) std::memcpy(tm->vertices.data(), buf.data(), buf.size());
  if (!fromBase64(j.value("triangles", ""), buf) || buf.size() != nt * sizeof(mesh::Tri)) {
    err = "Mesh " + m.id + ": triangle data is damaged";
    return false;
  }
  tm->triangles.resize(nt);
  if (nt) std::memcpy(tm->triangles.data(), buf.data(), buf.size());
  for (const auto& t : tm->triangles)
    for (auto i : t)
      if (i >= nv) { err = "Mesh " + m.id + ": triangle index out of range"; return false; }
  m.report = mesh::analyzeMesh(*tm);
  m.mesh = std::move(tm);
  return true;
}

// ---------------------------------------------------------------- images
json imageToJson(const ReferenceImage& im, bool withData) {
  json j{{"id", im.id}, {"name", im.name}, {"pixelWidth", im.pixelWidth}, {"pixelHeight", im.pixelHeight},
         {"plane", kernel::toString(im.plane)}, {"offset", im.offset}, {"centerU", im.centerU}, {"centerV", im.centerV},
         {"width", im.width}, {"opacity", im.opacity}, {"visible", im.visible}};
  if (withData && im.data) j["data"] = toBase64(im.data->data(), im.data->size());
  return j;
}

bool imageFromJson(const json& j, ReferenceImage& im, std::string& err) {
  im.id = j.value("id", "");
  im.name = j.value("name", "");
  im.pixelWidth = j.value("pixelWidth", 0);
  im.pixelHeight = j.value("pixelHeight", 0);
  if (!kernel::sketchPlaneFromString(j.value("plane", "XY"), im.plane)) { err = "Image " + im.id + ": unknown plane"; return false; }
  im.offset = j.value("offset", 0.0);
  im.centerU = j.value("centerU", 0.0);
  im.centerV = j.value("centerV", 0.0);
  im.width = j.value("width", 100.0);
  im.opacity = j.value("opacity", 0.5);
  im.visible = j.value("visible", true);
  auto buf = std::make_shared<std::vector<unsigned char>>();
  if (!fromBase64(j.value("data", ""), *buf) || buf->empty()) { err = "Image " + im.id + ": picture data is damaged"; return false; }
  im.data = std::move(buf);
  return true;
}

json documentToJson(const Document& doc, bool includeMeshes, const std::string& appVersion) {
  json j;
  j["format"] = kFormatName;
  j["formatVersion"] = kProjectFormatVersion;
  if (!appVersion.empty()) j["appVersion"] = appVersion;
  json params = json::array();
  for (const auto& p : doc.parameters().parameters())
    params.push_back({{"name", p.name}, {"expression", p.expression}, {"comment", p.comment}});
  j["parameters"] = params;
  j["rollback"] = doc.rollbackIndex();
  json feats = json::array();
  for (const auto& f : doc.features()) feats.push_back(featureToJson(*f));
  j["features"] = feats;
  json meshes = json::array();
  for (const auto& m : doc.meshes()) meshes.push_back(meshToJson(m, includeMeshes));
  j["meshes"] = meshes;
  if (!doc.images().empty()) {
    json images = json::array();
    for (const auto& im : doc.images()) images.push_back(imageToJson(im, includeMeshes));
    j["images"] = images;
  }
  return j;
}

std::string documentFromJson(Document& out, const json& j, bool readMeshes) {
  if (j.value("format", "") != kFormatName) return "This is not a HybridCAD project file";
  const int ver = j.value("formatVersion", 0);
  if (ver < 1) return "The project file has no valid format version";
  if (ver > kProjectFormatVersion)
    return "The project was saved by a newer HybridCAD (format " + std::to_string(ver) + "). Please update the app.";
  Document doc;
  for (const auto& p : j.value("parameters", json::array())) {
    auto err = doc.parameters().add(p.value("name", ""), p.value("expression", ""), p.value("comment", ""));
    if (!err.empty()) return "Parameter '" + p.value("name", "") + "': " + err;
  }
  for (const auto& jf : j.value("features", json::array())) {
    std::string err;
    auto f = featureFromJson(jf, err);
    if (!f) return err;
    if (doc.feature(f->id())) return "Duplicate feature id '" + f->id() + "'";
    doc.addFeature(std::move(f));
  }
  const int rb = j.value("rollback", -1);
  doc.setRollbackIndex(rb >= 0 && rb < static_cast<int>(doc.features().size()) - 1 ? rb : -1);
  if (readMeshes) {
    for (const auto& jm : j.value("meshes", json::array())) {
      MeshReference m;
      std::string err;
      if (!meshFromJson(jm, m, err)) return err;
      doc.meshes().push_back(std::move(m));
    }
    for (const auto& ji : j.value("images", json::array())) {
      ReferenceImage im;
      std::string err;
      if (!imageFromJson(ji, im, err)) return err;
      doc.images().push_back(std::move(im));
    }
  }
  out = std::move(doc);
  return {};
}

} // namespace

std::string featureFingerprint(const Feature& f) { return featureToJson(f).dump(); }

std::string toJsonText(const Document& doc, bool includeMeshes, const std::string& appVersion) {
  return documentToJson(doc, includeMeshes, appVersion).dump(includeMeshes ? 1 : -1);
}

std::string fromJsonText(Document& doc, const std::string& text) {
  try {
    return documentFromJson(doc, json::parse(text), true);
  } catch (const std::exception& e) {
    return std::string("The project file is damaged: ") + e.what();
  }
}

std::string saveProject(const Document& doc, const std::filesystem::path& path, const std::string& appVersion) {
  namespace fs = std::filesystem;
  const fs::path tmp = path.string() + ".saving";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return "Cannot write " + tmp.string();
    f << toJsonText(doc, true, appVersion);
    f.flush();
    if (!f) return "Writing " + tmp.string() + " failed (disk full?)";
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return "Cannot replace " + path.string() + ": " + ec.message();
  }
  return {};
}

std::string loadProject(Document& doc, const std::filesystem::path& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return "Cannot open " + path.string();
  std::stringstream ss;
  ss << f.rdbuf();
  return fromJsonText(doc, ss.str());
}

// ---------------------------------------------------------------- undo
DocumentSnapshot takeSnapshot(const Document& doc, std::string label) {
  return {toJsonText(doc, false), doc.meshes(), doc.images(), std::move(label)};
}

std::string restoreSnapshot(Document& doc, const DocumentSnapshot& s) {
  try {
    Document tmp;
    auto err = documentFromJson(tmp, json::parse(s.json), false);
    if (!err.empty()) return err;
    tmp.meshes() = s.meshes;
    tmp.images() = s.images;
    doc = std::move(tmp);
    return {};
  } catch (const std::exception& e) {
    return e.what();
  }
}

void UndoStack::record(const Document& before, std::string label) {
  undo_.push_back(takeSnapshot(before, std::move(label)));
  if (undo_.size() > limit_) undo_.erase(undo_.begin());
  redo_.clear();
}

bool UndoStack::undo(Document& doc) {
  if (undo_.empty()) return false;
  DocumentSnapshot s = std::move(undo_.back());
  undo_.pop_back();
  redo_.push_back(takeSnapshot(doc, s.label));
  return restoreSnapshot(doc, s).empty();
}

bool UndoStack::revertLast(Document& doc) {
  if (undo_.empty()) return false;
  DocumentSnapshot s = std::move(undo_.back());
  undo_.pop_back();
  return restoreSnapshot(doc, s).empty();
}

bool UndoStack::redo(Document& doc) {
  if (redo_.empty()) return false;
  DocumentSnapshot s = std::move(redo_.back());
  redo_.pop_back();
  undo_.push_back(takeSnapshot(doc, s.label));
  return restoreSnapshot(doc, s).empty();
}

} // namespace hcad::doc
