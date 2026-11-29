#include "document/Feature.h"

#include <cmath>
#include <cstdio>
#include <regex>

namespace hcad::doc {

bool isPlainValue(const std::string& e) {
  static const std::regex re(R"(^\s*[-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?\s*(mm|deg)?\s*$)");
  return std::regex_match(e, re);
}

std::string plainValue(double v, ParamKind kind) {
  if (std::abs(v) < 5e-10) v = 0;
  char b[64];
  std::snprintf(b, sizeof b, "%.9f", v);
  std::string s = b;
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  if (s == "-0") s = "0";
  if (kind == ParamKind::Length) return s + " mm";
  if (kind == ParamKind::Angle) return s + " deg";
  return s;
}

const char* toString(FeatureStatus s) {
  switch (s) {
  case FeatureStatus::NotComputed: return "not computed";
  case FeatureStatus::Ok: return "ok";
  case FeatureStatus::Error: return "error";
  case FeatureStatus::Suppressed: return "suppressed";
  case FeatureStatus::RolledBack: return "rolled back";
  }
  return "?";
}

FeatureParam* Feature::param(const std::string& key) {
  for (auto& p : params_) if (p.key == key) return &p;
  return nullptr;
}
const FeatureParam* Feature::param(const std::string& key) const {
  for (const auto& p : params_) if (p.key == key) return &p;
  return nullptr;
}
double Feature::value(const std::string& key) const {
  const auto* p = param(key);
  return p ? p->value : 0.0;
}

FeatureParam& Feature::addParam(std::string key, std::string label, ParamKind kind, std::string expr) {
  params_.push_back({std::move(key), std::move(label), kind, std::move(expr), 0.0, {}});
  return params_.back();
}

std::vector<std::string> Feature::dependencies() const {
  if (inputId_.empty()) return {};
  return {inputId_};
}

const FeatureResult* Feature::inputResult(const FeatureContext& ctx) const {
  if (inputId_.empty()) return nullptr;
  const Feature* f = ctx.findFeature(inputId_);
  return f ? &f->result : nullptr;
}

} // namespace hcad::doc
