// Phase 4 / 5 modelling steps: shell, draft, sweep, loft, combine,
// construction planes and axes, patterns, mirror; names that survive edits.
#include "document/Document.h"
#include "document/Features.h"
#include "document/Serialization.h"
#include "core/Expression.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gtest/gtest.h>

#include <cmath>

using namespace hcad;
using doc::ExtrudeOperation;

namespace {

double volume(const kernel::NamedShape& s) {
  GProp_GProps g;
  BRepGProp::VolumeProperties(s.shape(), g);
  return g.Mass();
}

int solids(const kernel::NamedShape& s) {
  int n = 0;
  for (TopExp_Explorer ex(s.shape(), TopAbs_SOLID); ex.More(); ex.Next()) ++n;
  return n;
}

bool hasFace(const kernel::NamedShape& s, const std::string& name) {
  for (const auto& [n, f] : s.namedFaces())
    if (n == name) return true;
  return false;
}

Bnd_Box bounds(const kernel::NamedShape& s) {
  Bnd_Box b;
  BRepBndLib::Add(s.shape(), b);
  return b;
}

doc::SketchFeature* rectSketch(doc::Document& d, const std::string& id, kernel::SketchPlane p, double x, double y, double w, double h,
                               const std::string& offset = "0 mm") {
  auto* s = d.addFeature(std::make_unique<doc::SketchFeature>(id, p, offset));
  s->addRectangle(std::to_string(x) + " mm", std::to_string(y) + " mm", std::to_string(w) + " mm", std::to_string(h) + " mm");
  return s;
}

void expectOk(const doc::Document& d) {
  for (const auto& f : d.features()) EXPECT_EQ(f->error, "") << f->id();
}

} // namespace

TEST(Shell, HollowsABoxAndKeepsFaceNames) {
  doc::Document d;
  d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "20 mm", "20 mm", "10 mm"));
  d.addFeature(std::make_unique<doc::ShellFeature>("Shell1", "Box1", std::vector<std::string>{"Box1.Top"}, "2 mm"));
  d.recompute();
  expectOk(d);
  const auto& b = d.feature("Shell1")->result.body;
  EXPECT_NEAR(volume(b), 20 * 20 * 10 - 16 * 16 * 8, 1e-3);
  EXPECT_TRUE(hasFace(b, "Box1.Bottom"));
  EXPECT_FALSE(hasFace(b, "Box1.Top"));
  EXPECT_TRUE(hasFace(b, "Shell1.Inner.Box1.Bottom"));
  // A thicker wall than the part allows is an error, not a crash.
  d.feature("Shell1")->param("Thickness")->expression = "11 mm";
  d.recompute();
  EXPECT_EQ(d.feature("Shell1")->status, doc::FeatureStatus::Error);
}

TEST(Draft, TiltsSideFaces) {
  doc::Document d;
  d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "20 mm", "20 mm", "10 mm"));
  d.addFeature(std::make_unique<doc::DraftFeature>("Draft1", "Box1", std::vector<std::string>{"Box1.Front", "Box1.Back"}, "Box1.Bottom",
                                                   "5 deg"));
  d.recompute();
  expectOk(d);
  const auto& b = d.feature("Draft1")->result.body;
  EXPECT_TRUE(kernel::isValidSolid(b.shape()));
  // Each drafted side removes (or adds) a wedge of 0.5 * 10 * 10 tan 5 * 20.
  const double wedge = 0.5 * 10 * 10 * std::tan(5 * M_PI / 180) * 20;
  EXPECT_NEAR(std::abs(volume(b) - 4000), 2 * wedge, 1e-2);
  EXPECT_TRUE(hasFace(b, "Box1.Front"));
  EXPECT_TRUE(hasFace(b, "Box1.Top"));
  // A face parallel to the neutral plane cannot be drafted.
  static_cast<doc::DraftFeature*>(d.feature("Draft1"))->faces = {"Box1.Top"};
  d.recompute();
  EXPECT_EQ(d.feature("Draft1")->status, doc::FeatureStatus::Error);
}

TEST(Sweep, CircleAlongLineAndArc) {
  doc::Document d;
  auto* prof = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::YZ));
  prof->addCircle("0 mm", "0 mm", "4 mm");
  auto* path = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch2", kernel::SketchPlane::XY));
  path->addLine("0 mm", "0 mm", "30 mm", "0 mm");
  path->addArc("30 mm", "10 mm", "10 mm", "-90 deg", "0 deg");
  d.addFeature(std::make_unique<doc::SweepFeature>("Sweep1", "Sketch1", "Sketch2"));
  d.recompute();
  expectOk(d);
  const auto& b = d.feature("Sweep1")->result.body;
  const double expected = M_PI * 2 * 2 * (30 + 10 * M_PI / 2);
  EXPECT_NEAR(volume(b), expected, expected * 0.01);
  EXPECT_TRUE(hasFace(b, "Sweep1.Start.C1"));
  EXPECT_TRUE(hasFace(b, "Sweep1.End.C1"));
  // A path sketch with a closed profile only has no path.
  path->removeEntity("L1");
  path->removeEntity("A1");
  path->addRectangle("0 mm", "0 mm", "5 mm", "5 mm");
  d.recompute();
  EXPECT_EQ(d.feature("Sweep1")->status, doc::FeatureStatus::Error);
}

TEST(Loft, FrustumBetweenTwoSquares) {
  doc::Document d;
  rectSketch(d, "Sketch1", kernel::SketchPlane::XY, -10, -10, 20, 20);
  rectSketch(d, "Sketch2", kernel::SketchPlane::XY, -5, -5, 10, 10, "30 mm");
  d.addFeature(std::make_unique<doc::LoftFeature>("Loft1", std::vector<std::string>{"Sketch1", "Sketch2"}, true));
  d.recompute();
  expectOk(d);
  const auto& b = d.feature("Loft1")->result.body;
  EXPECT_NEAR(volume(b), 30.0 / 3 * (400 + 100 + 200), 1e-2);
  EXPECT_TRUE(hasFace(b, "Loft1.Start"));
  EXPECT_TRUE(hasFace(b, "Loft1.End"));
  int sides = 0;
  for (const auto& [n, f] : b.namedFaces())
    if (n.rfind("Loft1.R1.", 0) == 0) ++sides;
  EXPECT_EQ(sides, 4);
  // One sketch is not enough.
  static_cast<doc::LoftFeature*>(d.feature("Loft1"))->sections = {"Sketch1"};
  d.recompute();
  EXPECT_EQ(d.feature("Loft1")->status, doc::FeatureStatus::Error);
}

TEST(Combine, CutsOneBodyWithAnotherAndHidesTheTool) {
  doc::Document d;
  rectSketch(d, "Sketch1", kernel::SketchPlane::XY, 0, 0, 20, 20);
  d.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude1", "Sketch1", "10 mm"));
  rectSketch(d, "Sketch2", kernel::SketchPlane::XY, 10, 10, 20, 20);
  d.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude2", "Sketch2", "10 mm"));
  auto* c = d.addFeature(std::make_unique<doc::CombineFeature>("Combine1", "Extrude1", "Extrude2", ExtrudeOperation::Cut));
  d.recompute();
  expectOk(d);
  EXPECT_NEAR(volume(c->result.body), 4000 - 1000, 1e-3);
  EXPECT_EQ(d.tipFeatures().size(), 1u);
  c->keepTool = true;
  d.recompute();
  EXPECT_EQ(d.tipFeatures().size(), 2u);
  c->operation = ExtrudeOperation::Intersect;
  d.recompute();
  EXPECT_NEAR(volume(c->result.body), 1000, 1e-3);
  c->toolId = "Extrude1";
  d.recompute();
  EXPECT_EQ(c->status, doc::FeatureStatus::Error);
}

TEST(ConstructionPlane, OffsetTiltedAndOnFaceCarrySketches) {
  doc::Document d;
  d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "20 mm", "20 mm", "10 mm"));
  d.addFeature(std::make_unique<doc::ConstructionPlaneFeature>("Plane1", kernel::SketchPlane::XY, "15 mm"));
  auto* s = rectSketch(d, "Sketch1", kernel::SketchPlane::XY, 0, 0, 5, 5);
  s->planeFeature = "Plane1";
  d.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude1", "Sketch1", "3 mm"));
  d.addFeature(doc::ConstructionPlaneFeature::onFace("Plane2", "Box1", "Box1.Top", "5 mm"));
  d.recompute();
  expectOk(d);
  Bnd_Box b = bounds(d.feature("Extrude1")->result.body);
  double x0, y0, z0, x1, y1, z1;
  b.Get(x0, y0, z0, x1, y1, z1);
  EXPECT_NEAR(z0, 15, 1e-6);
  EXPECT_NEAR(z1, 18, 1e-6);
  ASSERT_TRUE(d.feature("Plane2")->result.plane.has_value());
  EXPECT_NEAR(d.feature("Plane2")->result.plane->Location().Z(), 15, 1e-9);
  EXPECT_NEAR(d.feature("Plane2")->result.plane->Direction().Z(), 1, 1e-9);
  // Tilt the first plane by 90 degrees about U: the sketch stands upright.
  d.feature("Plane1")->param("Angle")->expression = "90 deg";
  d.recompute();
  expectOk(d);
  EXPECT_NEAR(std::abs(d.feature("Plane1")->result.plane->Direction().Z()), 0, 1e-9);
  // The plane follows the box: a taller box moves Plane2 up.
  d.feature("Box1")->param("Height")->expression = "12 mm";
  d.recompute();
  EXPECT_NEAR(d.feature("Plane2")->result.plane->Location().Z(), 17, 1e-9);
}

TEST(Pattern, LinearBodyAndCircularHoles) {
  {
    doc::Document d;
    d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "10 mm", "10 mm", "10 mm"));
    d.addFeature(std::make_unique<doc::PatternFeature>("Pattern1", doc::PatternFeature::Kind::Linear, "Box1", "X", "3", "20 mm"));
    d.recompute();
    expectOk(d);
    const auto& b = d.feature("Pattern1")->result.body;
    EXPECT_NEAR(volume(b), 3000, 1e-3);
    EXPECT_EQ(solids(b), 3);
    EXPECT_TRUE(hasFace(b, "Box1.Top@3"));
    d.feature("Pattern1")->param("Count")->expression = "1";
    d.recompute();
    EXPECT_EQ(d.feature("Pattern1")->status, doc::FeatureStatus::Error);
  }
  doc::Document d;
  rectSketch(d, "Sketch1", kernel::SketchPlane::XY, -20, -20, 40, 40);
  d.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude1", "Sketch1", "5 mm"));
  auto* hole = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch2", kernel::SketchPlane::XY));
  hole->addCircle("15 mm", "0 mm", "4 mm");
  d.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude2", "Sketch2", "5 mm", ExtrudeOperation::Cut, "Extrude1"));
  d.addFeature(std::make_unique<doc::ConstructionAxisFeature>("Axis1", 'Z'));
  d.addFeature(
    std::make_unique<doc::PatternFeature>("Pattern1", doc::PatternFeature::Kind::Circular, "Extrude2", "Axis1", "4", "360 deg", "Extrude2"));
  d.recompute();
  expectOk(d);
  const double hole1 = M_PI * 2 * 2 * 5;
  EXPECT_NEAR(volume(d.feature("Pattern1")->result.body), 40 * 40 * 5 - 4 * hole1, 1e-2);
  // Changing the source hole changes every copy.
  hole->param("C1.D")->expression = "6 mm";
  d.recompute();
  expectOk(d);
  EXPECT_NEAR(volume(d.feature("Pattern1")->result.body), 40 * 40 * 5 - 4 * M_PI * 3 * 3 * 5, 1e-2);
}

TEST(Mirror, BodyAndFeatureAboutPlanes) {
  doc::Document d;
  d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "10 mm", "10 mm", "10 mm"));
  d.addFeature(std::make_unique<doc::MirrorFeature>("Mirror1", "Box1", "YZ"));
  d.recompute();
  expectOk(d);
  EXPECT_NEAR(volume(d.feature("Mirror1")->result.body), 2000, 1e-3);
  // Mirror about a face of the body itself.
  static_cast<doc::MirrorFeature*>(d.feature("Mirror1"))->plane = "Face:Box1.Top";
  d.recompute();
  expectOk(d);
  Bnd_Box b = bounds(d.feature("Mirror1")->result.body);
  double x0, y0, z0, x1, y1, z1;
  b.Get(x0, y0, z0, x1, y1, z1);
  EXPECT_NEAR(z1, 20, 1e-6);

  // Mirror one pocket of a plate about a construction plane.
  doc::Document e;
  rectSketch(e, "Sketch1", kernel::SketchPlane::XY, 0, 0, 40, 20);
  e.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude1", "Sketch1", "6 mm"));
  rectSketch(e, "Sketch2", kernel::SketchPlane::XY, 5, 5, 5, 5, "3 mm");
  e.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude2", "Sketch2", "3 mm", ExtrudeOperation::Cut, "Extrude1"));
  e.addFeature(std::make_unique<doc::ConstructionPlaneFeature>("Plane1", kernel::SketchPlane::YZ, "20 mm"));
  e.addFeature(std::make_unique<doc::MirrorFeature>("Mirror1", "Extrude2", "Plane1", "Extrude2"));
  e.recompute();
  expectOk(e);
  EXPECT_NEAR(volume(e.feature("Mirror1")->result.body), 40 * 20 * 6 - 2 * 75, 1e-3);
}

TEST(ConstructionAxis, FromACylinderFaceDrivesAPattern) {
  doc::Document d;
  auto* s = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addCircle("50 mm", "0 mm", "10 mm");
  d.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude1", "Sketch1", "10 mm"));
  d.recompute();
  std::string cyl;
  for (const auto& [n, f] : d.feature("Extrude1")->result.body.namedFaces())
    if (BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder) cyl = n;
  ASSERT_FALSE(cyl.empty());
  d.addFeature(std::make_unique<doc::ConstructionAxisFeature>("Axis1", "Extrude1", cyl));
  d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "4 mm", "4 mm", "4 mm"));
  d.addFeature(std::make_unique<doc::PatternFeature>("Pattern1", doc::PatternFeature::Kind::Circular, "Box1", "Axis1", "2", "360 deg"));
  d.recompute();
  expectOk(d);
  ASSERT_TRUE(d.feature("Axis1")->result.axis.has_value());
  EXPECT_NEAR(d.feature("Axis1")->result.axis->Location().X(), 50, 1e-6);
  // Half a turn about x = 50 puts the copy at x = 96..100.
  Bnd_Box b = bounds(d.feature("Pattern1")->result.body);
  double x0, y0, z0, x1, y1, z1;
  b.Get(x0, y0, z0, x1, y1, z1);
  EXPECT_NEAR(x1, 100, 1e-6);
  // Moving the cylinder moves the axis and the copies.
  s->param("C1.X")->expression = "60 mm";
  d.recompute();
  bounds(d.feature("Pattern1")->result.body).Get(x0, y0, z0, x1, y1, z1);
  EXPECT_NEAR(x1, 120, 1e-6);
}

TEST(TopologicalNaming, EdgeReferencesSurviveUpstreamEdits) {
  // A chamfer on an edge of the shelled box keeps working after the box
  // and the wall thickness change.
  doc::Document d;
  d.parameters().add("h", "10 mm");
  d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "30 mm", "20 mm", "h"));
  d.addFeature(std::make_unique<doc::ShellFeature>("Shell1", "Box1", std::vector<std::string>{"Box1.Top"}, "2 mm"));
  d.addFeature(std::make_unique<doc::EdgeBlendFeature>("Chamfer1", doc::EdgeBlendFeature::Kind::Chamfer, "Shell1",
                                                       std::vector<std::string>{"Edge(Box1.Bottom|Box1.Front)"}, "1 mm"));
  d.addFeature(std::make_unique<doc::PatternFeature>("Pattern1", doc::PatternFeature::Kind::Linear, "Chamfer1", "Y", "2", "40 mm"));
  d.addFeature(std::make_unique<doc::EdgeBlendFeature>("Fillet1", doc::EdgeBlendFeature::Kind::Fillet, "Pattern1",
                                                       std::vector<std::string>{"Edge(Box1.Back@2|Box1.Bottom@2)"}, "1 mm"));
  d.recompute();
  expectOk(d);
  const double v0 = volume(d.feature("Fillet1")->result.body);
  for (const char* h : {"14 mm", "8 mm"}) {
    d.parameters().setExpression("h", h);
    d.recompute();
    expectOk(d);
  }
  const double v8 = volume(d.feature("Fillet1")->result.body);
  EXPECT_LT(v8, v0); // lower box, less material
  d.feature("Shell1")->param("Thickness")->expression = "3 mm";
  d.recompute();
  expectOk(d);
  EXPECT_GT(volume(d.feature("Fillet1")->result.body), v8); // thicker walls, more material
}

TEST(Features45, SaveAndReopenGivesTheSameModel) {
  doc::Document d;
  d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "20 mm", "20 mm", "10 mm"));
  d.addFeature(std::make_unique<doc::ShellFeature>("Shell1", "Box1", std::vector<std::string>{"Box1.Top"}, "2 mm"));
  d.addFeature(std::make_unique<doc::DraftFeature>("Draft1", "Box1", std::vector<std::string>{"Box1.Front"}, "Box1.Bottom", "3 deg"));
  auto* prof = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::YZ));
  prof->addCircle("0 mm", "0 mm", "4 mm");
  auto* path = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch2", kernel::SketchPlane::XY));
  path->addLine("0 mm", "0 mm", "30 mm", "0 mm");
  d.addFeature(std::make_unique<doc::SweepFeature>("Sweep1", "Sketch1", "Sketch2", ExtrudeOperation::Join, "Shell1"));
  rectSketch(d, "Sketch3", kernel::SketchPlane::XY, 40, 0, 10, 10);
  rectSketch(d, "Sketch4", kernel::SketchPlane::XY, 42, 2, 6, 6, "10 mm");
  d.addFeature(std::make_unique<doc::LoftFeature>("Loft1", std::vector<std::string>{"Sketch3", "Sketch4"}, true));
  d.addFeature(std::make_unique<doc::CombineFeature>("Combine1", "Sweep1", "Loft1", ExtrudeOperation::Join, true));
  d.addFeature(std::make_unique<doc::ConstructionPlaneFeature>("Plane1", kernel::SketchPlane::XZ, "5 mm", "10 deg"));
  d.addFeature(std::make_unique<doc::ConstructionAxisFeature>("Axis1", 'Y'));
  d.addFeature(std::make_unique<doc::PatternFeature>("Pattern1", doc::PatternFeature::Kind::Circular, "Combine1", "Axis1", "3", "90 deg"));
  d.addFeature(std::make_unique<doc::MirrorFeature>("Mirror1", "Draft1", "Face:Box1.Back"));
  static_cast<doc::ConstructionPlaneFeature*>(d.feature("Plane1"))->tiltAxis = 'V';
  d.recompute();
  expectOk(d);
  const std::string text = doc::toJsonText(d, true);
  doc::Document e;
  ASSERT_EQ(doc::fromJsonText(e, text), "");
  e.recompute();
  expectOk(e);
  EXPECT_EQ(doc::toJsonText(e, true), text);
  for (const char* id : {"Shell1", "Draft1", "Sweep1", "Loft1", "Combine1", "Pattern1", "Mirror1"})
    EXPECT_NEAR(volume(e.feature(id)->result.body), volume(d.feature(id)->result.body), 1e-6) << id;
  EXPECT_EQ(static_cast<doc::ConstructionPlaneFeature*>(e.feature("Plane1"))->tiltAxis, 'V');
}

TEST(PartialRecompute, OnlyChangedStepsAndTheirDependentsRun) {
  doc::Document d;
  d.parameters().add("w", "20 mm");
  d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "w", "20 mm", "10 mm"));
  d.addFeature(std::make_unique<doc::ShellFeature>("Shell1", "Box1", std::vector<std::string>{"Box1.Top"}, "2 mm"));
  rectSketch(d, "Sketch1", kernel::SketchPlane::XY, 40, 0, 10, 10);
  d.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude1", "Sketch1", "5 mm"));
  auto rep = d.recompute();
  EXPECT_EQ(rep.computed, 4);
  rep = d.recompute();
  EXPECT_EQ(rep.computed, 0);
  EXPECT_EQ(rep.reused, 4);
  // An edit at the end recomputes only that step.
  d.feature("Extrude1")->param("Distance")->expression = "7 mm";
  rep = d.recompute();
  EXPECT_EQ(rep.computed, 1);
  // A named parameter used by the box: the box and the shell run again.
  d.parameters().setExpression("w", "25 mm");
  rep = d.recompute();
  EXPECT_EQ(rep.computed, 2);
  EXPECT_NEAR(volume(d.feature("Shell1")->result.body), 25 * 20 * 10 - 21 * 16 * 8, 1e-3);
  // Suppressing the box breaks the shell; un-suppressing restores it.
  d.feature("Box1")->suppressed = true;
  d.recompute();
  EXPECT_EQ(d.feature("Shell1")->status, doc::FeatureStatus::Error);
  d.feature("Box1")->suppressed = false;
  rep = d.recompute();
  EXPECT_EQ(rep.computed, 2);
  EXPECT_EQ(d.feature("Shell1")->status, doc::FeatureStatus::Ok);
  // Same results as a full recompute.
  const double partial = volume(d.feature("Shell1")->result.body);
  d.setIncremental(false);
  rep = d.recompute();
  EXPECT_EQ(rep.reused, 0);
  EXPECT_NEAR(volume(d.feature("Shell1")->result.body), partial, 1e-9);
}

TEST(ParameterManager, RenameUpdatesExpressionsAndDeleteNeedsNoUsers) {
  doc::Document d;
  ASSERT_EQ(d.parameters().add("Width", "40 mm", "outer width"), "");
  ASSERT_EQ(d.parameters().add("Half", "Width / 2"), "");
  ASSERT_EQ(d.parameters().add("Spare", "3 mm"), "");
  d.addFeature(std::make_unique<doc::BoxFeature>("Box1", "Width", "Half + Width2", "10 mm"));
  EXPECT_EQ(renameIdentifier("Width*2 + Width2 - 10 mm + B.Width", "Width", "W"), "W*2 + Width2 - 10 mm + B.Width");
  auto users = d.parameterUsers("Width");
  EXPECT_EQ(users, (std::vector<std::string>{"Half", "Box1.Width"}));
  EXPECT_NE(d.removeParameter("Width"), "");
  EXPECT_EQ(d.removeParameter("Spare"), "");
  EXPECT_EQ(d.parameters().find("Spare"), nullptr);
  EXPECT_NE(d.renameParameter("Width", "Half"), ""); // taken
  EXPECT_NE(d.renameParameter("Width", "2x"), "");   // not a name
  ASSERT_EQ(d.renameParameter("Width", "OuterWidth"), "");
  EXPECT_EQ(d.parameters().find("Half")->expression, "OuterWidth / 2");
  EXPECT_EQ(d.feature("Box1")->param("Width")->expression, "OuterWidth");
  EXPECT_EQ(d.feature("Box1")->param("Depth")->expression, "Half + Width2");
  EXPECT_EQ(d.parameters().find("OuterWidth")->comment, "outer width");
  ASSERT_TRUE(d.parameters().setComment("OuterWidth", "changed"));
  d.feature("Box1")->param("Depth")->expression = "Half";
  d.recompute();
  EXPECT_NEAR(d.feature("Box1")->value("Depth"), 20, 1e-9);
}
