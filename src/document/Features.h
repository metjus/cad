#pragma once
#include "document/Feature.h"
#include "kernel/Sketch.h"

#include <memory>
#include <set>

#include <TopoDS_Wire.hxx>
#include <gp_Pnt2d.hxx>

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

// One element of a sketch. Its dimensions are ordinary feature parameters
// ("R1.W", "C2.D", "L3.X1", ...) so they accept expressions and named
// parameters and show up in the property editor.
//
//   Rectangle  X, Y (corner), W, H           points P1..P4, M (centre); sides S1..S4
//   Circle     X, Y (centre), D              point C
//   Polygon    X1, Y1 ... Xn, Yn             points P1..Pn; sides S1..Sn
//   Line       X1, Y1, X2, Y2                points P1, P2
//   Arc        X, Y (centre), R, A1, A2      points C, P1 (at A1), P2 (at A2);
//              counter-clockwise from A1 to A2, angles in degrees
//
// Lines and arcs whose ends meet form closed profiles (loops). Construction
// elements never become profiles; they help to place other geometry and can
// serve as an axis (revolve, mirror).
struct SketchEntity {
  enum class Kind { Rectangle, Circle, Polygon, Line, Arc };
  Kind kind = Kind::Rectangle;
  std::string name; // R1, C1, P1, L1, A1 ...
  int corners = 0;  // Polygon only
  bool construction = false;
};
const char* toString(SketchEntity::Kind k);

// A geometric rule or a driving dimension between sketch elements.
// References: points ("L1.P2", "R1.P3", "C1.C", "O" = sketch origin) and
// curves ("L1", "A2", "C1", "R1.S2" = rectangle side, "P1.S3" = polygon side).
// A dimension keeps its value as the feature parameter named like the
// constraint ("D1"), so it can be an expression of named parameters.
struct SketchConstraint {
  enum class Type {
    Coincident,     // point, point
    Horizontal,     // line | point, point
    Vertical,       // line | point, point
    Parallel,       // line, line
    Perpendicular,  // line, line
    Equal,          // line, line (length) | circle/arc, circle/arc (radius)
    Tangent,        // line, circle/arc | circle/arc, circle/arc
    PointOnCurve,   // point, curve
    Midpoint,       // point, line
    Concentric,     // circle/arc, circle/arc
    Fix,            // point (stays at fixU, fixV)
    // Dimensions:
    Distance,       // point, point | line (length) | point, line | line, line (parallel)
    HDistance,      // point, point | line
    VDistance,      // point, point | line
    Radius,         // circle/arc
    Diameter,       // circle/arc
    Angle,          // line, line (degrees)
  };
  std::string name; // K1... for rules, D1... for dimensions
  Type type = Type::Coincident;
  std::vector<std::string> refs;
  double sign = 1;   // orientation chosen when the constraint was made
  double fixU = 0, fixV = 0;
  bool isDimension() const { return type >= Type::Distance; }
};
const char* toString(SketchConstraint::Type t);
bool sketchConstraintTypeFromString(const std::string& s, SketchConstraint::Type& out);

// Result of the last constraint solve of a sketch.
struct SketchSolveInfo {
  enum class State { NoConstraints, Under, Full, Over };
  State state = State::NoConstraints;
  int dof = 0;              // free degrees of freedom left
  std::set<std::string> determined; // parameter keys fixed by constraints or values
  std::string message;      // e.g. which lines do not form closed loops
};

// 2D geometry of a sketch curve in sketch coordinates.
struct SketchCurve2D {
  enum class Type { Line, Circle, Arc };
  Type type = Type::Line;
  gp_Pnt2d a, b;      // line ends; arc start / end
  gp_Pnt2d c;         // circle / arc centre
  double r = 0;
  double a1 = 0, a2 = 0; // arc angles (degrees, counter-clockwise a1 -> a2)
};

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
  std::string addLine(std::string x1, std::string y1, std::string x2, std::string y2, bool construction = false);
  // Arc counter-clockwise from angle a1 to a2 (degrees).
  std::string addArc(std::string cx, std::string cy, std::string r, std::string a1, std::string a2, bool construction = false);
  // Also removes the constraints that use the entity.
  bool removeEntity(const std::string& name);
  const std::vector<SketchEntity>& entities() const { return entities_; }
  SketchEntity* entity(const std::string& name);
  const SketchEntity* entity(const std::string& name) const;
  // Used by file loading: recreates an entity with default expressions.
  void addEntityRaw(SketchEntity e);
  bool setConstruction(const std::string& name, bool on);

  // ---- Constraints
  // Adds a constraint (name assigned). For dimensions `value` is the
  // expression of the new parameter; empty = the current measured value.
  // The orientation (sign) is taken from the current geometry.
  // Returns the constraint name, or empty with `error` set.
  std::string addConstraint(SketchConstraint c, const std::string& value = {}, std::string* error = nullptr);
  bool removeConstraint(const std::string& name);
  const std::vector<SketchConstraint>& constraints() const { return constraints_; }
  const SketchConstraint* constraint(const std::string& name) const;
  // Used by file loading (name and parameter kept as given).
  void addConstraintRaw(SketchConstraint c);
  // Measured value of a dimension in the current geometry (mm or degrees).
  bool measure(const SketchConstraint& c, double& out) const;

  // Dimensions typed on the shapes themselves (e.g. a rectangle's width) are
  // fixed for the solver: dragging and other constraints never change them.
  std::set<std::string> locked;
  // Parameter keys held at their value during the next recompute (the grip
  // being dragged). Not saved.
  std::set<std::string> hold;

  const SketchSolveInfo& solveInfo() const { return solveInfo_; }
  std::string cacheExtra() const override {
    std::string s;
    for (const auto& k : hold) s += k + ";";
    return s;
  }

  // ---- Geometry queries (current evaluated values)
  bool pointAt(const std::string& ref, gp_Pnt2d& out) const;
  bool curveAt(const std::string& ref, SketchCurve2D& out) const;
  bool isPointRef(const std::string& ref) const;
  bool isCurveRef(const std::string& ref) const;
  // Every point and curve reference of the sketch (origin first).
  std::vector<std::string> pointRefs() const;
  std::vector<std::string> curveRefs() const;
  // Entity a reference belongs to ("L1.P2" -> "L1"); empty for the origin.
  static std::string entityOf(const std::string& ref);
  // Parameter keys that move a point / the whole entity.
  std::vector<std::string> keysOfPoint(const std::string& ref) const;
  std::vector<std::string> keysOfEntity(const std::string& name) const;

  // Edges of open line/arc chains and of construction geometry in model
  // space (for display; closed loops are part of the faces).
  TopoDS_Shape openCurves() const;
  TopoDS_Shape constructionCurves() const;
  // Non-construction open chain of lines/arcs as one wire (sweep path).
  // Returns error text.
  std::string pathWire(TopoDS_Wire& out) const;

  // Plane frame. For a sketch on a face it is the frame found by the last
  // recompute.
  gp_Ax3 frame() const;
  std::vector<kernel::Profile2D> profiles() const; // from evaluated values

  bool onFace() const { return !faceFeature.empty(); }
  bool onPlaneFeature() const { return !planeFeature.empty(); }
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
  // Sketch on a construction plane (feature id). `plane` is ignored then.
  std::string planeFeature;

private:
  std::string freeName(char prefix) const;
  std::string freeConstraintName(char prefix) const;
  // Runs the constraint solver and writes the solved values back into the
  // parameters. Returns error text.
  std::string solve();
  std::vector<SketchEntity> entities_;
  std::vector<SketchConstraint> constraints_;
  gp_Ax3 faceFrame_;
  SketchSolveInfo solveInfo_;
};

enum class ExtrudeOperation { NewBody, Join, Cut, Intersect };
const char* toString(ExtrudeOperation op);
bool extrudeOperationFromString(const std::string& s, ExtrudeOperation& out);

// One side: Distance along the sketch normal (negative = other side).
// Symmetric: Distance to both sides (total 2 x Distance).
// Two sides: Distance along the normal and "Distance2" the other way.
enum class ExtrudeExtent { OneSide, Symmetric, TwoSides };
const char* toString(ExtrudeExtent e);
bool extrudeExtentFromString(const std::string& s, ExtrudeExtent& out);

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
  // Sketch mode only. Two sides adds the "Distance2" parameter.
  void setExtent(ExtrudeExtent e, std::string distance2 = "10 mm");
  ExtrudeExtent extent() const { return extent_; }

  ExtrudeOperation operation;
  std::string targetId; // sketch mode only
  std::string faceRef;  // face mode only

private:
  ExtrudeExtent extent_ = ExtrudeExtent::OneSide;
};

// Turns all profiles of a sketch about one of the sketch axes (U = the
// sketch's horizontal axis, V = its vertical axis, both through the sketch
// origin) by Angle degrees. Join / Cut / Intersect as for Extrude.
enum class RevolveAxis { SketchU, SketchV, SketchLine };
const char* toString(RevolveAxis a);
bool revolveAxisFromString(const std::string& s, RevolveAxis& out);

class RevolveFeature : public Feature {
public:
  RevolveFeature(std::string id, std::string sketchId, RevolveAxis axis, std::string angle = "360",
                 ExtrudeOperation op = ExtrudeOperation::NewBody, std::string targetId = {});
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> dependencies() const override;
  std::string passThroughId() const override;
  void replaceBodyDependency(const std::string& from, const std::string& to) override {
    if (targetId == from) targetId = to;
  }
  // The axis in model space for a sketch frame (U / V only).
  static gp_Ax1 axisFor(const gp_Ax3& frame, RevolveAxis a);
  // The axis for a sketch, including a line of the sketch. Returns error text.
  static std::string axisFor(const SketchFeature& sketch, RevolveAxis a, const std::string& lineRef, gp_Ax1& out);

  RevolveAxis axis;
  std::string axisRef; // SketchLine: a line of the sketch (e.g. a construction line "L3")
  ExtrudeOperation operation;
  std::string targetId;
};

// ======================================================== Phase 4 / 5 steps

// Sweeps the profiles of a sketch (input) along the open line / arc chain of
// another sketch (`pathSketch`).
class SweepFeature : public Feature {
public:
  SweepFeature(std::string id, std::string profileSketch, std::string pathSketch, ExtrudeOperation op = ExtrudeOperation::NewBody,
               std::string targetId = {});
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> dependencies() const override;
  std::vector<std::string> consumes() const override;
  std::string passThroughId() const override;
  void replaceBodyDependency(const std::string& from, const std::string& to) override {
    if (targetId == from) targetId = to;
  }
  std::string pathSketch;
  ExtrudeOperation operation;
  std::string targetId;
};

// Solid through one profile of each of several sketches, in order (the
// first is the input).
class LoftFeature : public Feature {
public:
  LoftFeature(std::string id, std::vector<std::string> sections, bool ruled = false, ExtrudeOperation op = ExtrudeOperation::NewBody,
              std::string targetId = {});
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> dependencies() const override;
  std::string passThroughId() const override;
  void replaceBodyDependency(const std::string& from, const std::string& to) override {
    if (targetId == from) targetId = to;
  }
  std::vector<std::string> sections;
  bool ruled = false;
  ExtrudeOperation operation;
  std::string targetId;
};

// Hollows the input body; `openFaces` are removed (may be empty: closed hollow).
class ShellFeature : public Feature {
public:
  ShellFeature(std::string id, std::string input, std::vector<std::string> openFaces, std::string thickness);
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> openFaces;
};

// Tilts faces of the input body about a planar neutral face.
class DraftFeature : public Feature {
public:
  DraftFeature(std::string id, std::string input, std::vector<std::string> faces, std::string neutralFace, std::string angle);
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> faces;
  std::string neutralFace;
};

// Boolean between two existing bodies: the input (target) and `toolId`.
class CombineFeature : public Feature {
public:
  CombineFeature(std::string id, std::string target, std::string toolId, ExtrudeOperation op, bool keepTool = false);
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> dependencies() const override;
  std::vector<std::string> consumes() const override;
  void replaceBodyDependency(const std::string& from, const std::string& to) override {
    Feature::replaceBodyDependency(from, to);
    if (toolId == from) toolId = to;
  }
  std::string toolId;
  ExtrudeOperation operation; // Join, Cut or Intersect
  bool keepTool = false;
};

// A reference plane: a standard plane moved along its normal and optionally
// tilted about its U or V axis (Standard), or a planar face of a body moved
// along the face normal (Face). Sketches can be placed on it; mirror uses it.
class ConstructionPlaneFeature : public Feature {
public:
  enum class Mode { Standard, Face };
  ConstructionPlaneFeature(std::string id, kernel::SketchPlane plane, std::string offset = "0 mm", std::string angle = "0 deg");
  static std::unique_ptr<ConstructionPlaneFeature> onFace(std::string id, std::string bodyId, std::string faceRef, std::string offset);
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> dependencies() const override;
  std::vector<std::string> consumes() const override { return {}; }
  std::string passThroughId() const override { return {}; }
  Mode mode = Mode::Standard;
  kernel::SketchPlane plane = kernel::SketchPlane::XY;
  char tiltAxis = 'U'; // Standard: tilt about the plane's U or V axis
  std::string bodyId, faceRef;
};

// A reference axis: X / Y / Z, or a straight edge / round edge / cylindrical
// face of a body (`ref`). Patterns and revolves can use it.
class ConstructionAxisFeature : public Feature {
public:
  ConstructionAxisFeature(std::string id, char standardAxis);
  ConstructionAxisFeature(std::string id, std::string bodyId, std::string ref);
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> dependencies() const override;
  std::vector<std::string> consumes() const override { return {}; }
  std::string passThroughId() const override { return {}; }
  char standard = 'Z'; // used when bodyId is empty
  std::string bodyId, ref;
};

// Repeats the whole input body, or one earlier step's tool (an extrude /
// revolve / sweep / loft that joined or cut), in a row or around an axis.
// Linear: Count copies Spacing apart along `axis`. Circular: Count copies
// spread over Angle (360 = all the way round) about `axis`.
// `axis`: "X", "Y", "Z" or the id of a construction axis.
class PatternFeature : public Feature {
public:
  enum class Kind { Linear, Circular };
  PatternFeature(std::string id, Kind kind, std::string input, std::string axis, std::string count, std::string spacingOrAngle,
                 std::string sourceFeature = {});
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> dependencies() const override;
  std::vector<std::string> consumes() const override { return {inputId()}; }
  Kind kind;
  std::string axis;
  std::string sourceFeature; // empty = whole body
};

// Mirrors the whole input body (joined with its mirror image), or one
// earlier step's tool, about a plane: "XY", "XZ", "YZ", the id of a
// construction plane, or "Face:<face ref>" of the input body.
class MirrorFeature : public Feature {
public:
  MirrorFeature(std::string id, std::string input, std::string plane, std::string sourceFeature = {});
  std::string summary() const override;
  std::string execute(const FeatureContext& ctx) override;
  std::vector<std::string> dependencies() const override;
  std::vector<std::string> consumes() const override { return {inputId()}; }
  std::string plane;
  std::string sourceFeature;
};

// Resolves a pattern / revolve axis spec ("X", "Y", "Z" or a construction
// axis feature). Returns error text.
std::string resolveAxis(const FeatureContext& ctx, const std::string& spec, gp_Ax1& out);
// Resolves a mirror plane spec. `body` is used for "Face:<ref>".
std::string resolvePlane(const FeatureContext& ctx, const std::string& spec, const kernel::NamedShape* body, gp_Ax3& out);

} // namespace hcad::doc
