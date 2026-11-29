// Sketch profiles -> faces -> extrude -> boolean, with persistent names.
#include "kernel/Primitives.h"
#include "kernel/ShapeInfo.h"
#include "kernel/Sketch.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <gtest/gtest.h>

using namespace hcad;
using kernel::Profile2D;
using kernel::SketchPlane;

static Profile2D rect(const std::string& name, double x, double y, double w, double h) {
  Profile2D p;
  p.name = name;
  p.points = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
  return p;
}

static Profile2D circle(const std::string& name, double x, double y, double d) {
  Profile2D p;
  p.name = name;
  p.kind = Profile2D::Kind::Circle;
  p.center = gp_Pnt2d(x, y);
  p.radius = d / 2;
  return p;
}

static double volume(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::VolumeProperties(s, g);
  return g.Mass();
}

static double area(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::SurfaceProperties(s, g);
  return g.Mass();
}

static gp_Pnt centre(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::SurfaceProperties(s, g);
  return g.CentreOfMass();
}

TEST(Sketch, PlaneFramesReadNaturally) {
  // XZ (front): u = X, v = Z. YZ (right): u = Y, v = Z.
  auto f = kernel::sketchFrame(SketchPlane::XZ, 0);
  EXPECT_NEAR(f.YDirection().Z(), 1.0, 1e-12);
  auto r = kernel::sketchFrame(SketchPlane::YZ, 5);
  EXPECT_NEAR(r.XDirection().Y(), 1.0, 1e-12);
  EXPECT_NEAR(r.YDirection().Z(), 1.0, 1e-12);
  EXPECT_NEAR(r.Location().X(), 5.0, 1e-12);
}

TEST(Sketch, RectangleWithHole) {
  auto r = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, 40, 20), circle("C1", 20, 10, 8)}, "S1");
  ASSERT_TRUE(r.ok()) << r.error;
  auto face = r.shape.resolve("S1.R1");
  ASSERT_TRUE(face);
  EXPECT_NEAR(area(*face), 800 - M_PI * 16, 1e-6);
  EXPECT_FALSE(r.shape.resolve("S1.C1")); // a hole, not a face
  EXPECT_TRUE(r.shape.resolve("R1.3"));
  EXPECT_TRUE(r.shape.resolve("C1.1"));
}

TEST(Sketch, ClockwiseProfilesWork) {
  Profile2D p;
  p.name = "L1";
  p.points = {{0, 0}, {0, 10}, {10, 10}, {10, 0}};
  auto r = kernel::makeSketchFaces(SketchPlane::XY, 0, {p}, "S");
  ASSERT_TRUE(r.ok()) << r.error;
  auto e = kernel::extrudeFaces(r.shape, gp::DZ(), 5, "E");
  ASSERT_TRUE(e.ok()) << e.error;
  EXPECT_NEAR(volume(e.shape.shape()), 500, 1e-6);
}

TEST(Sketch, RejectsBadProfiles) {
  Profile2D bow;
  bow.name = "L1";
  bow.points = {{0, 0}, {10, 10}, {10, 0}, {0, 10}};
  EXPECT_FALSE(kernel::makeSketchFaces(SketchPlane::XY, 0, {bow}, "S").ok());
  EXPECT_FALSE(kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, 10, 10), rect("R2", 5, 5, 10, 10)}, "S").ok());
  EXPECT_FALSE(kernel::makeSketchFaces(SketchPlane::XY, 0, {circle("C1", 0, 0, 0)}, "S").ok());
  EXPECT_FALSE(kernel::makeSketchFaces(SketchPlane::XY, 0, {}, "S").ok());
}

TEST(Sketch, ExtrudeNamesEveryFace) {
  auto s = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, 40, 20), circle("C1", 20, 10, 8)}, "S1");
  ASSERT_TRUE(s.ok());
  auto e = kernel::extrudeFaces(s.shape, gp::DZ(), 10, "Extrude1");
  ASSERT_TRUE(e.ok()) << e.error;
  EXPECT_EQ(e.shape.unnamedFaceCount(), 0u);
  EXPECT_NEAR(volume(e.shape.shape()), (800 - M_PI * 16) * 10, 1e-4);
  EXPECT_NEAR(centre(*e.shape.resolve("Extrude1.End.R1")).Z(), 10, 1e-9);
  EXPECT_NEAR(centre(*e.shape.resolve("Extrude1.Start.R1")).Z(), 0, 1e-9);
  EXPECT_NEAR(centre(*e.shape.resolve("Extrude1.R1.1")).Y(), 0, 1e-9); // side from (0,0) to (40,0)
  EXPECT_TRUE(e.shape.resolve("Extrude1.C1.1"));
  EXPECT_TRUE(e.shape.resolve("Edge(Extrude1.End.R1|Extrude1.R1.1)"));
}

TEST(Sketch, NegativeDistanceGoesBelowThePlane) {
  auto s = kernel::makeSketchFaces(SketchPlane::XZ, 0, {rect("R1", 0, 0, 10, 10)}, "S");
  auto e = kernel::extrudeFaces(s.shape, kernel::sketchFrame(SketchPlane::XZ, 0).Direction(), -4, "E");
  ASSERT_TRUE(e.ok()) << e.error;
  // XZ normal is -Y, so a negative distance extrudes towards +Y.
  EXPECT_NEAR(centre(*e.shape.resolve("E.End.R1")).Y(), 4, 1e-9);
}

TEST(Sketch, ChamferedEdgeSurvivesWidthChange) {
  const std::string edge = "Edge(Extrude1.End.R1|Extrude1.R1.1)";
  for (double w : {40.0, 70.0}) {
    auto s = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, w, 20)}, "S1");
    auto e = kernel::extrudeFaces(s.shape, gp::DZ(), 10, "Extrude1");
    ASSERT_TRUE(e.ok());
    auto c = kernel::chamferEdges(e.shape, {edge}, 2, "Chamfer1");
    ASSERT_TRUE(c.ok()) << c.error;
    EXPECT_NEAR(volume(c.shape.shape()), w * 200 - w * 2, 1e-6);
  }
}

TEST(Sketch, CutAndJoinKeepNames) {
  auto box = kernel::makeBox(40, 40, 10, "Box1");
  auto s = kernel::makeSketchFaces(SketchPlane::XY, 10, {circle("C1", 20, 20, 10)}, "S1");
  auto tool = kernel::extrudeFaces(s.shape, gp::DZ(), -4, "Hole");
  ASSERT_TRUE(tool.ok()) << tool.error;
  auto cut = kernel::combine(box.shape, tool.shape, kernel::BooleanOp::Cut);
  ASSERT_TRUE(cut.ok()) << cut.error;
  EXPECT_NEAR(volume(cut.shape.shape()), 16000 - M_PI * 25 * 4, 1e-4);
  EXPECT_EQ(cut.shape.shape().ShapeType(), TopAbs_SOLID);
  EXPECT_TRUE(cut.shape.resolve("Box1.Front"));
  EXPECT_TRUE(cut.shape.resolve("Hole.C1.1"));  // pocket wall
  EXPECT_TRUE(cut.shape.resolve("Hole.End.C1")); // pocket floor
  EXPECT_EQ(cut.shape.unnamedFaceCount(), 0u);

  auto boss = kernel::extrudeFaces(s.shape, gp::DZ(), 5, "Boss");
  auto join = kernel::combine(box.shape, boss.shape, kernel::BooleanOp::Join);
  ASSERT_TRUE(join.ok()) << join.error;
  EXPECT_NEAR(volume(join.shape.shape()), 16000 + M_PI * 25 * 5, 1e-4);
  EXPECT_TRUE(join.shape.resolve("Boss.End.C1"));
  EXPECT_EQ(join.shape.unnamedFaceCount(), 0u);
}
