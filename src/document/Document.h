#pragma once
#include "document/Feature.h"
#include "kernel/Sketch.h"
#include "document/ParameterTable.h"
#include "mesh/MeshAnalysis.h"
#include "mesh/TriMesh.h"

#include <memory>
#include <string>
#include <vector>

namespace hcad::doc {

// Imported polygon data kept as a non-destructive reference. It is never
// presented as, or silently converted into, CAD geometry.
struct MeshReference {
  std::string id;
  std::string sourcePath;
  std::string format;
  std::shared_ptr<const mesh::TriMesh> mesh; // immutable, shared with undo snapshots
  mesh::MeshReport report;
  bool visible = true;
};

// A picture placed on a plane to trace over (like a canvas). It is display
// data only and never becomes CAD geometry. The picture file is stored as
// is (PNG / JPEG bytes); the app decodes it and reports its pixel size.
struct ReferenceImage {
  std::string id;   // Image1, Image2 ...
  std::string name; // file name it came from
  std::shared_ptr<const std::vector<unsigned char>> data; // shared with undo snapshots
  int pixelWidth = 0;
  int pixelHeight = 0;
  kernel::SketchPlane plane = kernel::SketchPlane::XY;
  double offset = 0;   // along the plane normal, mm
  double centerU = 0;  // centre in plane coordinates, mm
  double centerV = 0;
  double width = 100;  // mm; height follows the picture's aspect ratio
  double opacity = 0.5; // 0 = invisible, 1 = solid
  bool visible = true;

  double height() const { return pixelWidth > 0 ? width * pixelHeight / pixelWidth : width; }
  // Scales the picture about point `a` so that a..b measures `realMm`
  // (points in plane coordinates). Returns an error text.
  std::string calibrate(double au, double av, double bu, double bv, double realMm);
};

struct RecomputeReport {
  int computed = 0;
  int reused = 0; // unchanged steps that kept their result
  int failed = 0;
  double totalMs = 0;
  std::vector<std::string> messages;
};

class Document {
public:
  ParameterTable& parameters() { return params_; }
  const ParameterTable& parameters() const { return params_; }
  // Where a named parameter is used: "<feature>.<param key>" for feature
  // inputs and "<parameter>" for other parameters.
  std::vector<std::string> parameterUsers(const std::string& name) const;
  // Renames a parameter and every expression that uses it. Returns error text.
  std::string renameParameter(const std::string& from, const std::string& to);
  // Deletes a parameter that nothing uses. Returns error text.
  std::string removeParameter(const std::string& name);

  // Takes ownership; returns a raw pointer for convenience.
  template <class T> T* addFeature(std::unique_ptr<T> f) {
    T* raw = f.get();
    features_.push_back(std::move(f));
    return raw;
  }
  // Inserts a new feature at the rollback marker (or at the end when the
  // marker is at the end) and moves the marker past it.
  Feature* insertFeature(std::unique_ptr<Feature> f);
  // Removes one feature. Features that depended on it are kept and will show
  // an error on the next recompute - they are never deleted automatically.
  bool removeFeature(const std::string& id);
  // Removes every feature after the rollback marker; returns how many.
  int deleteAfterMarker();
  int indexOf(const std::string& id) const;
  // Number of steps before the rollback marker.
  int activeCount() const { return rollback_ < 0 ? static_cast<int>(features_.size()) : rollback_ + 1; }
  // After inserting step `newId` that modifies body `oldId`: later steps that
  // used `oldId` now build on `newId`, so the inserted step is not left on a
  // side branch.
  void redirectLaterSteps(const std::string& newId, const std::string& oldId);
  void clear();
  std::string nextId(const std::string& prefix) const;

  const std::vector<std::unique_ptr<Feature>>& features() const { return features_; }
  Feature* feature(const std::string& id);
  const Feature* feature(const std::string& id) const;

  // Features after this index are not computed (history rollback marker).
  // -1 = no rollback.
  void setRollbackIndex(int index) { rollback_ = index; }
  int rollbackIndex() const { return rollback_; }

  // Re-evaluates parameters and recomputes the history in order. Steps whose
  // inputs (definition, parameter values, upstream results) did not change
  // keep their previous result unless `incremental` is off.
  RecomputeReport recompute();
  void setIncremental(bool on) { incremental_ = on; }
  bool incremental() const { return incremental_; }

  // Features whose result is not consumed by a later (valid) feature: the
  // visible bodies/surfaces of the document.
  std::vector<const Feature*> tipFeatures() const;

  std::vector<ReferenceImage>& images() { return images_; }
  const std::vector<ReferenceImage>& images() const { return images_; }
  ReferenceImage* image(const std::string& id);
  std::string nextImageId() const;

  std::vector<MeshReference>& meshes() { return meshes_; }
  const std::vector<MeshReference>& meshes() const { return meshes_; }
  // Returns error text, empty on success.
  std::string importMesh(const std::string& path, double unitToMm = 1.0);

private:
  ParameterTable params_;
  std::vector<std::unique_ptr<Feature>> features_;
  std::vector<MeshReference> meshes_;
  std::vector<ReferenceImage> images_;
  int rollback_ = -1;
  bool incremental_ = true;
};

// Creates the Phase 0 demo document: named parameters, a box, a chamfer on a
// persistently referenced edge, and a NURBS patch with a control-point edit.
void buildDemoDocument(Document& doc);

} // namespace hcad::doc
