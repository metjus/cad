#pragma once
#include "kernel/NamedShape.h"
#include "kernel/Nurbs.h"

#include <gp_Ax1.hxx>
#include <gp_Ax3.hxx>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace hcad::doc {

enum class ParamKind { Length, Angle, Count, Scalar };

// One editable input of a feature. The expression is authoritative; `value`
// is the last evaluated result (mm for lengths, degrees for angles).
struct FeatureParam {
  std::string key;
  std::string label;
  ParamKind kind = ParamKind::Length;
  std::string expression;
  double value = 0;
  std::string error;
};

enum class FeatureStatus { NotComputed, Ok, Error, Suppressed, RolledBack };
const char* toString(FeatureStatus s);

// Output of a feature. A feature produces either a body (solid/sheet) or a
// NURBS surface (which also carries its face).
struct FeatureResult {
  kernel::NamedShape body;
  std::optional<kernel::NurbsSurfaceDef> nurbs;
  // Construction geometry (reference planes and axes).
  std::optional<gp_Ax3> plane;
  std::optional<gp_Ax1> axis;
  // The shape a Join / Cut / Intersect step combined with its target (used
  // by patterns and mirrors to repeat the step).
  kernel::NamedShape tool;
  void clear() {
    body = kernel::NamedShape();
    nurbs.reset();
    plane.reset();
    axis.reset();
    tool = kernel::NamedShape();
  }
};

// "12", "-3.5 mm", "30 deg": a plain value that the sketch solver and
// dragging may overwrite (anything else is a user expression and is kept).
bool isPlainValue(const std::string& expression);
// Formats a solved value as a plain expression ("12.5 mm", "30 deg").
std::string plainValue(double v, ParamKind kind);

class Feature;
struct FeatureContext {
  std::function<const Feature*(const std::string&)> findFeature;
};

class Feature {
public:
  Feature(std::string id, std::string type) : id_(std::move(id)), type_(std::move(type)) {}
  virtual ~Feature() = default;

  const std::string& id() const { return id_; }
  const std::string& type() const { return type_; }
  virtual std::string summary() const { return type_; }

  std::vector<FeatureParam>& params() { return params_; }
  const std::vector<FeatureParam>& params() const { return params_; }
  FeatureParam* param(const std::string& key);
  const FeatureParam* param(const std::string& key) const;
  double value(const std::string& key) const;

  // Id of the upstream feature whose result this one modifies (empty = root).
  const std::string& inputId() const { return inputId_; }
  void setInputId(std::string id) { inputId_ = std::move(id); }

  // Every feature whose result this one reads. Must all come earlier in the
  // history. Default: the input feature.
  virtual std::vector<std::string> dependencies() const;
  // Dependencies whose result this feature replaces in the model (they are
  // hidden once this step exists). A sketch on a face reads the body but
  // does not replace it. Default: all dependencies.
  virtual std::vector<std::string> consumes() const { return dependencies(); }
  // Feature whose result a *suppressed* instance of this feature passes on
  // unchanged (empty = nothing).
  virtual std::string passThroughId() const { return inputId_; }
  // Re-points a body dependency (used when a step is inserted into the
  // middle of the history and later steps must build on it).
  virtual void replaceBodyDependency(const std::string& from, const std::string& to) {
    if (inputId_ == from) inputId_ = to;
  }

  bool suppressed = false;
  FeatureStatus status = FeatureStatus::NotComputed;
  std::string error;
  FeatureResult result;
  double lastComputeMs = 0;
  // Fingerprint of the inputs of the last successful compute (partial
  // recompute: an unchanged step keeps its result). Not saved.
  std::string cacheKey;
  // Transient state that changes the result but is not saved (e.g. the
  // sketch grip being dragged).
  virtual std::string cacheExtra() const { return {}; }

  // Computes `result` from evaluated params and the input feature's result.
  // Returns an error message or empty string.
  virtual std::string execute(const FeatureContext& ctx) = 0;

protected:
  FeatureParam& addParam(std::string key, std::string label, ParamKind kind, std::string expr);
  const FeatureResult* inputResult(const FeatureContext& ctx) const;

  std::vector<FeatureParam> params_;

private:
  std::string id_;
  std::string type_;
  std::string inputId_;
};

} // namespace hcad::doc
