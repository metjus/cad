#pragma once
#include "document/Feature.h"
#include "kernel/Sketch.h"

#include <memory>

namespace hcad::doc {

class BoxFeature : public Feature {
public:
  BoxFeature(std::string id, std::string w, std::string d, std::string h);
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
};

// Chamfer or fillet on edges referenced by persistent names.
class EdgeBlendFeature : public Feature {
public:
  enum class Kind { Chamfer, Fillet };
  EdgeBlendFeature(std::string id, Kind kind, std::string inputId, std::vector<std::string> edgeRefs, std::string size);
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> edgeRefs;
  Kind kind;
};

// Base NURBS patch: planar control grid of CountU x CountV poles.
class NurbsSurfaceFeature : public Feature {
public:
  NurbsSurfaceFeature(std::string id, std::string sizeU, std::string sizeV, int countU, int countV, int degree,
                      std::string originX = "0", std::string originY = "0");
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
};

// Editable control-point move recorded in history (never baked into a mesh).
class ControlPointEditFeature : public Feature {
public:
  ControlPointEditFeature(std::string id, std::string inputId, int u, int v,
                          std::string dx, std::string dy, std::string dz, std::string weight = "1");
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  int u, v;
};

// One closed profile of a sketch. Its dimensions are ordinary feature
// parameters ("R1.W", "C2.D", ...) so they accept expressions and named
// parameters and show up in the property editor.
struct SketchEntity {
  enum class Kind { Rectangle, Circle, Polygon };
  Kind kind = Kind::Rectangle;
  std::string name; // R1, C1, P1 ...
  int corners = 0;  // Polygon only
};
const char* toString(SketchEntity::Kind k);

// Closed profiles on one of the standard planes, optionally offset along the
// plane normal. Produces planar faces (with holes for nested profiles).
class SketchFeature : public Feature {
public:
  SketchFeature(std::string id, kernel::SketchPlane plane, std::string offset = "0 mm");
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;

  // Return the new entity's name.
  std::string addRectangle(std::string x, std::string y, std::string w, std::string h);
  std::string addCircle(std::string cx, std::string cy, std::string d);
  std::string addPolygon(const std::vector<std::pair<std::string, std::string>>& corners);
  bool removeEntity(const std::string& name);
  const std::vector<SketchEntity>& entities() const { return entities_; }
  // Used by file loading: recreates an entity with default expressions.
  void addEntityRaw(SketchEntity e);

  // Plane frame. For a sketch on a face it is the frame found by the last
  // recompute.
  gp_Ax3 frame() const;
  std::vector<kernel::Profile2D> profiles() const; // from evaluated values

  bool onFace() const { return !faceFeature.empty(); }
  std::vector<std::string> dependencies() const override;
  std::vector<std::string> consumes() const override { return {}; }
  std::string passThroughId() const override { return {}; }
  void replaceBodyDependency(const std::string& from, const std::string& to) override {
    if (faceFeature == from) faceFeature = to;
  }

  kernel::SketchPlane plane;
  // Sketch on a planar face of a body: the body's feature and the face's
  // persistent name. `plane` is ignored then.
  std::string faceFeature;
  std::string faceRef;

private:
  std::string freeName(char prefix) const;
  std::vector<SketchEntity> entities_;
  gp_Ax3 faceFrame_;
};

enum class ExtrudeOperation { NewBody, Join, Cut, Intersect };
const char* toString(ExtrudeOperation op);
bool extrudeOperationFromString(const std::string& s, ExtrudeOperation& out);

// Pushes every face of a sketch along the sketch normal. Join / Cut /
// Intersect combine the result with an earlier body (`targetId`).
//
// Face mode (`faceRef` set): the input is a body and the planar face
// `faceRef` of it is pulled out (Join) or pushed in (Cut) by Distance.
class ExtrudeFeature : public Feature {
public:
  ExtrudeFeature(std::string id, std::string sketchId, std::string distance,
                 ExtrudeOperation op = ExtrudeOperation::NewBody, std::string targetId = {});
  // Face mode.
  static std::unique_ptr<ExtrudeFeature> onFace(std::string id, std::string bodyId, std::string faceRef,
                                                std::string distance, ExtrudeOperation op = ExtrudeOperation::Join);
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> dependencies() const override;
  std::vector<std::string> consumes() const override;
  std::string passThroughId() const override;
  void replaceBodyDependency(const std::string& from, const std::string& to) override {
    if (isFaceMode()) Feature::replaceBodyDependency(from, to); // the input is the body
    else if (targetId == from) targetId = to;                    // the input is a sketch, never a body
  }
  bool isFaceMode() const { return !faceRef.empty(); }

  ExtrudeOperation operation;
  std::string targetId; // sketch mode only
  std::string faceRef;  // face mode only
};

} // namespace hcad::doc
