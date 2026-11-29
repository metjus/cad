#include "document/Document.h"
#include "document/Serialization.h"
#include <cstdio>
#include <functional>
#include <cmath>
#include "core/Expression.h"
#include "document/Features.h"
#include "mesh/MeshIO.h"

#include <algorithm>
#include <chrono>
#include <set>

namespace hcad::doc {

std::string Document::nextId(const std::string& prefix) const {
  for (int i = 1;; ++i) {
    std::string id = prefix + std::to_string(i);
    if (!feature(id)) return id;
  }
}

Feature* Document::insertFeature(std::unique_ptr<Feature> f) {
  Feature* raw = f.get();
  if (rollback_ < 0 || rollback_ >= static_cast<int>(features_.size()) - 1) {
    features_.push_back(std::move(f));
    rollback_ = -1;
  } else {
    features_.insert(features_.begin() + rollback_ + 1, std::move(f));
    ++rollback_;
  }
  return raw;
}

bool Document::removeFeature(const std::string& id) {
  const int i = indexOf(id);
  if (i < 0) return false;
  features_.erase(features_.begin() + i);
  if (rollback_ >= i) --rollback_;
  if (rollback_ >= static_cast<int>(features_.size()) - 1) rollback_ = -1;
  return true;
}

int Document::deleteAfterMarker() {
  if (rollback_ < 0) return 0;
  const int n = static_cast<int>(features_.size()) - rollback_ - 1;
  if (n > 0) features_.erase(features_.begin() + rollback_ + 1, features_.end());
  rollback_ = -1;
  return std::max(n, 0);
}

int Document::indexOf(const std::string& id) const {
  for (size_t i = 0; i < features_.size(); ++i)
    if (features_[i]->id() == id) return static_cast<int>(i);
  return -1;
}

void Document::redirectLaterSteps(const std::string& newId, const std::string& oldId) {
  const int at = indexOf(newId);
  if (at < 0 || oldId.empty()) return;
  for (size_t i = static_cast<size_t>(at) + 1; i < features_.size(); ++i)
    features_[i]->replaceBodyDependency(oldId, newId);
}

void Document::clear() {
  params_ = ParameterTable();
  features_.clear();
  meshes_.clear();
  rollback_ = -1;
}

Feature* Document::feature(const std::string& id) {
  for (auto& f : features_) if (f->id() == id) return f.get();
  return nullptr;
}
const Feature* Document::feature(const std::string& id) const {
  for (const auto& f : features_) if (f->id() == id) return f.get();
  return nullptr;
}

RecomputeReport Document::recompute() {
  using clock = std::chrono::steady_clock;
  RecomputeReport rep;
  const auto t0 = clock::now();
  params_.evaluate();

  FeatureContext ctx{[this](const std::string& id) -> const Feature* { return feature(id); }};
  const VariableLookup lookup = [this](const std::string& n) { return params_.value(n); };

  for (size_t i = 0; i < features_.size(); ++i) {
    Feature& f = *features_[i];
    const auto ft0 = clock::now();
    FeatureResult previous = std::move(f.result);
    const FeatureStatus previousStatus = f.status;
    const std::string previousKey = std::move(f.cacheKey);
    f.result.clear();
    f.cacheKey.clear();
    f.error.clear();

    if (rollback_ >= 0 && static_cast<int>(i) > rollback_) { f.status = FeatureStatus::RolledBack; continue; }

    std::string depError;
    for (const auto& dep : f.dependencies()) {
      const int di = indexOf(dep);
      const Feature* d = di >= 0 ? features_[di].get() : nullptr;
      if (!d) depError = "Depends on '" + dep + "', which no longer exists";
      else if (di >= static_cast<int>(i)) depError = "Depends on '" + dep + "', which comes later in the history";
      else if (d->status != FeatureStatus::Ok && d->status != FeatureStatus::Suppressed)
        depError = "Depends on '" + dep + "', which has no valid result";
      if (!depError.empty()) break;
    }
    if (!depError.empty() && !f.suppressed) {
      f.status = FeatureStatus::Error;
      f.error = depError;
      ++rep.failed;
      rep.messages.push_back(f.id() + ": " + f.error);
      continue;
    }
    if (f.suppressed) {
      // A suppressed feature passes its input through unchanged.
      const std::string through = f.passThroughId();
      const Feature* in = through.empty() ? nullptr : feature(through);
      if (in && indexOf(through) < static_cast<int>(i)) {
        f.result = in->result;
        f.cacheKey = "suppressed:" + in->cacheKey; // dependents follow what passes through
      }
      f.status = FeatureStatus::Suppressed;
      continue;
    }

    std::string paramError;
    for (auto& p : f.params()) {
      auto r = evaluateExpression(p.expression, lookup);
      p.error = r.error;
      if (r.ok()) p.value = *r.value;
      else if (paramError.empty()) paramError = p.label + ": " + r.error;
    }
    // Partial recompute: same definition, values and upstream results as
    // last time -> keep the result.
    std::string key;
    if (paramError.empty()) {
      key = featureFingerprint(f);
      char buf[40];
      for (const auto& p : f.params()) {
        std::snprintf(buf, sizeof buf, "|%.17g", p.value);
        key += buf;
      }
      key += "|" + f.cacheExtra();
      for (const auto& dep : f.dependencies())
        if (const Feature* d = feature(dep)) key += "|" + dep + "#" + std::to_string(std::hash<std::string>{}(d->cacheKey));
      if (incremental_ && previousStatus == FeatureStatus::Ok && key == previousKey) {
        f.result = std::move(previous);
        f.status = FeatureStatus::Ok;
        f.cacheKey = key;
        ++rep.reused;
        continue;
      }
    }
    std::string err = paramError.empty() ? f.execute(ctx) : paramError;
    f.lastComputeMs = std::chrono::duration<double, std::milli>(clock::now() - ft0).count();
    if (err.empty()) {
      f.status = FeatureStatus::Ok;
      f.cacheKey = key;
      ++rep.computed;
    } else {
      f.status = FeatureStatus::Error;
      f.error = err;
      f.result.clear();
      ++rep.failed;
      rep.messages.push_back(f.id() + ": " + err);
    }
  }
  rep.totalMs = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
  return rep;
}

std::vector<std::string> Document::parameterUsers(const std::string& name) const {
  std::vector<std::string> out;
  for (const auto& p : params_.parameters())
    if (p.name != name && referencedIdentifiers(p.expression).count(name)) out.push_back(p.name);
  for (const auto& f : features_)
    for (const auto& p : f->params())
      if (referencedIdentifiers(p.expression).count(name)) out.push_back(f->id() + "." + p.key);
  return out;
}

std::string Document::renameParameter(const std::string& from, const std::string& to) {
  if (auto err = params_.rename(from, to); !err.empty()) return err;
  for (const auto& p : params_.parameters()) params_.setExpression(p.name, renameIdentifier(p.expression, from, to));
  for (auto& f : features_)
    for (auto& p : f->params()) p.expression = renameIdentifier(p.expression, from, to);
  return {};
}

std::string Document::removeParameter(const std::string& name) {
  if (!params_.find(name)) return "Parameter '" + name + "' does not exist";
  const auto users = parameterUsers(name);
  if (!users.empty()) {
    std::string list;
    for (size_t i = 0; i < users.size() && i < 5; ++i) list += (i ? ", " : "") + users[i];
    if (users.size() > 5) list += ", ...";
    return "'" + name + "' is still used by " + list;
  }
  params_.remove(name);
  return {};
}

std::vector<const Feature*> Document::tipFeatures() const {
  std::set<std::string> consumed;
  for (const auto& f : features_) {
    // A broken step does not hide its input: the last valid body stays visible.
    if (f->status == FeatureStatus::RolledBack || f->status == FeatureStatus::Error) continue;
    for (const auto& d : f->consumes()) consumed.insert(d);
  }
  std::vector<const Feature*> tips;
  for (const auto& f : features_)
    if (!consumed.count(f->id()) && f->status != FeatureStatus::RolledBack) tips.push_back(f.get());
  return tips;
}

std::string Document::importMesh(const std::string& path, double unitToMm) {
  auto r = mesh::importMesh(path, unitToMm);
  if (!r.ok()) return r.error;
  MeshReference m;
  m.id = "Mesh" + std::to_string(meshes_.size() + 1);
  m.sourcePath = path;
  m.format = r.format;
  m.report = mesh::analyzeMesh(r.mesh);
  m.mesh = std::make_shared<const mesh::TriMesh>(std::move(r.mesh));
  meshes_.push_back(std::move(m));
  return {};
}

void buildDemoDocument(Document& doc) {
  auto& p = doc.parameters();
  p.add("Width", "60 mm", "Overall width of the block");
  p.add("Depth", "40 mm");
  p.add("Height", "Width * 0.5", "Driven by Width");
  p.add("Bevel", "4 mm");

  doc.addFeature(std::make_unique<BoxFeature>("Box1", "Width", "Depth", "Height"));
  doc.addFeature(std::make_unique<EdgeBlendFeature>("Chamfer1", EdgeBlendFeature::Kind::Chamfer, "Box1",
                                                    std::vector<std::string>{"Edge(Box1.Front|Box1.Top)"}, "Bevel"));
  doc.addFeature(std::make_unique<EdgeBlendFeature>("Fillet1", EdgeBlendFeature::Kind::Fillet, "Chamfer1",
                                                    std::vector<std::string>{"Edge(Box1.Back|Box1.Right)"}, "3 mm"));

  auto* surf = doc.addFeature(std::make_unique<NurbsSurfaceFeature>("Surface1", "60 mm", "40 mm", 5, 4, 3, "0 mm", "Depth + 25 mm"));
  (void)surf;
  doc.addFeature(std::make_unique<ControlPointEditFeature>("CPEdit1", "Surface1", 2, 1, "0", "0", "15 mm"));
  doc.addFeature(std::make_unique<ControlPointEditFeature>("CPEdit2", "CPEdit1", 2, 2, "0", "0", "15 mm"));
}

std::string ReferenceImage::calibrate(double au, double av, double bu, double bv, double realMm) {
  const double d = std::hypot(bu - au, bv - av);
  if (d < 1e-6) return "Pick two different points";
  if (!(realMm > 0)) return "The real distance must be bigger than 0";
  const double k = realMm / d;
  centerU = au + (centerU - au) * k;
  centerV = av + (centerV - av) * k;
  width *= k;
  return {};
}

ReferenceImage* Document::image(const std::string& id) {
  for (auto& im : images_)
    if (im.id == id) return &im;
  return nullptr;
}

std::string Document::nextImageId() const {
  for (int i = 1;; ++i) {
    const std::string id = "Image" + std::to_string(i);
    bool used = false;
    for (const auto& im : images_) used = used || im.id == id;
    if (!used) return id;
  }
}

} // namespace hcad::doc
